#include "mesh_prov.h"

#include <mbedtls/ecdh.h>
#include <mbedtls/ecp.h>
#include <string.h>

#include "mesh_crypto.h"

using namespace meshcrypto;

namespace {

struct EcpState {
    mbedtls_ecp_group grp;
    mbedtls_mpi d;        // our private key
    mbedtls_ecp_point q;  // our public key
};

int rng(void *, unsigned char *buf, size_t len) {
    meshRandom(buf, len);
    return 0;
}

const uint8_t ZERO_AUTH[16] = {0};  // No-OOB authentication

}  // namespace

ProvisioningCrypto::ProvisioningCrypto() {
    auto *s = new EcpState;
    mbedtls_ecp_group_init(&s->grp);
    mbedtls_mpi_init(&s->d);
    mbedtls_ecp_point_init(&s->q);
    mbedtls_ecp_group_load(&s->grp, MBEDTLS_ECP_DP_SECP256R1);
    ecp_ = s;
}

ProvisioningCrypto::~ProvisioningCrypto() {
    auto *s = static_cast<EcpState *>(ecp_);
    mbedtls_ecp_point_free(&s->q);
    mbedtls_mpi_free(&s->d);
    mbedtls_ecp_group_free(&s->grp);
    delete s;
}

bool ProvisioningCrypto::generateKeyPair(uint8_t publicKey[64]) {
    auto *s = static_cast<EcpState *>(ecp_);
    if (mbedtls_ecp_gen_keypair(&s->grp, &s->d, &s->q, rng, nullptr) != 0) return false;
    uint8_t buf[65];
    size_t olen = 0;
    if (mbedtls_ecp_point_write_binary(&s->grp, &s->q, MBEDTLS_ECP_PF_UNCOMPRESSED, &olen, buf, sizeof(buf)) != 0 ||
        olen != 65)
        return false;
    memcpy(publicKey, buf + 1, 64);  // drop the 0x04 prefix
    return true;
}

bool ProvisioningCrypto::setDevicePublicKey(const uint8_t devicePublicKey[64]) {
    auto *s = static_cast<EcpState *>(ecp_);
    uint8_t buf[65] = {0x04};
    memcpy(buf + 1, devicePublicKey, 64);
    mbedtls_ecp_point peer;
    mbedtls_mpi z;
    mbedtls_ecp_point_init(&peer);
    mbedtls_mpi_init(&z);
    bool ok = mbedtls_ecp_point_read_binary(&s->grp, &peer, buf, sizeof(buf)) == 0 &&
              mbedtls_ecp_check_pubkey(&s->grp, &peer) == 0 &&
              mbedtls_ecdh_compute_shared(&s->grp, &z, &peer, &s->d, rng, nullptr) == 0 &&
              mbedtls_mpi_write_binary(&z, secret_, 32) == 0;
    mbedtls_mpi_free(&z);
    mbedtls_ecp_point_free(&peer);
    return ok;
}

void ProvisioningCrypto::setSecret(const uint8_t secret[32]) { memcpy(secret_, secret, 32); }

void ProvisioningCrypto::setConfirmationInputs(const uint8_t *inputs, size_t len) {
    s1(inputs, len, confSalt_);
    k1(secret_, 32, confSalt_, (const uint8_t *)"prck", 4, confKey_);
}

void ProvisioningCrypto::provisionerConfirmation(uint8_t randomP[16], uint8_t confirmation[16]) {
    meshRandom(randomP_, 16);
    memcpy(randomP, randomP_, 16);
    uint8_t buf[32];
    memcpy(buf, randomP_, 16);
    memcpy(buf + 16, ZERO_AUTH, 16);
    cmac(confKey_, buf, 32, confirmation);
}

bool ProvisioningCrypto::checkDeviceConfirmation(const uint8_t randomD[16], const uint8_t confirmation[16]) {
    memcpy(randomD_, randomD, 16);
    uint8_t buf[32], expected[16];
    memcpy(buf, randomD, 16);
    memcpy(buf + 16, ZERO_AUTH, 16);
    cmac(confKey_, buf, 32, expected);
    return memcmp(expected, confirmation, 16) == 0;
}

bool ProvisioningCrypto::provisioningData(const uint8_t netKey[16], uint16_t keyIndex, uint8_t flags,
                                          uint32_t ivIndex, uint16_t address, uint8_t out[33]) {
    uint8_t saltIn[48], provSalt[16], sessionKey[16], nonceFull[16];
    memcpy(saltIn, confSalt_, 16);
    memcpy(saltIn + 16, randomP_, 16);
    memcpy(saltIn + 32, randomD_, 16);
    s1(saltIn, 48, provSalt);
    k1(secret_, 32, provSalt, (const uint8_t *)"prsk", 4, sessionKey);
    k1(secret_, 32, provSalt, (const uint8_t *)"prsn", 4, nonceFull);
    k1(secret_, 32, provSalt, (const uint8_t *)"prdk", 4, deviceKey_);

    // NetKey | KeyIndex | Flags | IV Index | Unicast Address (big-endian)
    uint8_t data[25];
    memcpy(data, netKey, 16);
    data[16] = keyIndex >> 8;
    data[17] = keyIndex;
    data[18] = flags;
    data[19] = ivIndex >> 24;
    data[20] = ivIndex >> 16;
    data[21] = ivIndex >> 8;
    data[22] = ivIndex;
    data[23] = address >> 8;
    data[24] = address;
    return ccmEncrypt(sessionKey, nonceFull + 3, data, 25, out, 8);  // nonce = last 13 bytes
}
