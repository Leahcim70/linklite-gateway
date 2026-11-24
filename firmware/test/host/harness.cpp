// Host test harness for the firmware's mesh code (mesh_crypto, mesh_core, mesh_prov).
// Reads one command per line on stdin, prints one result line (hex), driven by run_test.py.
//
//   keys NETKEY APPKEY IV                  -> NID AID ENCKEY PRIVACYKEY NETWORKID
//   build SRC DST DEVKEY|- TTL SEQ PAYLOAD -> PDU [PDU...]   (seq increments per PDU)
//   filter SRC SEQ                         -> PDU (empty allowlist)
//   filteradd SRC SEQ                      -> PDU (controller, broadcast, groups)
//   advert DATA [NODE...]                 -> 1 if a proxy advertisement belongs to this network
//   recv PDU DEVKEY|-                      -> SRC DST OPCODE PARAMS | none | pending
//   rand HEX                               -> ok   (bytes returned by the next meshRandom calls)
//   prov SECRET INPUTS RANDD CONFD NETKEY IV ADDR -> RANDP CONFP CHECK DATA DEVKEY
//   ecdh DEVICEPUB                         -> OURPUB SECRET   (fresh key pair each time)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <deque>
#include <iostream>
#include <sstream>
#include <string>

#include "../../src/mesh_core.h"
#include "../../src/mesh_crypto.h"
#include "../../src/mesh_prov.h"

static std::deque<uint8_t> randQueue;

void meshRandom(uint8_t *buf, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (!randQueue.empty()) {
            buf[i] = randQueue.front();
            randQueue.pop_front();
        } else {
            buf[i] = (uint8_t)arc4random();
        }
    }
}

static Bytes unhex(const std::string &s) {
    Bytes out;
    if (s == "-") return out;
    for (size_t i = 0; i + 1 < s.size(); i += 2) out.push_back((uint8_t)strtoul(s.substr(i, 2).c_str(), 0, 16));
    return out;
}

static std::string hex(const uint8_t *p, size_t n) {
    static const char *d = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; i++) {
        s += d[p[i] >> 4];
        s += d[p[i] & 15];
    }
    return s;
}
static std::string hex(const Bytes &b) { return hex(b.data(), b.size()); }

int main() {
    MeshCore core;
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream in(line);
        std::string cmd;
        in >> cmd;
        if (cmd == "keys") {
            std::string nk, ak, iv;
            in >> nk >> ak >> iv;
            Bytes n = unhex(nk), a = unhex(ak);
            core.setKeys(n.data(), a.data(), strtoul(iv.c_str(), 0, 16));
            uint8_t nid, enc[16], priv[16], netId[8];
            meshcrypto::k2(n.data(), &nid, enc, priv);
            meshcrypto::k3(n.data(), netId);
            printf("%02x %02x %s %s %s\n", nid, meshcrypto::k4(a.data()), hex(enc, 16).c_str(), hex(priv, 16).c_str(),
                   hex(netId, 8).c_str());
        } else if (cmd == "build") {
            std::string src, dst, dk, ttl, seq, payload;
            in >> src >> dst >> dk >> ttl >> seq >> payload;
            Bytes devKey = unhex(dk), p = unhex(payload);
            uint32_t s = strtoul(seq.c_str(), 0, 16);
            auto pdus = core.buildAccess(strtoul(src.c_str(), 0, 16), strtoul(dst.c_str(), 0, 16),
                                         devKey.empty() ? nullptr : devKey.data(), p.data(), p.size(),
                                         strtoul(ttl.c_str(), 0, 16), [&] { return s++; });
            std::string outLine;
            for (auto &pdu : pdus) outLine += (outLine.empty() ? "" : " ") + hex(pdu);
            printf("%s\n", outLine.c_str());
        } else if (cmd == "filter") {
            std::string src, seq;
            in >> src >> seq;
            printf("%s\n", hex(core.buildProxyFilterAllowlist(strtoul(src.c_str(), 0, 16),
                                                              strtoul(seq.c_str(), 0, 16))).c_str());
        } else if (cmd == "advert") {
            std::string data, node;
            in >> data;
            Bytes bytes = unhex(data);
            std::vector<uint16_t> nodes;
            while (in >> node) nodes.push_back(strtoul(node.c_str(), 0, 16));
            printf("%d\n", core.matchesProxyAdvertisement(bytes.data(), bytes.size(), nodes));
        } else if (cmd == "filteradd") {
            std::string src, seq;
            in >> src >> seq;
            printf("%s\n", hex(core.buildProxyFilterAddresses(strtoul(src.c_str(), 0, 16),
                                                              strtoul(seq.c_str(), 0, 16))).c_str());
        } else if (cmd == "recv") {
            std::string pdu, dk;
            in >> pdu >> dk;
            Bytes p = unhex(pdu), devKey = unhex(dk);
            AccessMessage msg;
            bool ok = core.receive(p.data(), p.size(),
                                   [&](uint16_t) { return devKey.empty() ? (const uint8_t *)nullptr : devKey.data(); },
                                   msg);
            if (ok)
                printf("%04x %04x %x %s\n", msg.src, msg.dst, msg.opcode, hex(msg.params).c_str());
            else
                printf("none\n");
        } else if (cmd == "rand") {
            std::string h;
            in >> h;
            for (uint8_t b : unhex(h)) randQueue.push_back(b);
            printf("ok\n");
        } else if (cmd == "prov") {
            std::string secret, inputs, randD, confD, netKey, iv, addr;
            in >> secret >> inputs >> randD >> confD >> netKey >> iv >> addr;
            ProvisioningCrypto pc;
            Bytes sec = unhex(secret), inp = unhex(inputs), rd = unhex(randD), cd = unhex(confD), nk = unhex(netKey);
            pc.setSecret(sec.data());
            pc.setConfirmationInputs(inp.data(), inp.size());
            uint8_t randP[16], confP[16], data[33];
            pc.provisionerConfirmation(randP, confP);
            bool check = pc.checkDeviceConfirmation(rd.data(), cd.data());
            pc.provisioningData(nk.data(), 0, 0, strtoul(iv.c_str(), 0, 16), strtoul(addr.c_str(), 0, 16), data);
            printf("%s %s %d %s %s\n", hex(randP, 16).c_str(), hex(confP, 16).c_str(), check ? 1 : 0,
                   hex(data, 33).c_str(), hex(pc.deviceKey(), 16).c_str());
        } else if (cmd == "ecdh") {
            std::string pub;
            in >> pub;
            ProvisioningCrypto pc;
            uint8_t ours[64];
            Bytes dev = unhex(pub);
            bool ok = pc.generateKeyPair(ours) && pc.setDevicePublicKey(dev.data());
            printf("%s %s\n", ok ? hex(ours, 64).c_str() : "fail", ok ? hex(pc.secret(), 32).c_str() : "fail");
        } else {
            printf("error unknown command\n");
        }
        fflush(stdout);
    }
    return 0;
}
