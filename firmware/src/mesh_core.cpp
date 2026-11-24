#include "mesh_core.h"

#include <string.h>

#include "mesh_crypto.h"

using namespace meshcrypto;

namespace {

void put24(uint8_t *p, uint32_t v) { p[0] = v >> 16; p[1] = v >> 8; p[2] = v; }
void put16(uint8_t *p, uint16_t v) { p[0] = v >> 8; p[1] = v; }
void put32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
uint32_t get24(const uint8_t *p) { return (uint32_t)p[0] << 16 | p[1] << 8 | p[2]; }
uint16_t get16(const uint8_t *p) { return p[0] << 8 | p[1]; }

}  // namespace

void MeshCore::setKeys(const uint8_t netKey[16], const uint8_t appKey[16], uint32_t ivIndex) {
    memcpy(appKey_, appKey, 16);
    iv_ = ivIndex;
    k2(netKey, &nid_, encKey_, privacyKey_);
    k3(netKey, networkId_);
    uint8_t salt[16];
    s1(reinterpret_cast<const uint8_t *>("nkik"), 4, salt);
    k1(netKey, 16, salt, reinterpret_cast<const uint8_t *>("id128\x01"), 6, identityKey_);
    aid_ = k4(appKey);
    partial_.clear();
}

bool MeshCore::matchesProxyAdvertisement(const uint8_t *data, size_t len, const std::vector<uint16_t> &nodes) const {
    if (len == 9 && data[0] == 0) return memcmp(data + 1, networkId_, 8) == 0;
    if (len != 17 || data[0] != 1) return false;
    // Node Identity: hash = last 8 bytes of AES(IdentityKey, padding || random || primary address).
    uint8_t input[16] = {0}, hash[16];
    memcpy(input + 6, data + 9, 8);
    for (uint16_t node : nodes) {
        put16(input + 14, node);
        if (aesEcb(identityKey_, input, hash) && memcmp(hash + 8, data + 1, 8) == 0) return true;
    }
    return false;
}

void MeshCore::appNonce(bool dev, uint32_t seq, uint16_t src, uint16_t dst, uint8_t out[13]) const {
    out[0] = dev ? 0x02 : 0x01;  // device nonce / application nonce
    out[1] = 0x00;                // ASZMIC = 0
    put24(out + 2, seq);
    put16(out + 5, src);
    put16(out + 7, dst);
    put32(out + 9, iv_);
}

Bytes MeshCore::netPdu(uint8_t ctl, uint8_t ttl, uint32_t seq, uint16_t src, uint16_t dst, const uint8_t *transport,
                       size_t tlen, bool proxyNonce) {
    uint8_t ctlTtl = (ctl << 7) | (ttl & 0x7F);
    uint8_t nonce[13];
    nonce[0] = proxyNonce ? 0x03 : 0x00;
    nonce[1] = proxyNonce ? 0x00 : ctlTtl;
    put24(nonce + 2, seq);
    put16(nonce + 5, src);
    nonce[7] = nonce[8] = 0;
    put32(nonce + 9, iv_);

    size_t micLen = ctl ? 8 : 4;
    Bytes plain(2 + tlen);
    put16(plain.data(), dst);
    memcpy(plain.data() + 2, transport, tlen);

    Bytes pdu(7 + plain.size() + micLen);
    if (!ccmEncrypt(encKey_, nonce, plain.data(), plain.size(), pdu.data() + 7, micLen)) return {};

    // Obfuscate CTL/TTL, SEQ, SRC with PECB = AES(privacy key, 0^5 | IV index | privacy random)
    uint8_t pecbIn[16] = {0}, pecb[16];
    put32(pecbIn + 5, iv_);
    memcpy(pecbIn + 9, pdu.data() + 7, 7);
    aesEcb(privacyKey_, pecbIn, pecb);
    uint8_t header[6] = {ctlTtl};
    put24(header + 1, seq);
    put16(header + 4, src);
    pdu[0] = ((iv_ & 1) << 7) | nid_;
    for (int i = 0; i < 6; i++) pdu[1 + i] = header[i] ^ pecb[i];
    return pdu;
}

std::vector<Bytes> MeshCore::buildAccess(uint16_t src, uint16_t dst, const uint8_t *devKey, const uint8_t *payload,
                                         size_t len, uint8_t ttl, const std::function<uint32_t()> &nextSeq) {
    std::vector<Bytes> out;
    uint32_t seq = nextSeq();
    uint8_t nonce[13];
    appNonce(devKey != nullptr, seq, src, dst, nonce);
    Bytes upper(len + 4);
    if (!ccmEncrypt(devKey ? devKey : appKey_, nonce, payload, len, upper.data(), 4)) return out;
    uint8_t akfAid = devKey ? 0x00 : (0x40 | aid_);

    if (upper.size() <= 15) {  // unsegmented access message
        Bytes t(1 + upper.size());
        t[0] = akfAid;
        memcpy(t.data() + 1, upper.data(), upper.size());
        out.push_back(netPdu(0, ttl, seq, src, dst, t.data(), t.size(), false));
        return out;
    }
    // Segmented: 12-byte segments; SeqZero = low 13 bits of the message's sequence number
    size_t segCount = (upper.size() + 11) / 12;
    uint8_t segN = segCount - 1;
    for (size_t i = 0; i < segCount; i++) {
        size_t off = i * 12, n = upper.size() - off < 12 ? upper.size() - off : 12;
        uint32_t hdr = ((seq & 0x1FFF) << 10) | (i << 5) | segN;  // SZMIC = 0
        Bytes t(4 + n);
        t[0] = 0x80 | akfAid;
        put24(t.data() + 1, hdr);
        memcpy(t.data() + 4, upper.data() + off, n);
        out.push_back(netPdu(0, ttl, i == 0 ? seq : nextSeq(), src, dst, t.data(), t.size(), false));
    }
    return out;
}

Bytes MeshCore::buildProxyFilterAllowlist(uint16_t src, uint32_t seq) {
    const uint8_t setFilterType[2] = {0x00, 0x00};  // Set Filter Type: accept list
    return netPdu(1, 0, seq, src, 0x0000, setFilterType, 2, true);
}

Bytes MeshCore::buildProxyFilterAddresses(uint16_t src, uint32_t seq) {
    const uint8_t addresses[] = {0x01, uint8_t(src >> 8), uint8_t(src), 0xFF, 0xFF, 0xD0, 0x00, 0xC0, 0x01};
    return netPdu(1, 0, seq, src, 0x0000, addresses, sizeof(addresses), true);
}

bool MeshCore::decodeNet(const uint8_t *pdu, size_t len, uint8_t &ctl, uint32_t &seq, uint16_t &src, uint16_t &dst,
                         Bytes &transport) {
    if (len < 14 || (pdu[0] & 0x7F) != nid_) return false;
    uint8_t pecbIn[16] = {0}, pecb[16];
    put32(pecbIn + 5, iv_);
    memcpy(pecbIn + 9, pdu + 7, 7);
    aesEcb(privacyKey_, pecbIn, pecb);
    uint8_t hdr[6];
    for (int i = 0; i < 6; i++) hdr[i] = pdu[1 + i] ^ pecb[i];
    ctl = hdr[0] >> 7;
    seq = get24(hdr + 1);
    src = get16(hdr + 4);

    uint8_t nonce[13] = {0x00};
    memcpy(nonce + 1, hdr, 6);
    nonce[7] = nonce[8] = 0;
    put32(nonce + 9, iv_);
    size_t micLen = ctl ? 8 : 4;
    if (len < 7 + 2 + micLen) return false;
    Bytes plain(len - 7 - micLen);
    if (!ccmDecrypt(encKey_, nonce, pdu + 7, len - 7, plain.data(), micLen)) return false;
    dst = get16(plain.data());
    transport.assign(plain.begin() + 2, plain.end());
    return true;
}

bool MeshCore::receive(const uint8_t *pdu, size_t len, const std::function<const uint8_t *(uint16_t)> &devKeyFor,
                       AccessMessage &out) {
    uint8_t ctl;
    uint32_t seq;
    uint16_t src, dst;
    Bytes transport;
    if (!decodeNet(pdu, len, ctl, seq, src, dst, transport) || ctl || transport.empty()) return false;

    uint8_t hdr = transport[0];
    bool akf = hdr & 0x40;
    Bytes upper;
    uint32_t seqAuth = seq;
    if (hdr & 0x80) {  // segmented
        if (transport.size() < 5) return false;
        uint32_t h = get24(transport.data() + 1);
        uint16_t seqZero = (h >> 10) & 0x1FFF;
        uint8_t segO = (h >> 5) & 0x1F, segN = h & 0x1F;
        if (segO > segN) return false;
        uint32_t key = (uint32_t)src << 16 | seqZero;
        Partial &p = partial_[key];
        if (p.segs.size() != (size_t)segN + 1) {  // new message (or inconsistent): restart
            p = Partial();
            p.segN = segN;
            p.segs.resize(segN + 1);
        }
        p.segs[segO].assign(transport.begin() + 4, transport.end());
        p.received |= 1u << segO;
        if (p.received != (segN == 31 ? 0xFFFFFFFFu : (1u << (segN + 1)) - 1)) return false;
        for (auto &s : p.segs) upper.insert(upper.end(), s.begin(), s.end());
        partial_.erase(key);
        seqAuth = seq - ((seq - seqZero) & 0x1FFF);
    } else {
        upper.assign(transport.begin() + 1, transport.end());
    }
    if (upper.size() < 5) return false;

    const uint8_t *key = akf ? appKey_ : devKeyFor(src);
    if (key == nullptr) return false;
    uint8_t nonce[13];
    appNonce(!akf, seqAuth, src, dst, nonce);
    Bytes access(upper.size() - 4);
    if (!ccmDecrypt(key, nonce, upper.data(), upper.size(), access.data(), 4)) return false;

    out.src = src;
    out.dst = dst;
    out.opcode = meshOpcodeSplit(access, out.params);
    return true;
}

uint32_t meshOpcodeSplit(const Bytes &access, Bytes &params) {
    if (access.empty()) return 0;
    size_t n = access[0] < 0x80 ? 1 : access[0] < 0xC0 ? 2 : 3;
    if (access.size() < n) return 0;
    uint32_t op = 0;
    for (size_t i = 0; i < n; i++) op = op << 8 | access[i];
    params.assign(access.begin() + n, access.end());
    return op;
}
