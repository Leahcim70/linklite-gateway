// Bluetooth Mesh cryptographic primitives (Mesh Profile spec 3.8.2) on mbedTLS.
// No Arduino/Bluetooth dependencies: also builds on a computer for tests (test/host).
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace meshcrypto {

bool aesEcb(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);
// AES-CCM with a 13-byte nonce. Encrypt writes ciphertext followed by the MIC
// (len + micLen bytes); decrypt takes ciphertext + MIC and checks it.
bool ccmEncrypt(const uint8_t key[16], const uint8_t nonce[13], const uint8_t *in, size_t len, uint8_t *out,
                size_t micLen);
bool ccmDecrypt(const uint8_t key[16], const uint8_t nonce[13], const uint8_t *in, size_t lenWithMic,
                uint8_t *out, size_t micLen);
bool cmac(const uint8_t key[16], const uint8_t *msg, size_t len, uint8_t out[16]);

void s1(const uint8_t *m, size_t len, uint8_t out[16]);
void k1(const uint8_t *n, size_t nLen, const uint8_t salt[16], const uint8_t *p, size_t pLen, uint8_t out[16]);
void k2(const uint8_t netKey[16], uint8_t *nid, uint8_t encKey[16], uint8_t privacyKey[16]);
void k3(const uint8_t netKey[16], uint8_t networkId[8]);
uint8_t k4(const uint8_t appKey[16]);

}  // namespace meshcrypto
