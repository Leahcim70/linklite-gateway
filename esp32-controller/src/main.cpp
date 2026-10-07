// Linklite standalone remote (ESP32 with Bluetooth). Everything is stored on the ESP32:
// its own mesh network, the lights (Light 1-100) and their keys.
//
// For now: the BOOT button toggles all lights, and a USB serial console offers the
// other functions (type "help"). Planned: 4 buttons + OLED screen.
#include <Arduino.h>

#include "mesh_controller.h"
#include "ui.h"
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
Ui ui(controller);
bool allOn = true;  // last "all lights" command; refreshed from Light 1 on connect

void printHelp() {
    Serial.println(
        "Commands:\n"
        "  list                      lights stored on this remote\n"
        "  scan                      find lights in pairing mode\n"
        "  pair [N]                  pair the N-th light from the last scan (default 1)\n"
        "  remove N                  forget Light N on this remote (nothing is sent to the light)\n"
        "  reset N [force]           send a reset to Light N (back to pairing mode), then forget it\n"
        "  on N|all, off N|all       power\n"
        "  bright N|all 1-100        brightness %\n"
        "  temp N|all 2700-6500      white temperature in kelvin (2700 warm, 6500 cool)\n"
        "  status N|all              read state from the light\n"
        "  export                    print the stored network as JSON (backup)\n"
        "  import {json}             restore a backup (one line)\n"
        "  buttons                   show raw button levels (wiring test)\n"
        "  newnetwork yes            forget everything and start a new network\n"
        "BOOT button: toggle all lights.");
}

void printState(const Light &light) {
    LightState s;
    if (controller.getState(light, s))
        Serial.printf("Light %d: %s, %d%%, %dK\n", light.number, s.power ? "ON" : "OFF", s.brightness, s.kelvin);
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
    } else if (cmd == "list") {
        if (store.lights.empty()) Serial.println("No lights yet: put one in pairing mode, then 'scan' and 'pair'.");
        for (const Light &l : store.lights) Serial.printf("Light %d  (address 0x%04x)\n", l.number, l.address);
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
        }
        scan->clearResults();
    } else if (cmd == "advscan") {  // diagnostic: which devices send mesh advertisements (AD types 0x29 PB-ADV, 0x2A message, 0x2B beacon)?
        controller.disconnect();
        NimBLEScan *scan = NimBLEDevice::getScan();
        scan->setActiveScan(false);
        scan->setDuplicateFilter(0);
        NimBLEScanResults r = scan->getResults(8000, false);
        int found = 0;
        for (int i = 0; i < r.getCount(); i++) {
            const NimBLEAdvertisedDevice *d = r.getDevice(i);
            std::vector<uint8_t> p = d->getPayload();
            for (size_t pos = 0; pos + 1 < p.size();) {
                uint8_t len = p[pos], type = pos + 1 < p.size() ? p[pos + 1] : 0;
                if (len == 0) break;
                if (type == 0x29 || type == 0x2A || type == 0x2B) {
                    Serial.printf("  %s rssi %d: AD type 0x%02x, %u bytes\n", d->getAddress().toString().c_str(), d->getRSSI(), type, len - 1);
                    found++;
                }
                pos += len + 1;
            }
        }
        Serial.printf("%d devices, %d mesh advertisement(s)\n", r.getCount(), found);
        scan->setActiveScan(true);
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
    } else if (cmd == "advpower") {  // advpower <hex dst> on|off
        uint16_t dst = (uint16_t)strtoul(arg1.c_str(), nullptr, 16);
        Serial.printf("advertised power %s to 0x%04x: %s\n", arg2 == "on" ? "ON" : "OFF", dst, controller.advPowerTo(dst, arg2 == "on", 1500) ? "sent" : "failed");
    } else if (cmd == "advtest") {
        Serial.println(controller.advTest(8000) ? "advertised ADVTEST for 8 s" : "advertise failed");
    } else if (cmd == "advmode") {
        bool on = arg1 == "on";
        controller.setAdvMode(on, arg2.length() ? arg2.toInt() : 500);
        Serial.printf("Advertising mode %s (commands %s)\n", on ? "ON" : "off", on ? "broadcast, no connection, unconfirmed" : "over the connection");
    } else if (cmd == "boost") {
        ui.boost(1500);
        Serial.printf("CPU %lu MHz (boosted)\n", (unsigned long)getCpuFrequencyMhz());
    } else if (cmd == "cpu") {
        Serial.printf("CPU %lu MHz\n", (unsigned long)getCpuFrequencyMhz());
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
            if (line.length()) {
                Serial.printf("> %s\n", line.c_str());
                MeshController::Guard guard(controller);
                uint32_t t0 = millis();
                handleCommand(line);
                Serial.printf("  (%lu ms)\n", (unsigned long)(millis() - t0));
            }
            line = "";
        } else if (line.length() < 16384) {  // 'import' of a 100-light backup is ~10 kB
            line += c;
        }
    }

    static bool lastPressed = false;
    static uint32_t lastChange = 0;
    bool pressed = digitalRead(BOOT_BUTTON_PIN) == LOW;
    if (pressed != lastPressed && millis() - lastChange > 50) {  // debounce
        lastChange = millis();
        lastPressed = pressed;
        ui.wake();
        if (pressed) {
            MeshController::Guard guard(controller);
            toggleAll();
        }
    }

    static uint32_t lastBeat = 0;
    if (millis() - lastBeat > 30000) {  // heartbeat for the USB console
        lastBeat = millis();
        Serial.printf("[alive] %lu s, %u light(s)\n", millis() / 1000, (unsigned)controller.store().lights.size());
    }

    ui.loop();
    delay(ui.screenOn() ? 10 : 20);  // poll the buttons less often while the screen is off (saves power)
}
