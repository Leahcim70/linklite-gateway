// Bluetooth Mesh network + transport layers: build encrypted network PDUs for access
// messages and decode received ones (with segment reassembly). Port of linklite-mac/mesh.py.
// No Arduino/Bluetooth dependencies: also builds on a computer for tests (test/host).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <map>
#include <vector>

using Bytes = std::vector<uint8_t>;

struct AccessMessage {
    uint16_t src = 0;
    uint16_t dst = 0;
    uint32_t opcode = 0;
    Bytes params;
};

class MeshCore {
public:
    void setKeys(const uint8_t netKey[16], const uint8_t appKey[16], uint32_t ivIndex);
    const uint8_t *networkId() const { return networkId_; }
    bool matchesProxyAdvertisement(const uint8_t *data, size_t len, const std::vector<uint16_t> &nodes) const;

    // Encrypt an access message from `src` to `dst` with `devKey` (a light's device key)
    // or, when devKey is null, the app key. Returns the network PDUs to send: one if it
    // fits unsegmented, else one per segment. `nextSeq` is called once per PDU.
    std::vector<Bytes> buildAccess(uint16_t src, uint16_t dst, const uint8_t *devKey, const uint8_t *payload,
                                   size_t len, uint8_t ttl, const std::function<uint32_t()> &nextSeq);

    // Reset to an empty allowlist, then add our address, broadcasts and the configured groups.
    // Some Tuya proxies confirm a reject list but silently drop unicast responses.
    Bytes buildProxyFilterAllowlist(uint16_t src, uint32_t seq);
    Bytes buildProxyFilterAddresses(uint16_t src, uint32_t seq);

    // Process a received network PDU. Returns true and fills `out` when it completes an
    // access message we can decrypt (app key, or device key from `devKeyFor(src)`).
    bool receive(const uint8_t *pdu, size_t len, const std::function<const uint8_t *(uint16_t)> &devKeyFor,
                 AccessMessage &out);

private:
    Bytes netPdu(uint8_t ctl, uint8_t ttl, uint32_t seq, uint16_t src, uint16_t dst, const uint8_t *transport,
                 size_t tlen, bool proxyNonce);
    bool decodeNet(const uint8_t *pdu, size_t len, uint8_t &ctl, uint32_t &seq, uint16_t &src, uint16_t &dst,
                   Bytes &transport);
    void appNonce(bool dev, uint32_t seq, uint16_t src, uint16_t dst, uint8_t out[13]) const;

    struct Partial {
        uint8_t segN = 0;
        uint32_t received = 0;  // bitmask of segment offsets
        std::vector<Bytes> segs;
    };
    std::map<uint32_t, Partial> partial_;  // key: src << 16 | seqZero

    uint8_t appKey_[16] = {0}, encKey_[16] = {0}, privacyKey_[16] = {0}, networkId_[8] = {0};
    uint8_t identityKey_[16] = {0};
    uint8_t nid_ = 0, aid_ = 0;
    uint32_t iv_ = 0;
};

// Split an access payload into (opcode, params); opcodes are 1, 2 or 3 bytes.
uint32_t meshOpcodeSplit(const Bytes &access, Bytes &params);
