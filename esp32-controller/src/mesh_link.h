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
    // Strongest light of our network (Mesh Proxy advertisement with our Network ID).
    bool findProxy(const uint8_t networkId[8], uint32_t ms, FoundDevice &out);

    // Connect for provisioning (Mesh Provisioning characteristics) or as a proxy client.
    bool connectProvisioning(const NimBLEAddress &address);
    bool connectProxy(const NimBLEAddress &address, uint32_t timeoutMs = 10000);
    // After provisioning: keep the same connection and switch to the proxy characteristics.
    bool switchToProxy();

    bool connected();
    void disconnect();

    // Broadcast a network PDU as a mesh advertisement (AD type 0x2A, "Mesh Message") for `ms`:
    // no connection needed, any node in range that scans may act on it.
    bool advertise(const uint8_t *networkPdu, size_t len, uint32_t ms, uint8_t adType = 0x2A);

    bool send(uint8_t type, const uint8_t *pdu, size_t len);
    bool send(uint8_t type, const Bytes &pdu) { return send(type, pdu.data(), pdu.size()); }
    // Next complete proxy PDU, or false after timeoutMs.
    bool recv(uint8_t &type, Bytes &pdu, uint32_t timeoutMs);

private:
    bool connect(const NimBLEAddress &address, uint32_t timeoutMs = 10000);
    NimBLERemoteCharacteristic *findCharacteristic(uint16_t uuid);
    bool useCharacteristics(uint16_t inUuid, uint16_t outUuid);

    NimBLEClient *client_ = nullptr;
    NimBLERemoteCharacteristic *in_ = nullptr;
    Bytes sar_;
};
