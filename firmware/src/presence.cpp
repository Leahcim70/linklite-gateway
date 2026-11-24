#ifdef ENABLE_PRESENCE
#include "presence.h"

#include <Preferences.h>

#include "rpa.h"

#ifndef PRESENCE_AWAY_S
#define PRESENCE_AWAY_S 600  // not seen this long = away; the next sighting switches the lights on again
#endif

namespace {
const uint32_t SCAN_MS = 3000, PAUSE_MS = 5000;  // scan duty cycle (the mesh link is free in the pauses)
const uint32_t PAIR_WINDOW_MS = 120000;
const uint32_t BOOT_GRACE_MS = 120000;           // a phone already here at boot (power cut) does not switch
}  // namespace

// In NimBLE's ble_gap.c, not in its public header.
extern "C" void ble_gap_conn_foreach_handle(ble_gap_conn_foreach_handle_fn *cb, void *arg);

// Starting the GATT server re-registers all services and asserts (reboot) if any connection exists,
// and a disconnect only completes a moment later: wait for it.
static bool waitNoConnections(uint32_t ms) {
    for (uint32_t t0 = millis(); millis() - t0 < ms; delay(20)) {
        int count = 0;
        ble_gap_conn_foreach_handle([](uint16_t, void *n) { ++*static_cast<int *>(n); return 0; }, &count);
        if (count == 0 && !ble_gap_conn_active() && !ble_gap_disc_active()) return true;
    }
    return false;
}

struct PresencePairing : NimBLEServerCallbacks {
    explicit PresencePairing(Presence &p) : p_(p) {}
    void onConnect(NimBLEServer *server, NimBLEConnInfo &info) override {
        Serial.printf("[presence] connection from %s%s\n", info.getAddress().toString().c_str(),
                      p_.pairingOpen() ? ", pairing..." : " refused (pairing closed)");
        if (!p_.pairingOpen()) server->disconnect(info);
        else NimBLEDevice::startSecurity(info.getConnHandle());  // ask the phone to pair right away
    }
    void onAuthenticationComplete(NimBLEConnInfo &info) override { p_.paired(p_.server_, info); }
    Presence &p_;
};

void Presence::begin() {
    Preferences p;
    if (p.begin("presence", true)) {
        paired_ = p.getBytes("id", id_, sizeof(id_)) == sizeof(id_);
        hasIrk_ = p.getBytes("irk", irk_, sizeof(irk_)) == sizeof(irk_);
        rssi_ = p.getInt("rssi", -80);
        p.end();
    }
    xTaskCreate(taskEntry, "presence", 4096, this, 1, nullptr);
}

bool Presence::pairingOpen() const {
    uint32_t until = pairUntil_;
    return until != 0 && int32_t(until - millis()) > 0;
}

void Presence::openPairing() {
    if (server_ == nullptr) {
        NimBLEDevice::setSecurityAuth(true, false, true);  // bond, "just works", secure connections
        NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);
        NimBLEDevice::setSecurityInitKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);
        NimBLEDevice::setSecurityRespKey(BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID);  // we need its IRK
        NimBLEDevice::setDeviceName("Linklite");
        server_ = NimBLEDevice::createServer();
        server_->setCallbacks(new PresencePairing(*this));
        server_->advertiseOnDisconnect(false);
        // Heart-rate service so phones list it as an accessory; reading the value also forces pairing.
        NimBLEService *svc = server_->createService(NimBLEUUID((uint16_t)0x180D));
        svc->createCharacteristic(NimBLEUUID((uint16_t)0x2A38), NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC)
            ->setValue((uint8_t)1);
        NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
        adv->setName("Linklite");
        adv->addServiceUUID(NimBLEUUID((uint16_t)0x180D));
    }
    c_.disconnect();  // the GATT server can only be started without open connections
    if (!waitNoConnections(3000)) return (void)Serial.println("[presence] Bluetooth still connected; try again");
    pairUntil_ = millis() + PAIR_WINDOW_MS;
    if (!server_->start() || !NimBLEDevice::getAdvertising()->start(PAIR_WINDOW_MS)) {
        pairUntil_ = 0;
        Serial.println("[presence] Could not start advertising");
        return;
    }
    Serial.println("[presence] Pairing open for 2 minutes: on the phone, Bluetooth settings -> 'Linklite' -> pair.\n"
                   "  iPhone: if it is not listed, connect with nRF Connect or LightBlue and accept the pairing request.");
}

// Bluetooth task: the phone finished pairing; keep its identity (address + IRK).
void Presence::paired(NimBLEServer *server, NimBLEConnInfo &info) {
    if (!pairingOpen() || !info.isEncrypted() || !info.isBonded()) {
        Serial.println("[presence] Pairing failed or not allowed");
        server->disconnect(info);
        return;
    }
    NimBLEAddress id = info.getIdAddress();
    ble_store_key_sec key{};
    key.peer_addr = *id.getBase();
    ble_store_value_sec sec{};
    bool irk = ble_store_read_peer_sec(&key, &sec) == 0 && sec.irk_present;
    Preferences p;
    if (p.begin("presence", false)) {
        p.putBytes("id", id.getVal(), 6);
        if (irk) p.putBytes("irk", sec.irk, 16);
        else p.remove("irk");
        p.end();
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        memcpy(id_, id.getVal(), 6);
        if (irk) memcpy(irk_, sec.irk, 16);
        hasIrk_ = irk;
        paired_ = true;
    }
    present_ = true;  // it is here right now: no switching on for the pairing itself
    lastSeen_ = millis();
    pairUntil_ = 0;
    NimBLEDevice::getAdvertising()->stop();
    server->disconnect(info);
    Serial.printf("[presence] Phone paired (%s)%s\n", id.toString().c_str(),
                  irk ? "" : "; it sent no IRK: recognized only if it advertises this fixed address");
}

void Presence::taskEntry(void *self) { static_cast<Presence *>(self)->task(); }

void Presence::task() {
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(PAUSE_MS));
        uint8_t irk[16], id[6];
        bool hasIrk;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!paired_) continue;
            memcpy(irk, irk_, 16);
            memcpy(id, id_, 6);
            hasIrk = hasIrk_;
        }
        MeshController::Guard guard(c_, 0);  // the Bluetooth radio is busy (command, pairing): next round
        if (!guard) continue;
        NimBLEScan *scan = NimBLEDevice::getScan();
        scan->setActiveScan(false);  // phones put everything needed in the advertisement itself
        scan->setDuplicateFilter(1);
        NimBLEScanResults results = scan->getResults(SCAN_MS, false);
        int best = -128;
        for (int i = 0; i < results.getCount(); i++) {
            const NimBLEAdvertisedDevice *dev = results.getDevice(i);
            const uint8_t *addr = dev->getAddress().getVal();
            if (((hasIrk && rpaMatches(irk, addr)) || memcmp(addr, id, 6) == 0) && dev->getRSSI() > best)
                best = dev->getRSSI();
        }
        scan->clearResults();
        if (best > -128) lastRssi_ = best;
        if (best >= rssi_) {
            lastSeen_ = millis();
            if (!present_) {
                present_ = true;
                Serial.printf("[presence] Phone arrived (%d dBm)\n", best);
                if (millis() > BOOT_GRACE_MS) switchOn();
            }
        } else if (present_ && millis() - lastSeen_ > PRESENCE_AWAY_S * 1000UL) {
            present_ = false;
            Serial.println("[presence] Phone away");
        }
    }
}

void Presence::switchOn() {
    std::vector<Light> lights = c_.store().lights;
    for (const Light &l : lights)
        Serial.printf("[presence] Light %d ON %s\n", l.number, c_.setPower(l, true) ? "(confirmed)" : "(no confirmation)");
}

void Presence::command(const String &arg1, const String &arg2) {
    if (arg1 == "pair") return openPairing();
    if (arg1 == "forget") {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            paired_ = hasIrk_ = false;
        }
        Preferences p;
        if (p.begin("presence", false)) {
            p.remove("id");
            p.remove("irk");
            p.end();
        }
        NimBLEDevice::deleteAllBonds();
        return (void)Serial.println("Phone forgotten (also remove 'Linklite' in the phone's Bluetooth settings)");
    }
    if (arg1 == "rssi") {
        int v = arg2.toInt();
        if (v < -100 || v > -30) return (void)Serial.println("Usage: presence rssi -100..-30 (dBm, higher = closer)");
        rssi_ = v;
        Preferences p;
        if (p.begin("presence", false)) {
            p.putInt("rssi", v);
            p.end();
        }
    }
    bool paired;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        paired = paired_;
    }
    if (!paired) return (void)Serial.println("No phone paired: 'presence pair'");
    Serial.printf("Phone: %s; threshold %d dBm; last seen %s", present_ ? "present" : "away", (int)rssi_,
                  lastSeen_ ? "" : "never\n");
    if (lastSeen_) Serial.printf("%lu s ago, last signal %d dBm\n", (unsigned long)((millis() - lastSeen_) / 1000), (int)lastRssi_);
}
#endif
