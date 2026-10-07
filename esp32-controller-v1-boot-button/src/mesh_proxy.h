// Minimal Bluetooth SIG Mesh proxy client for Linklite (Tuya) lights.
//
// Port of the sending side of linklite-mac/mesh.py: connects to any light of the
// network (lights relay for each other), then sends Tuya DP commands encrypted
// with the network/app keys from mesh_config.h. Receiving/decrypting replies is
// not implemented yet (not needed for on/off).
#pragma once

#include <NimBLEDevice.h>

class MeshProxy {
public:
    void begin();                  // init Bluetooth + sequence number storage
    bool ensureConnected();        // scan for a proxy light and connect if needed
    bool connected();

    // Tuya DP commands to one light (address from MESH_LIGHTS).
    bool setPower(uint16_t dst, bool on);
    bool setBrightness(uint16_t dst, uint8_t percent);  // 1-100

private:
    bool sendTuyaDp(uint16_t dst, const uint8_t *item, size_t itemLen);
    bool sendAccess(uint16_t dst, const uint8_t *payload, size_t len);
    bool sendProxyPdu(uint8_t type, const uint8_t *pdu, size_t len);
    uint32_t nextSeq();

    NimBLEClient *client = nullptr;
    NimBLERemoteCharacteristic *dataIn = nullptr;
    uint32_t seq = 0;
    uint32_t seqReserved = 0;
};
