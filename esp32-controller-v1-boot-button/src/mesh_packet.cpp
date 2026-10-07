#include "mesh_packet.h"

#include <mbedtls/aes.h>
#include <mbedtls/ccm.h>
#include <string.h>

namespace {

void put24(uint8_t *p, uint32_t v) { p[0] = v >> 16; p[1] = v >> 8; p[2] = v; }
void put16(uint8_t *p, uint16_t v) { p[0] = v >> 8; p[1] = v; }
void put32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

bool aesEcb(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    bool ok = mbedtls_aes_setkey_enc(&ctx, key, 128) == 0 &&
              mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT, in, out) == 0;
    mbedtls_aes_free(&ctx);
    return ok;
}

// AES-CCM with a 13-byte nonce; writes ciphertext followed by a 4-byte MIC to `out`.
bool aesCcm(const uint8_t key[16], const uint8_t nonce[13], const uint8_t *in, size_t len, uint8_t *out) {
    mbedtls_ccm_context ctx;
    mbedtls_ccm_init(&ctx);
    bool ok = mbedtls_ccm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 128) == 0 &&
              mbedtls_ccm_encrypt_and_tag(&ctx, len, nonce, 13, nullptr, 0, in, out, out + len, 4) == 0;
    mbedtls_ccm_free(&ctx);
    return ok;
}

}  // namespace

size_t meshBuildAccessPdu(const MeshKeys &keys, uint32_t seq, uint16_t src, uint16_t dst, uint8_t ttl,
                          const uint8_t *payload, size_t len, uint8_t *out) {
    if (len > 11) return 0;

    // Upper transport: AES-CCM(app key, application nonce)
    uint8_t appNonce[13] = {0x01, 0x00};
    put24(appNonce + 2, seq);
    put16(appNonce + 5, src);
    put16(appNonce + 7, dst);
    put32(appNonce + 9, keys.ivIndex);

    // Network plaintext: DST | lower transport header (SEG=0, AKF=1, AID) | upper transport PDU
    uint8_t plain[2 + 1 + 11 + 4];
    put16(plain, dst);
    plain[2] = 0x40 | keys.aid;
    if (!aesCcm(keys.appKey, appNonce, payload, len, plain + 3)) return 0;
    size_t plainLen = 3 + len + 4;

    // Network layer: AES-CCM(encryption key, network nonce)
    uint8_t ctlTtl = ttl & 0x7F;  // CTL = 0 (access message)
    uint8_t netNonce[13] = {0x00, ctlTtl};
    put24(netNonce + 2, seq);
    put16(netNonce + 5, src);
    netNonce[7] = netNonce[8] = 0;
    put32(netNonce + 9, keys.ivIndex);
    uint8_t *enc = out + 7;
    if (!aesCcm(keys.encKey, netNonce, plain, plainLen, enc)) return 0;

    // Header obfuscation with PECB = AES(privacy key, 0x0000000000 | IV index | privacy random)
    uint8_t pecbIn[16] = {0};
    put32(pecbIn + 5, keys.ivIndex);
    memcpy(pecbIn + 9, enc, 7);
    uint8_t pecb[16];
    if (!aesEcb(keys.privacyKey, pecbIn, pecb)) return 0;

    uint8_t header[6] = {ctlTtl};
    put24(header + 1, seq);
    put16(header + 4, src);
    out[0] = ((keys.ivIndex & 1) << 7) | keys.nid;
    for (int i = 0; i < 6; i++) out[1 + i] = header[i] ^ pecb[i];
    return 7 + plainLen + 4;
}
