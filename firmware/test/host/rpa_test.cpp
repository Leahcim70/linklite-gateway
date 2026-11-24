// macOS: c++ -std=c++17 test/host/rpa_test.cpp -o /tmp/rpa_test && /tmp/rpa_test
// (AES from CommonCrypto here; the firmware uses mbedTLS through mesh_crypto.cpp.)
#include "../../src/rpa.h"
#include <CommonCrypto/CommonCryptor.h>
#include <cassert>
#include <cstdio>

bool meshcrypto::aesEcb(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
    size_t moved = 0;
    return CCCrypt(kCCEncrypt, kCCAlgorithmAES, kCCOptionECBMode, key, 16, nullptr, in, 16, out, 16, &moved) ==
           kCCSuccess;
}

int main() {
    // Core spec Vol 3 Part H D.7: IRK ec0234a357c8ad05341010a60a397d9b, prand 0x708194 -> hash 0x0dfbaa.
    const uint8_t irkMsb[16] = {0xec, 0x02, 0x34, 0xa3, 0x57, 0xc8, 0xad, 0x05,
                                0x34, 0x10, 0x10, 0xa6, 0x0a, 0x39, 0x7d, 0x9b};
    uint8_t irk[16];
    for (int i = 0; i < 16; i++) irk[i] = irkMsb[15 - i];        // NimBLE stores it LSB first
    uint8_t addr[6] = {0xaa, 0xfb, 0x0d, 0x94, 0x81, 0x70};       // 70:81:94:0d:fb:aa, LSB first
    assert(rpaMatches(irk, addr));
    addr[0] ^= 1;
    assert(!rpaMatches(irk, addr));                               // wrong hash
    uint8_t staticAddr[6] = {0xaa, 0xfb, 0x0d, 0x94, 0x81, 0xf0};  // top bits 11: not an RPA
    assert(!rpaMatches(irk, staticAddr));
    puts("PASS: spec RPA vector, wrong hash, non-RPA");
}
