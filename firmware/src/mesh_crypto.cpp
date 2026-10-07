#include "mesh_crypto.h"

#include <mbedtls/aes.h>
#include <mbedtls/ccm.h>
#include <string.h>

namespace meshcrypto {

bool aesEcb(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    bool ok = mbedtls_aes_setkey_enc(&ctx, key, 128) == 0 &&
              mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT, in, out) == 0;
    mbedtls_aes_free(&ctx);
    return ok;
}

bool ccmEncrypt(const uint8_t key[16], const uint8_t nonce[13], const uint8_t *in, size_t len, uint8_t *out,
                size_t micLen) {
    mbedtls_ccm_context ctx;
    mbedtls_ccm_init(&ctx);
    bool ok = mbedtls_ccm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 128) == 0 &&
              mbedtls_ccm_encrypt_and_tag(&ctx, len, nonce, 13, nullptr, 0, in, out, out + len, micLen) == 0;
    mbedtls_ccm_free(&ctx);
    return ok;
}

bool ccmDecrypt(const uint8_t key[16], const uint8_t nonce[13], const uint8_t *in, size_t lenWithMic,
                uint8_t *out, size_t micLen) {
    if (lenWithMic < micLen) return false;
    size_t len = lenWithMic - micLen;
    mbedtls_ccm_context ctx;
    mbedtls_ccm_init(&ctx);
    bool ok = mbedtls_ccm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 128) == 0 &&
              mbedtls_ccm_auth_decrypt(&ctx, len, nonce, 13, nullptr, 0, in, out, in + len, micLen) == 0;
    mbedtls_ccm_free(&ctx);
    return ok;
}

namespace {
// Subkey derivation for AES-CMAC: shift left by one bit, xor 0x87 on carry (RFC 4493 2.3).
void cmacDouble(const uint8_t in[16], uint8_t out[16]) {
    uint8_t carry = in[0] >> 7;
    for (int i = 0; i < 15; i++) out[i] = (in[i] << 1) | (in[i + 1] >> 7);
    out[15] = (in[15] << 1) ^ (carry ? 0x87 : 0x00);
}
}  // namespace

// AES-CMAC (RFC 4493). Implemented here because the ESP32 Arduino mbedTLS build has no CMAC.
bool cmac(const uint8_t key[16], const uint8_t *msg, size_t len, uint8_t out[16]) {
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    if (mbedtls_aes_setkey_enc(&ctx, key, 128) != 0) {
        mbedtls_aes_free(&ctx);
        return false;
    }
    uint8_t l[16] = {0}, k1[16], k2[16];
    mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT, l, l);
    cmacDouble(l, k1);
    cmacDouble(k1, k2);

    size_t blocks = len == 0 ? 1 : (len + 15) / 16;
    bool lastComplete = len != 0 && len % 16 == 0;
    uint8_t x[16] = {0}, block[16];
    for (size_t b = 0; b < blocks; b++) {
        const uint8_t *m = msg + b * 16;
        if (b + 1 < blocks) {
            for (int i = 0; i < 16; i++) block[i] = x[i] ^ m[i];
        } else {
            size_t rem = len - b * 16;
            uint8_t last[16] = {0};
            if (lastComplete) {
                for (int i = 0; i < 16; i++) last[i] = m[i] ^ k1[i];
            } else {
                memcpy(last, m, rem);
                last[rem] = 0x80;  // padding 10...0
                for (int i = 0; i < 16; i++) last[i] ^= k2[i];
            }
            for (int i = 0; i < 16; i++) block[i] = x[i] ^ last[i];
        }
        mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT, block, x);
    }
    memcpy(out, x, 16);
    mbedtls_aes_free(&ctx);
    return true;
}

void s1(const uint8_t *m, size_t len, uint8_t out[16]) {
    const uint8_t zero[16] = {0};
    cmac(zero, m, len, out);
}

void k1(const uint8_t *n, size_t nLen, const uint8_t salt[16], const uint8_t *p, size_t pLen, uint8_t out[16]) {
    uint8_t t[16];
    cmac(salt, n, nLen, t);
    cmac(t, p, pLen, out);
}

void k2(const uint8_t netKey[16], uint8_t *nid, uint8_t encKey[16], uint8_t privacyKey[16]) {
    uint8_t salt[16], t[16], t1[16], buf[18];
    s1((const uint8_t *)"smk2", 4, salt);
    cmac(salt, netKey, 16, t);
    // P = 0x00 (master credentials). T1 = CMAC_T(P || 0x01), Tn = CMAC_T(Tn-1 || P || n)
    buf[0] = 0x00;
    buf[1] = 0x01;
    cmac(t, buf, 2, t1);
    memcpy(buf, t1, 16);
    buf[16] = 0x00;
    buf[17] = 0x02;
    cmac(t, buf, 18, encKey);
    memcpy(buf, encKey, 16);
    buf[17] = 0x03;
    cmac(t, buf, 18, privacyKey);
    *nid = t1[15] & 0x7F;
}

void k3(const uint8_t netKey[16], uint8_t networkId[8]) {
    uint8_t salt[16], t[16], r[16];
    s1((const uint8_t *)"smk3", 4, salt);
    cmac(salt, netKey, 16, t);
    cmac(t, (const uint8_t *)"id64\x01", 5, r);
    memcpy(networkId, r + 8, 8);
}

uint8_t k4(const uint8_t appKey[16]) {
    uint8_t salt[16], t[16], r[16];
    s1((const uint8_t *)"smk4", 4, salt);
    cmac(salt, appKey, 16, t);
    cmac(t, (const uint8_t *)"id6\x01", 4, r);
    return r[15] & 0x3F;
}

}  // namespace meshcrypto
