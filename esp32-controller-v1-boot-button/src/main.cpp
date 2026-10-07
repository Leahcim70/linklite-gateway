// Linklite ESP32 controller (MVP): the BOOT button toggles all lights on/off.
//
// Needs a Bluetooth-capable ESP32 (S3, C3, classic ESP32). Network keys and the
// light list come from include/mesh_config.h, generated from the Mac's
// mesh_state.json by tools/gen_config.py.
#include <Arduino.h>

#include "mesh_config.h"
#include "mesh_proxy.h"

#ifndef BOOT_BUTTON_PIN
#define BOOT_BUTTON_PIN 0
#endif

MeshProxy mesh;
bool allOn = true;  // assume the lights are on, so the first press turns them off

void setAll(bool on) {
    Serial.printf("All lights %s\n", on ? "ON" : "OFF");
    if (!mesh.ensureConnected()) return;
    for (int i = 0; i < MESH_LIGHT_COUNT; i++) {
        // Each command is sent twice: mesh messages are unacknowledged here and a
        // repeat of the same state is harmless.
        bool ok = mesh.setPower(MESH_LIGHTS[i].address, on);
        delay(60);
        ok = mesh.setPower(MESH_LIGHTS[i].address, on) || ok;
        Serial.printf("  %-16s 0x%04x %s\n", MESH_LIGHTS[i].name, MESH_LIGHTS[i].address, ok ? "sent" : "FAILED");
        delay(60);
    }
}

void setup() {
    Serial.begin(115200);
    uint32_t start = millis();
    while (!Serial && millis() - start < 3000) delay(10);  // give the USB log a moment to attach
    pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
    mesh.begin();
    Serial.printf("%d light(s) configured. Press BOOT to toggle all.\n", MESH_LIGHT_COUNT);
    mesh.ensureConnected();  // connect early so the first press is instant
}

void loop() {
    static uint32_t lastStatus = 0;
    if (millis() - lastStatus > 10000) {  // periodic status for the serial log
        lastStatus = millis();
        Serial.printf("[status] %s, lights %s\n", mesh.connected() ? "connected" : "not connected",
                      allOn ? "on" : "off");
        if (!mesh.connected()) mesh.ensureConnected();
    }
    static bool lastPressed = false;
    static uint32_t lastChange = 0;
    bool pressed = digitalRead(BOOT_BUTTON_PIN) == LOW;
    if (pressed != lastPressed && millis() - lastChange > 50) {  // debounce
        lastChange = millis();
        lastPressed = pressed;
        if (pressed) {
            allOn = !allOn;
            setAll(allOn);
        }
    }
    delay(5);
}
