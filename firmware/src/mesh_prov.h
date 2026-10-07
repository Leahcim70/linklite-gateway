// Bluetooth Mesh provisioning cryptography (Mesh Profile spec 5.4.2), provisioner side:
// P-256 ECDH, confirmation values, session key/nonce and device key. No Bluetooth code
// (the PDU exchange is in mesh_controller.cpp); also builds on a computer for tests.
#pragma once

#include <stddef.h>
#include <stdint.h>

// Fills `buf` with random bytes; implemented per platform (ESP32: hardware RNG).
void meshRandom(uint8_t *buf, size_t len);

class ProvisioningCrypto {
public:
    ProvisioningCrypto();
    ~ProvisioningCrypto();

    // Our P-256 key pair; public key as X || Y (64 bytes).
    bool generateKeyPair(uint8_t publicKey[64]);
    // Device public key (X || Y) -> ECDH shared secret.
    bool setDevicePublicKey(const uint8_t devicePublicKey[64]);
    // For tests: use this ECDH secret instead of computing one.
    void setSecret(const uint8_t secret[32]);

    // ConfirmationInputs = invite params | capabilities params | start params | our key | device key
    void setConfirmationInputs(const uint8_t *inputs, size_t len);
    // Our random value and confirmation (no-OOB: AuthValue = 0).
    void provisionerConfirmation(uint8_t randomP[16], uint8_t confirmation[16]);
    bool checkDeviceConfirmation(const uint8_t randomD[16], const uint8_t confirmation[16]);
    // Encrypted Provisioning Data PDU params (25 bytes + 8-byte MIC); also derives the device key.
    bool provisioningData(const uint8_t netKey[16], uint16_t keyIndex, uint8_t flags, uint32_t ivIndex,
                          uint16_t address, uint8_t out[33]);
    const uint8_t *deviceKey() const { return deviceKey_; }
    const uint8_t *secret() const { return secret_; }  // for tests

private:
    void *ecp_;  // mbedTLS ECP state, kept opaque here
    uint8_t secret_[32] = {0};
    uint8_t confSalt_[16] = {0}, confKey_[16] = {0};
    uint8_t randomP_[16] = {0}, randomD_[16] = {0};
    uint8_t deviceKey_[16] = {0};
};
