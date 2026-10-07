#include "mesh_proxy.h"

#include <Preferences.h>
#include <string.h>

#include "mesh_config.h"
#include "mesh_packet.h"

namespace {

const NimBLEUUID PROXY_SERVICE((uint16_t)0x1828);
const NimBLEUUID PROXY_DATA_IN((uint16_t)0x2ADD);
const NimBLEUUID PROXY_DATA_OUT((uint16_t)0x2ADE);

const uint8_t PDU_NETWORK = 0x00;
const uint8_t TTL = 7;

// Sequence numbers must never repeat (lights drop replayed ones), so they are
// reserved in flash in blocks: a reboot skips to the next block.
const uint32_t SEQ_BLOCK = 256;

// Tuya vendor model "DP set" opcode (company 0x07D0).
const uint8_t TUYA_DP_SET[3] = {0xC9, 0xD0, 0x07};
const uint8_t DP_POWER = 1, DP_BRIGHTNESS = 3;
const uint8_t DP_TYPE_BOOL = 1, DP_TYPE_VALUE = 2;

Preferences prefs;

const MeshKeys KEYS = {MESH_NID, MESH_AID, MESH_IV_INDEX, MESH_ENC_KEY, MESH_PRIVACY_KEY, MESH_APP_KEY};

void put32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

}  // namespace

void MeshProxy::begin() {
    NimBLEDevice::init("");
    NimBLEDevice::setMTU(185);
    prefs.begin("mesh", false);
    seq = prefs.getUInt("seq", 0);
    seqReserved = seq + SEQ_BLOCK;
    prefs.putUInt("seq", seqReserved);
    Serial.printf("Mesh controller 0x%04x, starting at seq %u\n", MESH_SRC_ADDR, (unsigned)seq);
}

uint32_t MeshProxy::nextSeq() {
    if (seq >= seqReserved) {
        seqReserved = seq + SEQ_BLOCK;
        prefs.putUInt("seq", seqReserved);
    }
    return seq++;
}

bool MeshProxy::connected() {
    return client != nullptr && client->isConnected() && dataIn != nullptr;
}

bool MeshProxy::ensureConnected() {
    if (connected()) return true;
    dataIn = nullptr;

    Serial.println("Scanning for a light of the network...");
    NimBLEScan *scan = NimBLEDevice::getScan();
    scan->setActiveScan(true);
    NimBLEScanResults results = scan->getResults(5000, false);

    const NimBLEAdvertisedDevice *best = nullptr;
    for (int i = 0; i < results.getCount(); i++) {
        const NimBLEAdvertisedDevice *dev = results.getDevice(i);
        std::string data = dev->getServiceData(PROXY_SERVICE);
        // Proxy advertisement with Network ID: type 0x00 + 8-byte network ID
        if (data.size() >= 9 && (uint8_t)data[0] == 0x00 && memcmp(data.data() + 1, MESH_NETWORK_ID, 8) == 0) {
            if (best == nullptr || dev->getRSSI() > best->getRSSI()) best = dev;
        }
    }
    if (best == nullptr) {
        Serial.println("No light found (powered? phone app / Mac server disconnected?)");
        return false;
    }

    if (client == nullptr) client = NimBLEDevice::createClient();
    Serial.printf("Connecting to %s (rssi %d)\n", best->getAddress().toString().c_str(), best->getRSSI());
    if (!client->connect(best)) {
        Serial.println("Connect failed");
        return false;
    }
    NimBLERemoteService *svc = client->getService(PROXY_SERVICE);
    NimBLERemoteCharacteristic *out = svc ? svc->getCharacteristic(PROXY_DATA_OUT) : nullptr;
    dataIn = svc ? svc->getCharacteristic(PROXY_DATA_IN) : nullptr;
    if (dataIn == nullptr || out == nullptr) {
        Serial.println("Not a mesh proxy");
        client->disconnect();
        dataIn = nullptr;
        return false;
    }
    // Replies are not decoded yet, but subscribing keeps the proxy happy.
    out->subscribe(true, [](NimBLERemoteCharacteristic *, uint8_t *, size_t, bool) {});
    Serial.printf("Connected, MTU %u\n", client->getMTU());
    return true;
}

// Proxy PDU over GATT, split into SAR segments if it does not fit the MTU.
bool MeshProxy::sendProxyPdu(uint8_t type, const uint8_t *pdu, size_t len) {
    size_t chunk = client->getMTU() - 3 - 1;
    if (len <= chunk) {
        uint8_t buf[200];
        buf[0] = type;
        memcpy(buf + 1, pdu, len);
        return dataIn->writeValue(buf, len + 1, false);
    }
    for (size_t off = 0; off < len; off += chunk) {
        size_t n = (len - off < chunk) ? len - off : chunk;
        uint8_t sar = off == 0 ? 0x40 : (off + n >= len ? 0xC0 : 0x80);
        uint8_t buf[200];
        buf[0] = sar | type;
        memcpy(buf + 1, pdu + off, n);
        if (!dataIn->writeValue(buf, n + 1, false)) return false;
    }
    return true;
}

// Unsegmented access message encrypted with the app key (payload up to 11 bytes).
bool MeshProxy::sendAccess(uint16_t dst, const uint8_t *payload, size_t len) {
    if (!ensureConnected()) return false;
    uint8_t pdu[MESH_MAX_PDU];
    size_t n = meshBuildAccessPdu(KEYS, nextSeq(), MESH_SRC_ADDR, dst, TTL, payload, len, pdu);
    return n > 0 && sendProxyPdu(PDU_NETWORK, pdu, n);
}

// Tuya DP set: opcode C9 D0 07, then 0x01 + [dp id, type, value...]
bool MeshProxy::sendTuyaDp(uint16_t dst, const uint8_t *item, size_t itemLen) {
    uint8_t payload[11];
    memcpy(payload, TUYA_DP_SET, 3);
    payload[3] = 0x01;
    memcpy(payload + 4, item, itemLen);
    return sendAccess(dst, payload, 4 + itemLen);
}

bool MeshProxy::setPower(uint16_t dst, bool on) {
    uint8_t item[3] = {DP_POWER, DP_TYPE_BOOL, (uint8_t)(on ? 1 : 0)};
    return sendTuyaDp(dst, item, sizeof(item));
}

bool MeshProxy::setBrightness(uint16_t dst, uint8_t percent) {
    uint8_t item[6] = {DP_BRIGHTNESS, DP_TYPE_VALUE};
    put32(item + 2, percent);
    return sendTuyaDp(dst, item, sizeof(item));
}
