// Phone presence: once paired, the phone is recognized by its (changing) Bluetooth address.
// When it comes near after being away, all lights are switched on. Nothing is switched off.
#pragma once
#ifdef ENABLE_PRESENCE
#include <atomic>
#include <mutex>

#include "mesh_controller.h"

class Presence {
public:
    explicit Presence(MeshController &controller) : c_(controller) {}
    void begin();
    // USB console: "" status, "pair", "forget", "rssi N". Call while holding the controller Guard.
    void command(const String &arg1, const String &arg2);

private:
    friend struct PresencePairing;
    static void taskEntry(void *self);
    void task();
    void openPairing();
    void paired(NimBLEServer *server, NimBLEConnInfo &info);
    bool pairingOpen() const;
    void switchOn();

    MeshController &c_;
    NimBLEServer *server_ = nullptr;
    std::mutex mutex_;                  // phone identity: written by the Bluetooth task when pairing
    bool paired_ = false, hasIrk_ = false;
    uint8_t irk_[16] = {0}, id_[6] = {0};
    std::atomic<uint32_t> pairUntil_{0};
    std::atomic<int> rssi_{-80};        // minimum signal to count as "near"
    std::atomic<int> lastRssi_{0};
    std::atomic<uint32_t> lastSeen_{0};
    std::atomic<bool> present_{false};
};
#endif
