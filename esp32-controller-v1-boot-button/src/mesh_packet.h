// Building encrypted SIG Mesh network PDUs. No Arduino/Bluetooth dependencies, so it
// also compiles on a computer (see test/host) to check bytes against linklite-mac/mesh.py.
#pragma once

#include <stddef.h>
#include <stdint.h>

struct MeshKeys {
    uint8_t nid;                 // from k2(net key)
    uint8_t aid;                 // from k4(app key)
    uint32_t ivIndex;
    const uint8_t *encKey;       // 16 bytes, from k2(net key)
    const uint8_t *privacyKey;   // 16 bytes, from k2(net key)
    const uint8_t *appKey;       // 16 bytes
};

// Largest network PDU produced (unsegmented access message with an 11-byte payload).
const size_t MESH_MAX_PDU = 1 + 6 + 2 + 1 + 11 + 4 + 4;

// Network PDU carrying an unsegmented access message (payload up to 11 bytes),
// encrypted with the app key. Returns the PDU length, or 0 on error.
size_t meshBuildAccessPdu(const MeshKeys &keys, uint32_t seq, uint16_t src, uint16_t dst, uint8_t ttl,
                          const uint8_t *payload, size_t len, uint8_t *out);
