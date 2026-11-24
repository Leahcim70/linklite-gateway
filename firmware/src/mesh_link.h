// Bluetooth side of the mesh: scanning, connecting, and exchanging proxy PDUs
// (with SAR segmentation) over the mesh GATT characteristics.
#pragma once

#include <NimBLEDevice.h>

#include <vector>

#include "mesh_core.h"

struct FoundDevice {
    NimBLEAddress address;
    int rssi = 0;
    FoundDevice() = default;
    FoundDevice(const NimBLEAddress &a, int r) : address(a), rssi(r) {}
};

// Proxy PDU types
const uint8_t PDU_NETWORK = 0x00;
const uint8_t PDU_PROXY_CONFIG = 0x02;
const uint8_t PDU_PROVISIONING = 0x03;

class MeshLink {
public:
    void begin();

    // Lights in pairing mode (advertising Mesh Provisioning), strongest first.
    std::vector<FoundDevice> scanUnprovisioned(uint32_t ms);
    // Strongest proxy advertising our Network ID or a saved node's authenticated Node Identity.
    bool findProxy(const MeshCore &network, const std::vector<uint16_t> &nodes, uint32_t ms, FoundDevice &out);

    // Connect for provisioning (Mesh Provisioning characteristics) or as a proxy client.
    bool connectProvisioning(const NimBLEAddress &address);
    bool connectProxy(const NimBLEAddress &address, uint32_t timeoutMs = 10000);
    // Fast path: connect and write to the remembered "data in" handle at once (no MTU exchange, no
    // discovery, no subscription): a command can go out right after the link is up. Needs a full
    // connectProxy() to the same light once before (it remembers the handle). Replies need completeSetup().
    bool hasFastPath(const NimBLEAddress &address);
    bool connectProxyFast(const NimBLEAddress &address, uint32_t timeoutMs);
    bool completeSetup();                 // discover + subscribe after a fast connect (needed for replies)
    bool subscribed() const { return in_ != nullptr; }
    // After provisioning: keep the same connection and switch to the proxy characteristics.
    bool switchToProxy();

    bool connected();
    void disconnect();

    bool send(uint8_t type, const uint8_t *pdu, size_t len);
    bool send(uint8_t type, const Bytes &pdu) { return send(type, pdu.data(), pdu.size()); }
    // Next complete proxy PDU, or false after timeoutMs.
    bool recv(uint8_t &type, Bytes &pdu, uint32_t timeoutMs);

private:
    bool connect(const NimBLEAddress &address, uint32_t timeoutMs = 10000, bool exchangeMTU = true);
    NimBLERemoteCharacteristic *findCharacteristic(uint16_t uuid);
    bool useCharacteristics(uint16_t inUuid, uint16_t outUuid);

    bool writeIn(const uint8_t *data, size_t len);  // to the data-in characteristic (object or raw handle)
    void loadCache();
    void saveCache();
    uint16_t inHandle_ = 0;      // raw handle in use after a fast connect
    uint16_t cachedIn_ = 0;      // remembered data-in handle ...
    std::string cachedAddr_;     // ... of this light
    NimBLEClient *client_ = nullptr;
    NimBLERemoteCharacteristic *in_ = nullptr;
    Bytes sar_;
};
