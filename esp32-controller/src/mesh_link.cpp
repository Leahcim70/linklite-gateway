#include "mesh_link.h"

#include <Arduino.h>

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include <Preferences.h>

#include <algorithm>

namespace {

const uint16_t PROV_SERVICE = 0x1827, PROV_IN = 0x2ADB, PROV_OUT = 0x2ADC;
const uint16_t PROXY_SERVICE = 0x1828, PROXY_IN = 0x2ADD, PROXY_OUT = 0x2ADE;

// Notifications arrive on the Bluetooth task; they are copied into this queue and
// processed on the main loop.
struct Chunk {
    uint16_t len;
    uint8_t data[247];
};
QueueHandle_t chunks = nullptr;

void onNotify(NimBLERemoteCharacteristic *, uint8_t *data, size_t len, bool) {
    Chunk c;
    c.len = len > sizeof(c.data) ? sizeof(c.data) : len;
    memcpy(c.data, data, c.len);
    xQueueSend(chunks, &c, 0);
}

}  // namespace

// Power/heat vs range and speed. Override at build time (platformio.ini build_flags).
#ifndef BLE_TX_DBM
#define BLE_TX_DBM 0  // radio transmit power; the light is usually a few metres away. Raise if it goes "offline".
#endif
#ifndef BLE_CONN_MIN
#define BLE_CONN_MIN 24  // connection interval, 1.25 ms units: 30-40 ms (command latency +~20 ms, far fewer wake-ups)
#define BLE_CONN_MAX 32
#endif

void MeshLink::begin() {
    NimBLEDevice::init("");
    NimBLEDevice::setPower(BLE_TX_DBM);
    loadCache();
    NimBLEDevice::setMTU(185);
    chunks = xQueueCreate(48, sizeof(Chunk));
}

std::vector<FoundDevice> MeshLink::scanUnprovisioned(uint32_t ms) {
    std::vector<FoundDevice> found;
    NimBLEScan *scan = NimBLEDevice::getScan();
    scan->setActiveScan(true);
    scan->setDuplicateFilter(0);  // else the controller drops the scan response that carries the service data
    NimBLEScanResults results = scan->getResults(ms, false);
    for (int i = 0; i < results.getCount(); i++) {
        const NimBLEAdvertisedDevice *dev = results.getDevice(i);
        if (!dev->getServiceData(NimBLEUUID(PROV_SERVICE)).empty())
            found.emplace_back(dev->getAddress(), dev->getRSSI());
    }
    scan->clearResults();
    std::sort(found.begin(), found.end(), [](const FoundDevice &a, const FoundDevice &b) { return a.rssi > b.rssi; });
    return found;
}

bool MeshLink::findProxy(const uint8_t networkId[8], uint32_t ms, FoundDevice &out) {
    NimBLEScan *scan = NimBLEDevice::getScan();
    scan->setActiveScan(true);
    scan->setDuplicateFilter(0);  // else the controller drops the scan response that carries the service data
    // Scan in short slices and stop at the first sighting (the light advertises every 100-300 ms),
    // instead of always waiting for the whole period.
    bool found = false;
    for (uint32_t t0 = millis(); !found && millis() - t0 < ms;) {
        NimBLEScanResults results = scan->getResults(300, false);
        for (int i = 0; i < results.getCount(); i++) {
            const NimBLEAdvertisedDevice *dev = results.getDevice(i);
            std::string data = dev->getServiceData(NimBLEUUID(PROXY_SERVICE));
            // Network ID advertisement: type 0x00 + 8-byte Network ID
            if (data.size() >= 9 && (uint8_t)data[0] == 0x00 && memcmp(data.data() + 1, networkId, 8) == 0 &&
                (!found || dev->getRSSI() > out.rssi)) {
                out = FoundDevice(dev->getAddress(), dev->getRSSI());
                found = true;
            }
        }
        scan->clearResults();
    }
    return found;
}

bool MeshLink::connect(const NimBLEAddress &address, uint32_t timeoutMs, bool exchangeMTU) {
    disconnect();
    if (client_ == nullptr) client_ = NimBLEDevice::createClient();
    client_->setConnectTimeout(timeoutMs);
    client_->setConnectionParams(6, 12, 0, 400);  // ask for a fast link in the connection request itself
    uint32_t t0 = millis();
    if (!client_->connect(address, true, false, exchangeMTU)) return false;
    uint32_t t1 = millis();
    client_->updateConnParams(6, 12, 0, 400);  // fastest link while setting up; relaxed afterwards
    // No full service discovery: findCharacteristic asks for just the services we need (a refresh would
    // also free the characteristic objects found before).
    Serial.printf("[conn] link %lu ms (interval %.1f ms, latency %u)\n", (unsigned long)(t1 - t0), client_->getConnInfo().getConnInterval() * 1.25, (unsigned)client_->getConnInfo().getConnLatency());
    xQueueReset(chunks);
    sar_.clear();
    return true;
}

NimBLERemoteCharacteristic *MeshLink::findCharacteristic(uint16_t uuid) {
    // Telink lights keep the proxy characteristics in the vendor service 0x7FDD and the provisioning
    // ones in 0x1827 (the standard 0x1828 / 0x1827 services come first for other lights). Asking for
    // a service by UUID discovers only that service: much faster than walking all of them.
    static const uint16_t SERVICES[] = {0x7FDD, 0x1828, 0x1827};
    for (uint16_t s : SERVICES) {
        NimBLERemoteService *svc = client_->getService(NimBLEUUID(s));
        if (svc == nullptr) continue;
        if (NimBLERemoteCharacteristic *c = svc->getCharacteristic(NimBLEUUID(uuid))) return c;
    }
    // Search every service: Telink lights keep the proxy characteristics in a vendor
    // service (0x7FDD) while unprovisioned.
    for (NimBLERemoteService *svc : client_->getServices(false)) {
        NimBLERemoteCharacteristic *c = svc->getCharacteristic(NimBLEUUID(uuid));
        if (c) return c;
    }
    return nullptr;
}

bool MeshLink::useCharacteristics(uint16_t inUuid, uint16_t outUuid) {
    NimBLERemoteCharacteristic *in = findCharacteristic(inUuid);
    NimBLERemoteCharacteristic *out = findCharacteristic(outUuid);
    if (in == nullptr || out == nullptr) {  // unusual service layout: full discovery, then look again
        client_->getServices(true);          // (refreshing frees the objects found before: look up both again)
        in = findCharacteristic(inUuid);
        out = findCharacteristic(outUuid);
    }
    if (in == nullptr || out == nullptr) {
        Serial.printf("  characteristics missing: in=%d out=%d\n", in != nullptr, out != nullptr);
        return false;
    }
    bool sub = out->subscribe(true, onNotify);
    if (!sub) return false;
    in_ = in;
    client_->updateConnParams(BLE_CONN_MIN, BLE_CONN_MAX, 0, 400);  // setup done: the power-saving interval
    return true;
}

bool MeshLink::connectProvisioning(const NimBLEAddress &address) {
    if (!connect(address)) return false;
    if (!useCharacteristics(PROV_IN, PROV_OUT)) {
        disconnect();
        return false;
    }
    return true;
}

void MeshLink::loadCache() {
    Preferences p;
    if (!p.begin("link", true)) return;
    cachedIn_ = p.getUShort("hin", 0);
    cachedAddr_ = p.getString("hadr", "").c_str();
    p.end();
}

void MeshLink::saveCache() {
    Preferences p;
    if (!p.begin("link", false)) return;
    p.putUShort("hin", cachedIn_);
    p.putString("hadr", cachedAddr_.c_str());
    p.end();
}

bool MeshLink::writeIn(const uint8_t *data, size_t len) {
    if (in_ != nullptr) return in_->writeValue(data, len, false);
    if (inHandle_ == 0 || client_ == nullptr) return false;
    return ble_gattc_write_no_rsp_flat(client_->getConnHandle(), inHandle_, data, len) == 0;
}

bool MeshLink::hasFastPath(const NimBLEAddress &address) { return cachedIn_ != 0 && cachedAddr_ == address.toString(); }

bool MeshLink::connectProxyFast(const NimBLEAddress &address, uint32_t timeoutMs) {
    if (!hasFastPath(address) || !connect(address, timeoutMs, false)) return false;
    in_ = nullptr;
    inHandle_ = cachedIn_;  // write to this handle directly
    return true;
}

bool MeshLink::completeSetup() {
    if (in_ != nullptr) return true;
    if (!connected()) return false;
    if (!useCharacteristics(PROXY_IN, PROXY_OUT)) return false;  // discovery + subscribe, as in a normal connect
    inHandle_ = 0;
    return true;
}

bool MeshLink::connectProxy(const NimBLEAddress &address, uint32_t timeoutMs) {
    if (!connect(address, timeoutMs)) return false;
    uint32_t t = millis();
    bool chars = useCharacteristics(PROXY_IN, PROXY_OUT);
    Serial.printf("[conn] subscribe %lu ms\n", (unsigned long)(millis() - t));
    if (chars && in_ != nullptr) {  // remember where the data-in characteristic is, for the fast path
        std::string addr = address.toString();
        if (cachedIn_ != in_->getHandle() || cachedAddr_ != addr) {
            cachedIn_ = in_->getHandle();
            cachedAddr_ = addr;
            saveCache();
        }
    }
    if (!chars) {
        disconnect();
        return false;
    }
    return true;
}

bool MeshLink::switchToProxy() { return connected() && useCharacteristics(PROXY_IN, PROXY_OUT); }

bool MeshLink::connected() { return client_ != nullptr && client_->isConnected() && (in_ != nullptr || inHandle_ != 0); }

void MeshLink::disconnect() {
    if (client_ != nullptr && client_->isConnected()) client_->disconnect();
    in_ = nullptr;
    inHandle_ = 0;
}

bool MeshLink::advertise(const uint8_t *networkPdu, size_t len, uint32_t ms, uint8_t adType) {
    if (len + 2 > 31) return false;  // legacy advertising data limit
    uint8_t ad[31];
    ad[0] = len + 1;
    ad[1] = adType;  // 0x2A = Mesh Message
    memcpy(ad + 2, networkPdu, len);
    NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
    adv->stop();
    NimBLEAdvertisementData data;
    data.addData(ad, len + 2);
    adv->setAdvertisementData(data);
    adv->enableScanResponse(false);
    adv->setConnectableMode(0);  // non-connectable
    adv->setMinInterval(32);     // 20 ms
    adv->setMaxInterval(40);     // 25 ms
    if (!adv->start()) return false;
    delay(ms);
    adv->stop();
    return true;
}

bool MeshLink::send(uint8_t type, const uint8_t *pdu, size_t len) {
    if (!connected()) return false;
    size_t chunk = client_->getMTU() - 3 - 1;
    uint8_t buf[248];
    if (len <= chunk) {
        buf[0] = type;
        memcpy(buf + 1, pdu, len);
        return writeIn(buf, len + 1);
    }
    for (size_t off = 0; off < len; off += chunk) {  // SAR: first, continuation..., last
        size_t n = std::min(chunk, len - off);
        buf[0] = (off == 0 ? 0x40 : (off + n >= len ? 0xC0 : 0x80)) | type;
        memcpy(buf + 1, pdu + off, n);
        if (!writeIn(buf, n + 1)) return false;
    }
    return true;
}

bool MeshLink::recv(uint8_t &type, Bytes &pdu, uint32_t timeoutMs) {
    uint32_t start = millis();
    Chunk c;
    while (true) {
        uint32_t elapsed = millis() - start;
        if (elapsed >= timeoutMs) return false;
        if (xQueueReceive(chunks, &c, pdMS_TO_TICKS(timeoutMs - elapsed)) != pdTRUE) return false;
        if (c.len == 0) continue;
        uint8_t sar = c.data[0] >> 6;
        type = c.data[0] & 0x3F;
        if (sar == 0) {
            pdu.assign(c.data + 1, c.data + c.len);
            return true;
        }
        if (sar == 1) sar_.assign(c.data + 1, c.data + c.len);
        else sar_.insert(sar_.end(), c.data + 1, c.data + c.len);
        if (sar == 3) {
            pdu = sar_;
            sar_.clear();
            return true;
        }
    }
}
