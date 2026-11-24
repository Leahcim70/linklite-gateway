#ifdef ENABLE_GATEWAY
#include "gateway.h"
#include <ArduinoJson.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <esp_random.h>
#include <esp_wifi.h>

#include "gateway_page.h"

#ifndef GATEWAY_HOSTNAME
#define GATEWAY_HOSTNAME "linklite"
#endif

void Gateway::reply(int code, const String &json) {
    server_.sendHeader("Cache-Control", "no-store");
    server_.send(code, "application/json", json);
}

void Gateway::error(int code, const char *message) {
    JsonDocument doc;
    doc["error"] = message;
    String json;
    serializeJson(doc, json);
    reply(code, json);
}

bool Gateway::authorize(bool write) {
    server_.prepareAuthentication();
    if (!server_.authenticate("admin", password_.c_str())) {
        server_.challenge();
        return false;
    }
    // Browsers cannot send this header cross-origin without a CORS preflight.
    if (write && server_.header("X-Linklite") != "1") {
        error(403, "X-Linklite: 1 required");
        return false;
    }
    return true;
}

void Gateway::begin() {
    if (!prefs_.begin("gateway", false)) return;
    password_ = prefs_.getString("password");
    if (password_.isEmpty()) {
        uint8_t bytes[12];
        esp_fill_random(bytes, sizeof(bytes));
        char text[25];
        for (unsigned i = 0; i < sizeof(bytes); i++) snprintf(text + 2 * i, 3, "%02x", bytes[i]);
        password_ = text;
        if (!prefs_.putString("password", password_)) return;
    }
    apName_ = "Linklite-" + String(uint32_t(ESP.getEfuseMac()) & 0xFFFFFF, HEX);
    WiFi.persistent(false);
    WiFi.setHostname(GATEWAY_HOSTNAME);
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    String config = prefs_.getString("wifi");
    JsonDocument doc;
    if (!deserializeJson(doc, config) && doc["ssid"].is<const char *>()) {
        WiFi.begin(doc["ssid"].as<const char *>(), doc["password"].as<const char *>());
    }
    registerRoutes();
    if (xTaskCreate(workerEntry, "gateway-jobs", 16384, this, 1, &workerTask_) != pdPASS)
        Serial.println("[wifi] Could not start Bluetooth management worker");
    server_.begin();
    ready_ = true;
    if (config.isEmpty()) setupAp();
    Serial.println("[wifi] Gateway started; type 'wifi' for status, 'wifi access' for login");
}

bool Gateway::configure(const String &json, String &message) {
    JsonDocument doc;
    if (!ready_ || json.length() > 512 || deserializeJson(doc, json) ||
        !doc["ssid"].is<String>() || !doc["password"].is<String>()) {
        message = "Expected ssid and password strings"; return false;
    }
    String ssid = doc["ssid"].as<String>(), password = doc["password"].as<String>();
    if (ssid.isEmpty() || ssid.length() > 32 || password.length() < 8 || password.length() > 63 ||
        strlen(ssid.c_str()) != ssid.length() || strlen(password.c_str()) != password.length()) {
        message = "SSID: 1-32 bytes; WPA password: 8-63 bytes"; return false;
    }
    JsonDocument saved;
    saved["ssid"] = ssid; saved["password"] = password;
    String config; serializeJson(saved, config);
    if (prefs_.putString("wifi", config) != config.length()) {
        message = "Could not save Wi-Fi configuration"; return false;
    }
    WiFi.disconnect();
    WiFi.begin(ssid.c_str(), password.c_str());
    return true;
}

void Gateway::registerRoutes() {
    const char *headers[] = {"X-Linklite"};
    server_.collectHeaders(headers, 1);
    server_.on("/", HTTP_GET, [this] {
        if (!authorize()) return;
        server_.sendHeader("Cache-Control", "no-store");
        server_.sendHeader("X-Frame-Options", "DENY");
        server_.send_P(200, "text/html; charset=utf-8", GATEWAY_PAGE);
    });
    server_.on("/api/info", HTTP_GET, [this] { if (authorize()) sendInfo(); });
    server_.on("/api/lights", HTTP_GET, [this] { if (authorize()) sendLights(); });
    server_.on("/api/state", HTTP_GET, [this] { if (authorize()) sendState(); });
    server_.on("/api/power", HTTP_POST, [this] { control(false); });
    server_.on("/api/rgb", HTTP_POST, [this] { control(true); });
    server_.on("/api/scan", HTTP_POST, [this] { startJob(Operation::Scan); });
    server_.on("/api/pair", HTTP_POST, [this] { startJob(Operation::Pair); });
    server_.on("/api/configure", HTTP_POST, [this] { startJob(Operation::Configure); });
    server_.on("/api/remove", HTTP_POST, [this] { startJob(Operation::Remove); });
    server_.on("/api/job", HTTP_GET, [this] { if (authorize()) sendJob(); });
    server_.on("/api/wifi", HTTP_POST, [this] {
        if (!authorize(true)) return;
        if (!ap_ || server_.client().localIP() != WiFi.softAPIP()) return error(403, "Use the setup Wi-Fi");
        String message;
        if (!configure(server_.arg("plain"), message)) return error(400, message.c_str());
        reply(200, "{\"saved\":true}");
    });
    server_.onNotFound([this] { error(404, "Not found"); });
}

void Gateway::sendInfo() {
    JsonDocument doc;
    doc["connected"] = WiFi.status() == WL_CONNECTED;
    doc["ssid"] = WiFi.SSID();
    doc["ip"] = WiFi.localIP().toString();
    doc["setup"] = ap_ && server_.client().localIP() == WiFi.softAPIP();
    String json;
    serializeJson(doc, json);
    reply(200, json);
}

TickType_t Gateway::controllerWait() {
    // A display read or presence scan (a few seconds) may overlap HTTP; management jobs must still
    // return busy immediately.
    std::lock_guard<std::mutex> lock(jobMutex_);
    return jobRunning_ ? 0 : pdMS_TO_TICKS(5000);
}

void Gateway::sendLights() {
    MeshController::Guard guard(controller_, controllerWait());
    if (!guard) return error(409, "Bluetooth busy; wait for the current operation");
    JsonDocument doc;
    auto lights = doc["lights"].to<JsonArray>();
    for (const auto &light : controller_.store().lights) {
        auto item = lights.add<JsonObject>();
        item["number"] = light.number;
        item["configured"] = light.configured;
    }
    String json;
    serializeJson(doc, json);
    reply(200, json);
}

void Gateway::sendState() {
    String number = server_.arg("light");
    int id = number.toInt();
    if (number != String(id) || id < 1 || id > 100) return error(400, "Invalid light number");
    MeshController::Guard guard(controller_, controllerWait());
    if (!guard) return error(409, "Bluetooth busy; wait for the current operation");
    auto *light = controller_.store().light(id);
    if (!light) return error(404, "Light not found");
    LightState state;
    if (!controller_.getState(*light, state)) return error(502, "Light did not answer");
    JsonDocument doc;
    doc["light"] = id;
    doc["on"] = state.power;
    RgbColor rgb;
    if (controller_.getColor(*light, rgb)) {
        doc["rgb"]["r"] = rgb.r;
        doc["rgb"]["g"] = rgb.g;
        doc["rgb"]["b"] = rgb.b;
    } else doc["rgb"] = nullptr;
    String json;
    serializeJson(doc, json);
    reply(200, json);
}

void Gateway::startJob(Operation operation) {
    if (!authorize(true)) return;
    if (!workerTask_) return error(503, "Bluetooth worker unavailable");
    JsonDocument body;
    String json = server_.arg("plain");
    if (json.length() > 256 || deserializeJson(body, json) || !body.is<JsonObject>())
        return error(400, "Expected a JSON object");
    std::lock_guard<std::mutex> lock(jobMutex_);
    if (jobRunning_) return error(409, "Another operation is running");
    MeshController::Guard guard(controller_, 0);
    if (!guard) return error(409, "Bluetooth busy; retry shortly");
    if (operation == Operation::Pair) {
        if (!body["address"].is<String>()) return error(400, "Select a scanned device");
        bool found = false;
        for (const auto &device : candidates_) {
            if (body["address"].as<String>() == device.address.toString().c_str()) {
                jobDevice_ = device;
                found = true;
                break;
            }
        }
        if (!found) return error(400, "Device not in scan results; scan again");
        if (controller_.store().freeNumber() < 0) return error(409, "Already 100 lights");
    } else if (operation == Operation::Configure || operation == Operation::Remove) {
        if (!body["light"].is<int>() || body["light"].as<int>() < 1 || body["light"].as<int>() > 100)
            return error(400, "Invalid light number");
        jobLight_ = body["light"].as<int>();
        if (!controller_.store().light(jobLight_)) return error(404, "Light not found");
        if (operation == Operation::Remove && (!body["confirm"].is<bool>() || !body["confirm"].as<bool>()))
            return error(400, "Explicit reset confirmation required");
    }
    jobOperation_ = operation;
    jobRunning_ = true;
    ++jobId_;
    JsonDocument response;
    response["id"] = jobId_;
    response["state"] = "running";
    jobJson_ = "";
    serializeJson(response, jobJson_);
    reply(202, jobJson_);
    xTaskNotifyGive(workerTask_);
}

void Gateway::sendJob() {
    String json;
    {
        std::lock_guard<std::mutex> lock(jobMutex_);
        json = jobJson_;
    }
    reply(200, json);
}

void Gateway::workerEntry(void *self) { static_cast<Gateway *>(self)->worker(); }

void Gateway::worker() {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        Operation operation;
        int lightNumber;
        uint32_t id;
        FoundDevice device;
        {
            std::lock_guard<std::mutex> lock(jobMutex_);
            operation = jobOperation_;
            lightNumber = jobLight_;
            device = jobDevice_;
            id = jobId_;
        }
        JsonDocument result;
        result["id"] = id;
        result["state"] = "done";
        String message;
        bool ok = false;
        {
            MeshController::Guard guard(controller_);
            if (operation == Operation::Scan) {
                auto devices = controller_.scanNew();
                auto list = result["devices"].to<JsonArray>();
                for (const auto &candidate : devices) {
                    auto item = list.add<JsonObject>();
                    item["address"] = candidate.address.toString();
                    item["rssi"] = candidate.rssi;
                }
                std::lock_guard<std::mutex> lock(jobMutex_);
                candidates_ = std::move(devices);
                ok = true;
            } else if (operation == Operation::Pair) {
                ok = controller_.pair(device, lightNumber, message);
                result["light"] = lightNumber;
                std::lock_guard<std::mutex> lock(jobMutex_);
                candidates_.clear();  // never provision a stale candidate twice
            } else if (operation == Operation::Configure) {
                ok = controller_.configureLight(lightNumber, message);
                result["light"] = lightNumber;
            } else {
                ok = controller_.remove(lightNumber, false, message);
                result["light"] = lightNumber;
            }
        }
        result["ok"] = ok;
        if (!ok) result["error"] = message;
        String json;
        serializeJson(result, json);
        {
            std::lock_guard<std::mutex> lock(jobMutex_);
            jobJson_ = json;
            jobRunning_ = false;
        }
    }
}

void Gateway::control(bool color) {
    if (!authorize(true)) return;
    String body = server_.arg("plain");
    JsonDocument doc;
    if (body.length() > 256 || deserializeJson(doc, body) || !doc["light"].is<int>() ||
        doc["light"].as<int>() < 1 || doc["light"].as<int>() > 100) return error(400, "Invalid light number or JSON");
    if (color) {
        for (const char *key : {"r", "g", "b"})
            if (!doc[key].is<int>() || doc[key].as<int>() < 0 || doc[key].as<int>() > 255)
                return error(400, "RGB channels must be integers 0-255");
    } else if (!doc["on"].is<bool>()) return error(400, "on must be a boolean");
    MeshController::Guard guard(controller_, controllerWait());
    if (!guard) return error(409, "Bluetooth busy; wait for the current operation");
    auto *light = controller_.store().light(doc["light"].as<int>());
    if (!light) return error(404, "Light not found");
    bool ok = color ? controller_.setColor(*light, {doc["r"].as<uint8_t>(), doc["g"].as<uint8_t>(), doc["b"].as<uint8_t>()})
                    : controller_.setPower(*light, doc["on"].as<bool>());
    if (!ok) return error(502, "Light did not confirm the command");
    reply(200, "{\"confirmed\":true}");
}

void Gateway::setupAp() {
    if (!ready_) return;
    WiFi.mode(WIFI_AP_STA);
    ap_ = WiFi.softAP(apName_.c_str(), password_.c_str());
    connectedAt_ = millis();
    Serial.println(ap_ ? "[wifi] Setup Wi-Fi enabled; type 'wifi access' for login" : "[wifi] Setup Wi-Fi failed");
}

bool Gateway::closeSetup() {
    if (!ready_) return false;
    // Arduino 3.3.12 destroys the AP event group before AP_STOP is dispatched.
    // Keep its event resources alive, but stop the AP radio through the IDF driver.
    if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) return false;
    ap_ = false;
    Serial.println("[wifi] Setup network closed");
    return true;
}

void Gateway::access() {
    if (!ready_) return;
    Serial.printf("Gateway user: admin\nGateway password: %s\n", password_.c_str());
    if (ap_) Serial.printf("Setup SSID: %s\nSetup password: same as gateway\nSetup URL: http://192.168.4.1\n", apName_.c_str());
}

bool Gateway::setPassword(const String &password) {
    if (!ready_ || password.length() < 8 || password.length() > 63 ||
        strlen(password.c_str()) != password.length()) return false;
    if (prefs_.putString("password", password) != password.length()) return false;
    password_ = password;
    server_.invalidateAuthentication();
    if (ap_) {
        if (!WiFi.softAP(apName_.c_str(), password_.c_str())) return false;
        esp_wifi_deauth_sta(0);  // existing clients must authenticate with the new password
    }
    return true;
}

void Gateway::status() {
    Serial.printf("Wi-Fi: %s; SSID: %s; IP: %s; setup: %s\n", WiFi.status() == WL_CONNECTED ? "connected" : "disconnected",
                  WiFi.SSID().c_str(), WiFi.localIP().toString().c_str(), ap_ ? apName_.c_str() : "off");
    if (WiFi.status() == WL_CONNECTED) Serial.printf("Gateway: http://%s.local\n", GATEWAY_HOSTNAME);
}

void Gateway::loop() {
    if (!ready_) return;
    bool connected = WiFi.status() == WL_CONNECTED;
    if (connected != connected_) {
        connected_ = connected;
        if (connected) {
            connectedAt_ = millis();
            MDNS.end();
            if (MDNS.begin(GATEWAY_HOSTNAME)) MDNS.addService("http", "tcp", 80);
            status();
        } else MDNS.end();
    }
    // Leave time to show the assigned address before closing the setup network.
    if (ap_ && connected && millis() - connectedAt_ > 60000) {
        if (!closeSetup()) connectedAt_ = millis();
    }
    server_.handleClient();
}
#endif
