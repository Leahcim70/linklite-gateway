// Resolvable private address check (Bluetooth Core Vol 3 Part H 2.2.2, function ah).
// Phones change their Bluetooth address every few minutes; with the IRK received during
// pairing the address can still be recognized. Both arrays are in NimBLE order (LSB first).
#pragma once

#include <stdint.h>

#include "mesh_crypto.h"

inline bool rpaMatches(const uint8_t irk[16], const uint8_t addr[6]) {
    if ((addr[5] >> 6) != 1) return false;  // not a resolvable private address
    uint8_t key[16], block[16] = {0}, out[16];
    for (int i = 0; i < 16; i++) key[i] = irk[15 - i];  // AES takes the key MSB first
    block[13] = addr[5];                                 // prand, MSB first
    block[14] = addr[4];
    block[15] = addr[3];
    if (!meshcrypto::aesEcb(key, block, out)) return false;
    return out[13] == addr[2] && out[14] == addr[1] && out[15] == addr[0];
}
