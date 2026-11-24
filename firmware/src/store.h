// Persistent state of the standalone controller, all on the ESP32's own flash:
//   /mesh.json (LittleFS): network keys and lights, human-readable, exportable
//   NVS "mesh/seq": message sequence counter, reserved in blocks to spare the flash
#pragma once

#include <Arduino.h>

#include <vector>

struct Light {
    uint8_t number = 0;     // "Light <number>", 1-100; the lowest free number is reused
    uint16_t address = 0;   // mesh unicast address; never reused
    uint8_t devKey[16] = {0};
    uint8_t elements = 1;
    bool configured = true;
    bool sigOnOff = false;      // standard Generic OnOff instead of Linklite's vendor DP1
};

class Store {
public:
    static const int MAX_LIGHTS = 100;

    bool begin();                // mount flash, load state (creates a new network the first time)
    bool save();

    bool newNetwork();           // fresh random keys and no lights; old lights must be reset by hand
    String exportJson();
    bool importJson(const String &json, String &error);

    uint32_t nextSeq();          // never repeats, also across reboots

    int freeNumber() const;      // lowest free light number, or -1 when 100 lights exist
    Light *light(int number);
    const Light *lightByAddress(uint16_t address) const;
    bool addLight(const Light &light);
    bool removeLight(int number);

    uint8_t netKey[16] = {0};
    uint8_t appKey[16] = {0};
    uint32_t ivIndex = 0;
    uint16_t src = 0x0001;       // this controller's own mesh address
    uint16_t nextAddress = 0x0100;
    std::vector<Light> lights;   // sorted by number

private:
    void reserveSeq(uint32_t from);
    uint32_t seq_ = 0;
    uint32_t seqReserved_ = 0;
};
