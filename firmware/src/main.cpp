// Linklite standalone remote (ESP32 with Bluetooth). Everything is stored on the ESP32:
// its own mesh network, the lights (Light 1-100) and their keys.
//
// The board-specific screen/buttons and USB console share the mesh controller.
#include <Arduino.h>

#include "mesh_controller.h"
#include "ui.h"
#include "tdisplay_ui.h"
#include "gateway.h"
#include "presence.h"
#include <NimBLEDevice.h>
#include <esp_sleep.h>

#ifndef BOOT_BUTTON_PIN
#define BOOT_BUTTON_PIN 0
#endif

// Power/heat: the CPU does not need full speed (Bluetooth works from 80 MHz).
// Override at build time, e.g. -DCPU_MHZ=160.
#ifndef CPU_MHZ
#define CPU_MHZ 80
#endif

RTC_DATA_ATTR static uint16_t resetCounts[16];  // restarts per reason (survives restarts, not power-off)

MeshController controller;
#ifdef ENABLE_TDISPLAY
TDisplayUi ui(controller);
#else
Ui ui(controller);
#endif
#ifdef ENABLE_GATEWAY
Gateway gateway(controller);
#endif
#ifdef ENABLE_PRESENCE
Presence presence(controller);
#endif
bool allOn = true;  // last "all lights" command; refreshed from Light 1 on connect

void printHelp() {
    Serial.println(
        "Commands:\n"
        "  list                      lights stored on this remote\n"
        "  scan                      find lights in pairing mode\n"
        "  pair [N]                  pair the N-th light from the last scan (default 1)\n"
        "  configure N               retry setup using a saved device key\n"
        "  remove N                  forget Light N on this remote (nothing is sent to the light)\n"
        "  reset N [force]           send a reset to Light N (back to pairing mode), then forget it\n"
        "  on N|all, off N|all       power\n"
        "  bright N|all 1-100        brightness %\n"
        "  temp N|all 2700-6500      white temperature in kelvin (2700 warm, 6500 cool)\n"
        "  status N|all              read state from the light\n"
        "  rgb N|all R G B           color, each channel 0-255\n"
        "  color N|all               read RGB color from the light\n"
#ifdef ENABLE_GATEWAY
        "  wifi                      connection status and gateway address\n"
        "  wifi setup                enable protected setup Wi-Fi\n"
        "  wifi close                close setup Wi-Fi\n"
        "  wifi access               show gateway login (keep private)\n"
        "  wifi password VALUE       change setup and gateway password (8-63 bytes)\n"
        "  wifi set {json}           save ssid/password over USB\n"
#endif
#ifdef ENABLE_PRESENCE
        "  presence                  phone presence status (lights go on when it arrives)\n"
        "  presence pair             allow pairing the phone for 2 minutes\n"
        "  presence rssi -100..-30   minimum signal for 'near' (dBm, higher = closer)\n"
        "  presence forget           forget the phone\n"
#endif
        "  export                    print the stored network as JSON (backup)\n"
        "  import {json}             restore a backup (one line)\n"
        "  fire on|off N             send power like a button press, without waiting for a reply\n"
        "  reconnect                 drop the link and connect again, with stage timings\n"
        "  scanall                   list every Bluetooth device the radio hears (diagnostic)\n"
        "  stats                     Bluetooth receive counters\n"
        "  buttons                   show raw button levels (wiring test)\n"
        "  newnetwork yes            forget everything and start a new network\n"
#ifdef ENABLE_TDISPLAY
        "TTGO buttons: IO0 toggles selected band (all bands: any on -> all off); IO35 selects next (all bands first).");
#else
        "BOOT button: toggle all lights.");
#endif
}

void printState(const Light &light) {
    LightState s;
    if (controller.getState(light, s)) {
        Serial.printf("Light %d: %s", light.number, s.power ? "ON" : "OFF");
        if (s.brightness) Serial.printf(", %d%%", s.brightness);
        if (s.kelvin) Serial.printf(", %dK", s.kelvin);
        Serial.println();
    }
    else
        Serial.printf("Light %d: no answer\n", light.number);
}

// Run `fn` on Light N or on all lights ("all"); returns false if N is unknown.
template <typename Fn>
bool forLights(const String &which, Fn fn) {
    Store &store = controller.store();
    if (which == "all") {
        std::vector<Light> lights = store.lights;  // copy: fn may change the list
        for (const Light &l : lights) fn(l);
        return true;
    }
    Light *l = store.light(which.toInt());
    if (l == nullptr) {
        Serial.printf("No Light %s. Type 'list'.\n", which.c_str());
        return false;
    }
    fn(*l);
    return true;
}

void report(const char *what, const Light &l, bool ok) {
    Serial.printf("Light %d: %s %s\n", l.number, what, ok ? "(confirmed)" : "(no confirmation)");
}

std::vector<FoundDevice> lastScan;

void handleCommand(String line) {
    line.trim();
    int sp1 = line.indexOf(' ');
    String cmd = sp1 < 0 ? line : line.substring(0, sp1);
    String rest = sp1 < 0 ? "" : line.substring(sp1 + 1);
    rest.trim();
    int sp2 = rest.indexOf(' ');
    String arg1 = sp2 < 0 ? rest : rest.substring(0, sp2);
    String arg2 = sp2 < 0 ? "" : rest.substring(sp2 + 1);
    arg2.trim();
    Store &store = controller.store();

    if (cmd == "help" || cmd == "?") {
        printHelp();
    }
#ifdef ENABLE_GATEWAY
    else if (cmd == "wifi") {
        if (arg1 == "setup") gateway.setupAp();
        else if (arg1 == "close") Serial.println(gateway.closeSetup() ? "Setup closed" : "Could not close setup");
        else if (arg1 == "access") gateway.access();
        else if (arg1 == "password") {
            Serial.println(gateway.setPassword(arg2) ? "Gateway password saved" : "Password change failed (8-63 bytes required)");
        }
        else if (arg1 == "set") {
            String error;
            if (gateway.configure(arg2, error)) Serial.println("Wi-Fi saved; connecting...");
            else Serial.printf("Wi-Fi configuration failed: %s\n", error.c_str());
        } else gateway.status();
    }
#endif
#ifdef ENABLE_PRESENCE
    else if (cmd == "presence") {
        presence.command(arg1, arg2);
    }
#endif
    else if (cmd == "list") {
        if (store.lights.empty()) Serial.println("No lights yet: put one in pairing mode, then 'scan' and 'pair'.");
        for (const Light &l : store.lights) Serial.printf("Light %d  (address 0x%04x)%s\n", l.number, l.address,
                                                        l.configured ? "" : "  setup incomplete: use 'configure N'");
    } else if (cmd == "scan") {
        Serial.println("Scanning 6 s for lights in pairing mode...");
        lastScan = controller.scanNew();
        if (lastScan.empty()) Serial.println("None found. Is the light blinking (pairing mode)?");
        for (size_t i = 0; i < lastScan.size(); i++)
            Serial.printf("  %u. %s  signal %d dBm\n", (unsigned)i + 1, lastScan[i].address.toString().c_str(),
                          lastScan[i].rssi);
    } else if (cmd == "pair") {
        if (lastScan.empty()) lastScan = controller.scanNew();
        int index = arg1.length() ? arg1.toInt() : 1;
        if (index < 1 || index > (int)lastScan.size()) {
            Serial.println("No light in pairing mode found ('scan' first).");
            return;
        }
        int number;
        String error;
        uint32_t start = millis();
        if (controller.pair(lastScan[index - 1], number, error))
            Serial.printf("Paired as Light %d (%.1f s)\n", number, (millis() - start) / 1000.0);
        else
            Serial.printf("Pairing failed: %s\n", error.c_str());
        lastScan.clear();
    } else if (cmd == "configure") {
        String error;
        if (controller.configureLight(arg1.toInt(), error)) Serial.println("Configuration complete");
        else Serial.printf("Configuration failed: %s\n", error.c_str());
    } else if (cmd == "remove") {
        int n = arg1.toInt();
        if (controller.forget(n)) Serial.printf("Light %d removed from this remote\n", n);
        else Serial.printf("No Light %s. Type 'list'.\n", arg1.c_str());
    } else if (cmd == "reset") {
        String error;
        int n = arg1.toInt();
        if (controller.remove(n, arg2 == "force", error))
            Serial.printf("Light %d removed\n", n);
        else
            Serial.printf("Remove failed: %s\n", error.c_str());
    } else if (cmd == "on" || cmd == "off") {
        bool on = cmd == "on";
        forLights(arg1, [&](const Light &l) { report(on ? "ON" : "OFF", l, controller.setPower(l, on)); });
    } else if (cmd == "bright") {
        int v = arg2.toInt();
        if (v < 1 || v > 100) return (void)Serial.println("Brightness must be 1-100");
        forLights(arg1, [&](const Light &l) { report(("brightness " + String(v) + "%").c_str(), l, controller.setBrightness(l, v)); });
    } else if (cmd == "temp") {
        int v = arg2.toInt();
        if (v < 2700 || v > 6500) return (void)Serial.println("Temperature must be 2700-6500");
        forLights(arg1, [&](const Light &l) { report(("temperature " + String(v) + "K").c_str(), l, controller.setTemperature(l, v)); });
    } else if (cmd == "rgb") {
        int r, g, b;
        char extra;
        if (sscanf(arg2.c_str(), "%d %d %d %c", &r, &g, &b, &extra) != 3 ||
            r < 0 || r > 255 || g < 0 || g > 255 || b < 0 || b > 255)
            return (void)Serial.println("Usage: rgb N|all R G B (0-255)");
        forLights(arg1, [&](const Light &l) {
            report("RGB", l, controller.setColor(l, {uint8_t(r), uint8_t(g), uint8_t(b)}));
        });
    } else if (cmd == "color") {
        forLights(arg1.length() ? arg1 : String("all"), [&](const Light &l) {
            RgbColor rgb;
            if (controller.getColor(l, rgb)) Serial.printf("Light %d: RGB %u %u %u\n", l.number, rgb.r, rgb.g, rgb.b);
            else Serial.printf("Light %d: color unavailable\n", l.number);
        });
    } else if (cmd == "status") {
        forLights(arg1.length() ? arg1 : String("all"), printState);
    } else if (cmd == "export") {
        Serial.println(store.exportJson());
    } else if (cmd == "import") {
        String error;
        controller.disconnect();
        if (store.importJson(rest, error)) {
            Serial.println("Imported. Restarting...");
            delay(200);
            ESP.restart();
        }
        Serial.printf("Import failed: %s\n", error.c_str());
    } else if (cmd == "scanall") {  // diagnostic: everything the radio hears
        controller.disconnect();
        NimBLEScan *scan = NimBLEDevice::getScan();
        scan->setActiveScan(true);
        scan->setDuplicateFilter(0);
        NimBLEScanResults r = scan->getResults(6000, false);
        Serial.printf("%d devices\n", r.getCount());
        for (int i = 0; i < r.getCount(); i++) {
            const NimBLEAdvertisedDevice *d = r.getDevice(i);
            Serial.printf("  %s rssi %d name '%s' svcdata=%u uuids=%u 1827data=%u\n", d->getAddress().toString().c_str(), d->getRSSI(),
                          d->getName().c_str(), (unsigned)d->getServiceDataCount(), (unsigned)d->getServiceUUIDCount(),
                          (unsigned)d->getServiceData(NimBLEUUID((uint16_t)0x1827)).size());
            const std::string proxy = d->getServiceData(NimBLEUUID((uint16_t)0x1828));
            if (!proxy.empty()) {
                Serial.printf("    address type %u, proxy data ", d->getAddress().getType());
                for (uint8_t b : proxy) Serial.printf("%02x", b);
                Serial.println();
            }
        }
        scan->clearResults();
    } else if (cmd == "fire") {  // fire on|off N: like a button press (connect if needed, send, do not wait for a reply)
        int sp = arg2.indexOf(' ');
        String which = sp < 0 ? arg2 : arg2.substring(0, sp);
        Light *l = store.light(which.toInt());
        if (!l) return (void)Serial.println("fire on|off N");
        uint32_t t0 = millis();
        bool ok = controller.setPower(*l, arg1 == "on", false);
        Serial.printf("fired %s to Light %d: %s in %lu ms\n", arg1.c_str(), l->number, ok ? "sent" : "FAILED", (unsigned long)(millis() - t0));
    } else if (cmd == "reconnect") {
        controller.reconnectTimed();
    } else if (cmd == "stats") {
        Serial.printf("rx: %lu PDUs, %lu mesh messages accepted, %lu other; connected=%d; seq %lu\n", (unsigned long)controller.rxPdus,
                      (unsigned long)controller.rxAccepted, (unsigned long)controller.rxOther, controller.connected(), (unsigned long)0);
        Serial.printf("ui: idle %lu ms, busy=%d, screen=%d\n", (unsigned long)ui.idleMs(), ui.busy(), ui.screenOn());
    } else if (cmd == "buttons") {
        ui.raw();
    } else if (cmd == "newnetwork") {
        if (arg1 != "yes") return (void)Serial.println("This forgets all lights (they must be reset by hand). Type 'newnetwork yes'.");
        Serial.println(controller.newNetwork() ? "New network created" : "Failed");
    } else if (cmd.length()) {
        Serial.printf("Unknown command '%s'. Type 'help'.\n", cmd.c_str());
    }
}

void toggleAll() {
    Store &store = controller.store();
    if (store.lights.empty()) return (void)Serial.println("No lights paired yet");
    allOn = !allOn;
    Serial.printf("All lights %s\n", allOn ? "ON" : "OFF");
    for (const Light &l : store.lights) report(allOn ? "ON" : "OFF", l, controller.setPower(l, allOn));
}

void setup() {
    setCpuFrequencyMhz(CPU_MHZ);
    boardLedOff();
    Serial.begin(115200);
    uint32_t start = millis();
    bool woke = esp_sleep_get_wakeup_cause() != ESP_SLEEP_WAKEUP_UNDEFINED;  // from deep sleep: be fast
    while (!woke && !Serial && millis() - start < 3000) delay(10);  // let the USB console attach
    Serial.printf("[boot] start, reset reason %d\n", (int)esp_reset_reason());
    pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
    {
        int r = (int)esp_reset_reason();
        if (r >= 0 && r < 16 && resetCounts[r] < 65535) resetCounts[r]++;
    }
    ui.begin();
    if (!controller.begin()) Serial.println("Storage failed to start!");
#ifdef ENABLE_GATEWAY
    gateway.begin();
#endif
#ifdef ENABLE_PRESENCE
    presence.begin();
#endif
    Serial.printf("Linklite remote: %u light(s) stored. Type 'help'.\n", (unsigned)controller.store().lights.size());
}

// Why did the chip (re)start? Printed again a little after boot, when a USB console has re-attached, with
// a count per reason that survives restarts (not power-offs): panic/watchdog/brownout mean a real fault.

static void reportBoot() {
    static bool done = false;
    if (done || millis() < 2500) return;
    done = true;
    static const char *names[] = {"unknown", "power-on", "external pin", "software", "PANIC (crash)", "interrupt watchdog",
                                  "task watchdog", "other watchdog", "deep-sleep wake", "BROWNOUT (power dip)", "sdio"};
    int r = (int)esp_reset_reason();
    if (r < 0 || r > 10) r = 0;
    Serial.printf("[boot] reason: %s; counts since power-on:", names[r]);
    for (int i = 0; i <= 10; i++)
        if (resetCounts[i]) Serial.printf(" %s=%u", names[i], resetCounts[i]);
    Serial.println();
}

void loop() {
    reportBoot();
    static String line;
    while (Serial.available()) {
        char c = Serial.read();
        ui.touch();
        ui.noteConsole();
        if (c == '\n' || c == '\r') {
            line.trim();
            if (line.length()) {
                if (line.startsWith("wifi set ")) Serial.println("> wifi set [redacted]");
                else if (line.startsWith("wifi password ")) Serial.println("> wifi password [redacted]");
                else Serial.printf("> %s\n", line.c_str());
                MeshController::Guard guard(controller, 0);
                uint32_t t0 = millis();
                if (guard) handleCommand(line);
                else Serial.println("Bluetooth busy; retry after the current operation");
                Serial.printf("  (%lu ms)\n", (unsigned long)(millis() - t0));
            }
            line = "";
        } else if (line.length() < 16384) {  // 'import' of a 100-light backup is ~10 kB
            line += c;
        }
    }

#ifndef ENABLE_TDISPLAY
    static bool lastPressed = false;
    static uint32_t lastChange = 0;
    bool pressed = digitalRead(BOOT_BUTTON_PIN) == LOW;
    if (pressed != lastPressed && millis() - lastChange > 50) {  // debounce
        lastChange = millis();
        lastPressed = pressed;
        ui.wake();
        if (pressed) {
            MeshController::Guard guard(controller, 0);
            if (guard) toggleAll();
        }
    }

#endif

    ui.loop();
#ifdef ENABLE_GATEWAY
    gateway.loop();
    {
        MeshController::Guard guard(controller, 0);
        if (guard) controller.poll();
    }
#endif
    delay(ui.screenOn() ? 10 : 20);  // poll the buttons less often while the screen is off (saves power)
}
