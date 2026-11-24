// The standalone controller: pairs, removes and controls Linklite (Tuya SIG Mesh) lights.
// Port of linklite-mac/mesh.py on top of mesh_core (messages), mesh_link (Bluetooth)
// and store (flash).
#pragma once

#include <Arduino.h>

#include <functional>
#include <map>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "mesh_core.h"
#include "mesh_link.h"
#include "store.h"
#include "color.h"

struct LightState {
    bool known = false;  // false when the light did not answer
    bool power = false;
    int brightness = 0;  // %
    int kelvin = 0;
};

class MeshController {
public:
    bool begin();
    Store &store() { return store_; }

    // The controller is used by the UI's background worker and by the main task (console,
    // pairing): hold a Guard around any use.
    struct Guard {
        explicit Guard(MeshController &c, TickType_t wait = portMAX_DELAY)
            : c_(c), locked_(xSemaphoreTake(c_.mutex_, wait) == pdTRUE) {}
        ~Guard() { if (locked_) xSemaphoreGive(c_.mutex_); }
        explicit operator bool() const { return locked_; }
        Guard(const Guard &) = delete;
        Guard &operator=(const Guard &) = delete;
        MeshController &c_;
        bool locked_;
    };

    // Connect through the nearest light of the network (lights relay for each other).
    bool ensureConnected();
    bool connected() { return link_.connected(); }
    bool subscribed() { return link_.subscribed(); }
    // Connected AND able to receive the lights' replies (finishes the setup after a fast connect).
    bool ensureReady();
    void forgetProxy();
    void loadProxy();
    void saveProxy();
    bool reconnectTimed();  // diagnostic: drop the link and connect again, with stage timings  // next connection scans instead of reusing the last light's address
    void disconnect() { link_.disconnect(); }
    // Process messages arriving while idle (e.g. the lights' time requests).
    void poll();

    // Called for every state report a light sends (replies to our reads, and changes made
    // elsewhere: phone app, wall switch). DP numbers -> raw values. Runs on the caller's task.
    std::function<void(uint16_t src, const std::map<int, uint32_t> &)> onStatus;
    // Polled while waiting for a reply: return true to stop waiting (a new command is ready to go).
    std::function<bool()> shouldCancel;

    // Control; with confirm (default) each returns true when the light reports the new value
    // back (can take seconds); without it, returns as soon as the command is sent.
    bool setPower(const Light &light, bool on, bool confirm = true);
    bool setColor(const Light &light, RgbColor rgb);
    bool getColor(const Light &light, RgbColor &rgb);
    bool setBrightness(const Light &light, int percent, bool confirm = true);  // 1-100
    bool setTemperature(const Light &light, int kelvin, bool confirm = true);  // 2700-6500
    bool getState(const Light &light, LightState &out, uint32_t timeoutMs = 2500);
    // Receive statistics (diagnostics): PDUs from the light, of which accepted as mesh messages.
    uint32_t rxPdus = 0, rxAccepted = 0, rxOther = 0;

    // Lights in pairing mode nearby.
    std::vector<FoundDevice> scanNew(uint32_t ms = 6000);
    // Pair one of them; it becomes "Light <number>" (lowest free number).
    bool pair(const FoundDevice &device, int &number, String &error);
    bool configureLight(int number, String &error);
    // Reset a light (it returns to pairing mode) and forget it. `force` forgets it
    // even when it can't be reached.
    bool remove(int number, bool force, String &error);
    // Forget a light on this remote only: no message is sent to it (it stays paired to our
    // network until it is reset by hand, e.g. switched on/off 3 times).
    bool forget(int number);
    // Throw away the network (new keys, no lights).
    bool newNetwork();

private:
    bool sendAccess(uint16_t dst, const uint8_t *payload, size_t len, const uint8_t *devKey = nullptr);
    bool nextMessage(AccessMessage &msg, uint32_t timeoutMs);
    bool request(uint16_t dst, const uint8_t *payload, size_t len, const uint8_t *devKey, uint32_t statusOpcode,
                 Bytes &params, uint32_t timeoutMs = 4000, int retries = 3);
    void handleUnsolicited(const AccessMessage &msg);
    void sendTime(uint16_t dst, uint8_t flags);
    bool setDp(const Light &light, const uint8_t *item, size_t itemLen, uint8_t dp, uint32_t value, bool confirm);
    void rememberSigOnOff(const Light &light);
    bool getSigPower(const Light &light, LightState &out, uint32_t timeoutMs);
    bool sendProxyFilter();
    bool provision(uint16_t address, uint8_t devKey[16], uint8_t &elements, String &error);
    bool configure(const Light &light, String &error);
    const uint8_t *devKeyFor(uint16_t src);

    SemaphoreHandle_t mutex_ = nullptr;
    Store store_;
    MeshCore core_;
    MeshLink link_;
    uint8_t powerTid_ = 0;
};
