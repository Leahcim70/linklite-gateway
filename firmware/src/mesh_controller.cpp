#include "mesh_controller.h"

#include <Preferences.h>

#include <esp_random.h>

#include <map>

#include "mesh_prov.h"

void meshRandom(uint8_t *buf, size_t len) { esp_fill_random(buf, len); }

namespace {

const uint8_t TTL = 7;

// Tuya vendor model opcodes (company 0x07D0) and DPs, as the Linklite app uses them.
const uint8_t TUYA_DP_SET[3] = {0xC9, 0xD0, 0x07};
const uint8_t TUYA_DP_GET[3] = {0xCC, 0xD0, 0x07};
const uint8_t TUYA_WRITE[3] = {0xCA, 0xD0, 0x07};
const uint32_t OP_TUYA_STATUS = 0xCDD007;
const uint8_t DP_POWER = 1, DP_BRIGHTNESS = 3, DP_TEMPERATURE = 4, DP_TEMP_COMMIT = 101;
const uint8_t DP_BOOL = 1, DP_VALUE = 2, DP_ENUM = 4;

// Config model opcodes / status opcodes
const uint32_t OP_APPKEY_STATUS = 0x8003, OP_COMPOSITION_STATUS = 0x02, OP_MODEL_APP_STATUS = 0x803E,
               OP_PUBLICATION_STATUS = 0x8019, OP_NET_TRANSMIT_STATUS = 0x8025, OP_SUBSCRIPTION_STATUS = 0x801F,
               OP_NODE_RESET_STATUS = 0x804A;

uint32_t remaining(uint32_t start, uint32_t timeoutMs) {
    uint32_t elapsed = millis() - start;
    return elapsed >= timeoutMs ? 0 : timeoutMs - elapsed;
}

void put32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
void putLE16(uint8_t *p, uint16_t v) { p[0] = v; p[1] = v >> 8; }

// Tuya DP report body: repeated [dp id, type, value] (bool/enum 1 byte, value 4 bytes,
// others length-prefixed). Values are returned as integers.
void parseDps(const Bytes &p, size_t start, std::map<int, uint32_t> &out) {
    size_t i = start;
    while (i + 1 < p.size()) {
        uint8_t dp = p[i], type = p[i + 1];
        size_t size = type == DP_BOOL || type == DP_ENUM ? 1 : type == DP_VALUE ? 4 : 0;
        size_t valueAt = i + 2;
        if (size == 0) {
            if (i + 2 >= p.size()) return;
            size = p[i + 2];
            valueAt = i + 3;
        }
        if (valueAt + size > p.size()) return;
        uint32_t v = 0;
        for (size_t k = 0; k < size && k < 4; k++) v = v << 8 | p[valueAt + k];
        out[dp] = v;
        i = valueAt + size;
    }
}

}  // namespace

// Address of the light we last connected through; survives deep sleep so a wake-up can
// connect directly instead of scanning first.
RTC_DATA_ATTR static struct {
    bool valid;
    uint8_t type;
    char text[18];  // "aa:bb:cc:dd:ee:ff": text avoids any byte-order mix-up
} lastProxy;

bool MeshController::begin() {
    powerTid_ = esp_random();  // avoid restarting every boot with the same transaction ID
    mutex_ = xSemaphoreCreateMutex();
    Serial.println("[boot] storage...");
    if (!store_.begin()) return false;
    Serial.println("[boot] keys...");
    core_.setKeys(store_.netKey, store_.appKey, store_.ivIndex);
    Serial.println("[boot] bluetooth...");
    link_.begin();
    if (!lastProxy.valid) loadProxy();
    Serial.println("[boot] ready");
    return true;
}

const uint8_t *MeshController::devKeyFor(uint16_t src) {
    const Light *l = store_.lightByAddress(src);
    return l ? l->devKey : nullptr;
}

// ---------------------------------------------------------------- messaging --

bool MeshController::sendAccess(uint16_t dst, const uint8_t *payload, size_t len, const uint8_t *devKey) {
    auto pdus = core_.buildAccess(store_.src, dst, devKey, payload, len, TTL, [this] { return store_.nextSeq(); });
    if (pdus.empty()) return false;
    for (size_t i = 0; i < pdus.size(); i++) {
        if (i > 0) delay(40);  // pace the segments of a long message; a single PDU goes out at once
        if (!link_.send(PDU_NETWORK, pdus[i])) return false;
    }
    return true;
}

bool MeshController::nextMessage(AccessMessage &msg, uint32_t timeoutMs) {
    uint32_t start = millis();
    uint8_t type;
    Bytes pdu;
    while (uint32_t left = remaining(start, timeoutMs)) {
        if (!link_.recv(type, pdu, left)) return false;
        rxPdus++;
        if (type != PDU_NETWORK) {
            rxOther++;
            continue;
        }
        if (!core_.receive(pdu.data(), pdu.size(), [this](uint16_t s) { return devKeyFor(s); }, msg)) continue;
        rxAccepted++;
        handleUnsolicited(msg);
        return true;
    }
    return false;
}

bool MeshController::request(uint16_t dst, const uint8_t *payload, size_t len, const uint8_t *devKey,
                             uint32_t statusOpcode, Bytes &params, uint32_t timeoutMs, int retries) {
    for (int attempt = 1; attempt <= retries; attempt++) {
        if (!sendAccess(dst, payload, len, devKey)) return false;
        uint32_t start = millis();
        AccessMessage msg;
        while (uint32_t left = remaining(start, timeoutMs)) {
            if (!nextMessage(msg, left)) break;
            if (msg.src == dst && msg.opcode == statusOpcode) {
                params = msg.params;
                return true;
            }
        }
        Serial.printf("  no response from 0x%04x (attempt %d/%d)\n", dst, attempt, retries);
    }
    return false;
}

void MeshController::handleUnsolicited(const AccessMessage &msg) {
    // Tuya firmware asks for the time (DP report command 0x02); the Linklite app answers.
    if (msg.opcode == OP_TUYA_STATUS && !msg.params.empty() && msg.params[0] == 0x02)
        sendTime(msg.src, msg.params.size() > 2 ? msg.params[2] : 0x07);
    if (onStatus && msg.opcode == OP_TUYA_STATUS && !msg.params.empty() && msg.params[0] == 0x01) {
        std::map<int, uint32_t> dps;
        parseDps(msg.params, 1, dps);
        if (!dps.empty()) onStatus(msg.src, dps);
    }
}

void MeshController::sendTime(uint16_t dst, uint8_t flags) {
    // No clock on this controller: answer with time/time zone/location 0, which the
    // lights accept (they only need the time for schedules, which we don't use).
    uint8_t p[3 + 3 + 4 + 2 + 4] = {0};
    memcpy(p, TUYA_WRITE, 3);
    p[3] = 0x02;
    p[4] = 0x0B;
    p[5] = flags;
    sendAccess(dst, p, sizeof(p));
}

void MeshController::poll() {
    if (!link_.connected()) return;
    AccessMessage msg;
    while (nextMessage(msg, 1)) {
    }
}

bool MeshController::sendProxyFilter() {
    return link_.send(PDU_PROXY_CONFIG, core_.buildProxyFilterAllowlist(store_.src, store_.nextSeq())) &&
           link_.send(PDU_PROXY_CONFIG, core_.buildProxyFilterAddresses(store_.src, store_.nextSeq()));
}


// The last light's address is also kept in flash, so a power-up (not just a deep-sleep wake) can connect directly.
void MeshController::loadProxy() {
    Preferences p;
    if (!p.begin("link", true)) return;
    uint8_t buf[19];
    if (p.getBytesLength("proxy2") == sizeof(buf) && p.getBytes("proxy2", buf, sizeof(buf)) == sizeof(buf)) {
        lastProxy.type = buf[0];
        memcpy(lastProxy.text, buf + 1, 18);
        lastProxy.text[17] = 0;
        lastProxy.valid = true;
    }
    p.end();
}

void MeshController::saveProxy() {
    Preferences p;
    if (!p.begin("link", false)) return;
    uint8_t buf[19] = {lastProxy.type};
    memcpy(buf + 1, lastProxy.text, 18);
    uint8_t old[19];
    if (p.getBytes("proxy2", old, sizeof(old)) != sizeof(old) || memcmp(old, buf, sizeof(buf)) != 0) p.putBytes("proxy2", buf, sizeof(buf));
    p.end();
}

void MeshController::forgetProxy() { lastProxy.valid = false; }

bool MeshController::reconnectTimed() {
    link_.disconnect();
    delay(2000);  // like a sleep: the light starts advertising again
    uint32_t t = millis();
    bool ok = ensureConnected();
    Serial.printf("[conn] total %lu ms, %s\n", (unsigned long)(millis() - t), ok ? "connected" : "FAILED");
    return ok;
}

bool MeshController::ensureReady() {
    if (!ensureConnected()) return false;
    if (link_.subscribed()) return true;
    uint32_t t = millis();
    if (!link_.completeSetup()) {
        link_.disconnect();
        return false;
    }
    sendProxyFilter();
    Serial.printf("[conn] setup completed in background (%lu ms)\n", (unsigned long)(millis() - t));
    return true;
}

bool MeshController::ensureConnected() {
    if (link_.connected()) return true;
    if (store_.lights.empty()) return false;
    if (lastProxy.valid) {
        uint32_t t = millis();
        NimBLEAddress known(std::string(lastProxy.text), lastProxy.type);
        if (link_.hasFastPath(known)) {  // connect only: the first command can go out at once; replies are set up later
            if (link_.connectProxyFast(known, 3000)) {
                Serial.printf("[conn] fast connect (%lu ms; %lu ms since boot)\n", (unsigned long)(millis() - t), (unsigned long)millis());
                return true;
            }
        } else if (link_.connectProxy(known, 3000)) {
            sendProxyFilter();
            Serial.printf("Connected directly (%lu ms; %lu ms since boot)\n", (unsigned long)(millis() - t), (unsigned long)millis());
            return true;
        }
        Serial.printf("[conn] direct connect failed after %lu ms: scanning\n", (unsigned long)(millis() - t));
        lastProxy.valid = false;  // moved, off, or busy: scan instead
    }
    FoundDevice proxy;
    uint32_t tScan = millis();
    std::vector<uint16_t> nodes;
    for (const Light &light : store_.lights) nodes.push_back(light.address);
    bool seen = link_.findProxy(core_, nodes, 5000, proxy);
    Serial.printf("[conn] scan %lu ms\n", (unsigned long)(millis() - tScan));
    if (!seen) {
        Serial.println("No light of the network found (powered? another controller connected?)");
        return false;
    }
    if (!link_.connectProxy(proxy.address)) {
        Serial.println("Connect failed");
        return false;
    }
    lastProxy.valid = true;
    lastProxy.type = proxy.address.getType();
    strncpy(lastProxy.text, proxy.address.toString().c_str(), sizeof(lastProxy.text) - 1);
    lastProxy.text[sizeof(lastProxy.text) - 1] = 0;
    saveProxy();
    sendProxyFilter();
    Serial.printf("Connected via %s\n", proxy.address.toString().c_str());
    return true;
}

// ------------------------------------------------------------------ control --

bool MeshController::setDp(const Light &light, const uint8_t *item, size_t itemLen, uint8_t dp, uint32_t value, bool confirm) {
    if (!(confirm ? ensureReady() : ensureConnected())) return false;  // only a confirmed command needs replies
    uint8_t payload[11];
    memcpy(payload, TUYA_DP_SET, 3);
    payload[3] = 0x01;
    memcpy(payload + 4, item, itemLen);
    if (!sendAccess(light.address, payload, 4 + itemLen)) return false;
    if (!confirm) return true;
    // Confirmed when the light reports the DP back (low byte: values are one byte on this firmware).
    uint32_t start = millis();
    AccessMessage msg;
    while (uint32_t left = remaining(start, 3000)) {
        if (!nextMessage(msg, left)) break;
        if (msg.src != light.address || msg.opcode != OP_TUYA_STATUS || msg.params.empty() || msg.params[0] != 0x01)
            continue;
        std::map<int, uint32_t> dps;
        parseDps(msg.params, 1, dps);
        auto it = dps.find(dp);
        if (it != dps.end() && (it->second & 0xFF) == (value & 0xFF)) return true;
    }
    return false;
}

bool MeshController::setPower(const Light &light, bool on, bool confirm) {
    if (!light.sigOnOff) {
        uint8_t item[3] = {DP_POWER, DP_BOOL, (uint8_t)on};
        if (setDp(light, item, sizeof(item), DP_POWER, on, confirm)) return true;
        if (!confirm) return false;
    }
    if (!(confirm ? ensureReady() : ensureConnected())) return false;
    const uint8_t set[] = {0x82, uint8_t(confirm ? 0x02 : 0x03), uint8_t(on), powerTid_++};
    if (!confirm) return sendAccess(light.address, set, sizeof(set));
    Bytes st;
    if (!request(light.address, set, sizeof(set), nullptr, 0x8204, st, 2000, 2) ||
        (st.size() != 1 && st.size() != 3) || st[0] != uint8_t(on)) return false;
    rememberSigOnOff(light);
    return true;
}

void MeshController::rememberSigOnOff(const Light &light) {
    if (light.sigOnOff) return;
    if (Light *saved = store_.light(light.number)) {
        saved->sigOnOff = true;
        if (!store_.save()) Serial.println("Could not save Generic OnOff preference");
    }
    Serial.println("  using standard Generic OnOff for this light");
}

bool MeshController::getSigPower(const Light &light, LightState &out, uint32_t timeoutMs) {
    const uint8_t get[] = {0x82, 0x01};
    Bytes st;
    if (!request(light.address, get, sizeof(get), nullptr, 0x8204, st, timeoutMs, 1) ||
        (st.size() != 1 && st.size() != 3) || st[0] > 1) return false;
    out.known = true;
    out.power = st[0];
    rememberSigOnOff(light);
    return true;
}

bool MeshController::setBrightness(const Light &light, int percent, bool confirm) {
    uint8_t item[6] = {DP_BRIGHTNESS, DP_VALUE};
    put32(item + 2, constrain(percent, 1, 100));
    return setDp(light, item, sizeof(item), DP_BRIGHTNESS, constrain(percent, 1, 100), confirm);
}

bool MeshController::setColor(const Light &light, RgbColor rgb) {
    if (!ensureReady()) return false;
    HslColor color = rgbToHsl(rgb);
    uint8_t payload[11] = {0x82, 0x76};
    putLE16(payload + 2, color.lightness);
    putLE16(payload + 4, color.hue);
    putLE16(payload + 6, color.saturation);
    payload[8] = powerTid_++;
    // Explicit zero transition/delay: confirmation describes the final color.
    Bytes status;
    if (!request(light.address, payload, sizeof(payload), nullptr, 0x8278, status, 2500, 2) ||
        (status.size() != 6 && status.size() != 7)) return false;
    return memcmp(status.data(), payload + 2, 6) == 0;
}

bool MeshController::getColor(const Light &light, RgbColor &rgb) {
    if (!ensureReady()) return false;
    const uint8_t get[] = {0x82, 0x6D};
    Bytes status;
    if (!request(light.address, get, sizeof(get), nullptr, 0x8278, status, 2500, 2) ||
        (status.size() != 6 && status.size() != 7)) return false;
    HslColor color{uint16_t(status[0] | status[1] << 8), uint16_t(status[2] | status[3] << 8),
                   uint16_t(status[4] | status[5] << 8)};
    rgb = hslToRgb(color);
    return true;
}

bool MeshController::setTemperature(const Light &light, int kelvin, bool confirm) {
    // Like the Linklite app: DP4 = kelvin / 100, then DP101 = 3.
    uint32_t v = (constrain(kelvin, 2700, 6500) + 50) / 100;
    uint8_t item[6] = {DP_TEMPERATURE, DP_VALUE};
    put32(item + 2, v);
    bool ok = setDp(light, item, sizeof(item), DP_TEMPERATURE, v, confirm);
    uint8_t commit[3] = {DP_TEMP_COMMIT, DP_ENUM, 3};
    setDp(light, commit, sizeof(commit), DP_TEMP_COMMIT, 3, confirm);
    return ok;
}

bool MeshController::getState(const Light &light, LightState &out, uint32_t timeoutMs) {
    out = LightState();
    if (!ensureReady()) return false;
    if (light.sigOnOff) return getSigPower(light, out, timeoutMs);
    const uint8_t ids[] = {DP_POWER, DP_BRIGHTNESS, DP_TEMPERATURE};
    uint8_t payload[3 + 2 + sizeof(ids)];
    memcpy(payload, TUYA_DP_GET, 3);
    payload[3] = 0x01;
    payload[4] = sizeof(ids);
    memcpy(payload + 5, ids, sizeof(ids));
    if (!sendAccess(light.address, payload, sizeof(payload))) return false;

    std::map<int, uint32_t> dps;
    uint32_t start = millis();
    AccessMessage msg;
    while (uint32_t left = remaining(start, timeoutMs)) {
        if (dps.count(DP_POWER) && dps.count(DP_BRIGHTNESS) && dps.count(DP_TEMPERATURE)) break;
        if (shouldCancel && shouldCancel()) return false;
        if (!nextMessage(msg, left < 20 ? left : 20)) continue;  // short slices so a cancel is noticed quickly
        if (msg.src == light.address && msg.opcode == OP_TUYA_STATUS && !msg.params.empty() && msg.params[0] == 0x01)
            parseDps(msg.params, 1, dps);
    }
    if (!dps.count(DP_POWER)) return getSigPower(light, out, timeoutMs);
    out.known = true;
    out.power = dps[DP_POWER];
    out.brightness = dps.count(DP_BRIGHTNESS) ? dps[DP_BRIGHTNESS] : 0;
    out.kelvin = dps.count(DP_TEMPERATURE) ? dps[DP_TEMPERATURE] * 100 : 0;
    return true;
}

// ------------------------------------------------------------------ pairing --

std::vector<FoundDevice> MeshController::scanNew(uint32_t ms) {
    link_.disconnect();  // a connected light stops advertising, and scanning is cleaner
    return link_.scanUnprovisioned(ms);
}

bool MeshController::provision(uint16_t address, uint8_t devKey[16], uint8_t &elements, String &error) {
    ProvisioningCrypto pc;
    auto send = [&](uint8_t pduType, const uint8_t *params, size_t len) {
        uint8_t buf[1 + 64];
        buf[0] = pduType;
        memcpy(buf + 1, params, len);
        bool ok = link_.send(PDU_PROVISIONING, buf, len + 1);
        Serial.printf("  prov send 0x%02x (%u bytes) -> %s\n", pduType, (unsigned)len, ok ? "ok" : "FAILED");
        return ok;
    };
    auto recv = [&](uint8_t expected, Bytes &params) {
        uint32_t start = millis();
        uint8_t type;
        Bytes pdu;
        while (uint32_t left = remaining(start, 15000)) {
            if (!link_.recv(type, pdu, left)) break;
            if (type != PDU_PROVISIONING || pdu.empty()) continue;
            if (pdu[0] == 0x09) {
                error = String("the light refused pairing (error ") + (pdu.size() > 1 ? pdu[1] : 0) + ")";
                return false;
            }
            if (pdu[0] != expected) {
                error = String("unexpected provisioning step ") + pdu[0];
                return false;
            }
            params.assign(pdu.begin() + 1, pdu.end());
            Serial.printf("  prov recv 0x%02x (%u bytes)\n", expected, (unsigned)params.size());
            return true;
        }
        Serial.printf("  prov recv 0x%02x TIMEOUT\n", expected);
        error = "the light stopped answering during pairing";
        return false;
    };

    const uint8_t invite[1] = {0x05};  // attention timer 5 s
    const uint8_t start[5] = {0, 0, 0, 0, 0};  // FIPS P-256, no OOB public key, no OOB auth
    Bytes caps, devPub, devConf, randD, done;
    uint8_t pub[64], randP[16], conf[16], data[33];

    if (!send(0x00, invite, 1) || !recv(0x01, caps)) return false;
    if (caps.size() != 11) {
        error = "bad capabilities";
        return false;
    }
    elements = caps[0] ? caps[0] : 1;
    if (!send(0x02, start, 5) || !pc.generateKeyPair(pub) || !send(0x03, pub, 64) || !recv(0x03, devPub)) return false;
    if (devPub.size() != 64 || !pc.setDevicePublicKey(devPub.data())) {
        error = "bad public key from the light";
        return false;
    }
    Bytes inputs(invite, invite + 1);
    inputs.insert(inputs.end(), caps.begin(), caps.end());
    inputs.insert(inputs.end(), start, start + 5);
    inputs.insert(inputs.end(), pub, pub + 64);
    inputs.insert(inputs.end(), devPub.begin(), devPub.end());
    pc.setConfirmationInputs(inputs.data(), inputs.size());
    pc.provisionerConfirmation(randP, conf);
    if (!send(0x05, conf, 16) || !recv(0x05, devConf) || !send(0x06, randP, 16) || !recv(0x06, randD)) return false;
    if (devConf.size() != 16 || randD.size() != 16 || !pc.checkDeviceConfirmation(randD.data(), devConf.data())) {
        error = "confirmation mismatch (the light may need OOB authentication)";
        return false;
    }
    if (!pc.provisioningData(store_.netKey, 0, 0, store_.ivIndex, address, data)) {
        error = "encryption failed";
        return false;
    }
    // From here the light may own this address: never hand it out again.
    store_.nextAddress = address + elements;
    store_.save();
    if (!send(0x07, data, 33) || !recv(0x08, done)) return false;
    memcpy(devKey, pc.deviceKey(), 16);
    return true;
}

bool MeshController::configure(const Light &light, String &error) {
    const uint8_t *dk = light.devKey;
    uint16_t node = light.address;
    Bytes st;

    Serial.println("  adding app key");
    uint8_t addKey[20] = {0x00, 0x00, 0x00, 0x00};  // opcode, NetKeyIndex 0 / AppKeyIndex 0
    memcpy(addKey + 4, store_.appKey, 16);
    if (!request(node, addKey, sizeof(addKey), dk, OP_APPKEY_STATUS, st) || st.empty() || st[0] != 0) {
        error = "adding the app key failed";
        return false;
    }

    Serial.println("  reading models");
    const uint8_t getComp[3] = {0x80, 0x08, 0xFF};
    if (!request(node, getComp, sizeof(getComp), dk, OP_COMPOSITION_STATUS, st) || st.size() < 11) {
        error = "reading the light's models failed";
        return false;
    }
    // Composition page 0: page(1) CID PID VID CRPL Features (2 each), then elements:
    // Loc(2) NumS NumV, SIG model IDs (2), vendor model IDs (4)
    std::vector<std::pair<uint16_t, Bytes>> models;  // element address, model ID bytes (LE)
    size_t pos = 1 + 10;
    uint16_t element = node;
    while (pos + 4 <= st.size()) {
        uint8_t numS = st[pos + 2], numV = st[pos + 3];
        pos += 4;
        for (int i = 0; i < numS && pos + 2 <= st.size(); i++, pos += 2) {
            uint16_t id = st[pos] | st[pos + 1] << 8;
            if (id != 0x0000 && id != 0x0001) models.push_back({element, Bytes(st.begin() + pos, st.begin() + pos + 2)});
        }
        for (int i = 0; i < numV && pos + 4 <= st.size(); i++, pos += 4)
            models.push_back({element, Bytes(st.begin() + pos, st.begin() + pos + 4)});
        element++;
    }

    // Bind the app key to every model (like the Tuya app; the firmware un-pairs itself otherwise).
    Serial.printf("  binding %u models\n", (unsigned)models.size());
    for (auto &m : models) {
        uint8_t bind[2 + 2 + 2 + 4] = {0x80, 0x3D};
        putLE16(bind + 2, m.first);
        putLE16(bind + 4, 0);
        memcpy(bind + 6, m.second.data(), m.second.size());
        if (!request(node, bind, 6 + m.second.size(), dk, OP_MODEL_APP_STATUS, st) || st.empty() || st[0] != 0) {
            error = "binding a model failed";
            return false;
        }
    }

    Serial.println("  publication, network transmit, subscription");
    // Publication Set: OnOff -> group 0xD000, TTL 3, period 24 x 10 min, retransmit (same values as the Tuya app)
    uint8_t pub[1 + 11] = {0x03};
    putLE16(pub + 1, node);
    putLE16(pub + 3, 0xD000);
    pub[5] = 0x00;
    pub[6] = 0x00;
    pub[7] = 3;
    pub[8] = (3 << 6) | 24;
    pub[9] = (5 << 5) | 4;
    putLE16(pub + 10, 0x1000);
    const uint8_t transmit[3] = {0x80, 0x24, 5 | (2 << 3)};
    uint8_t sub[8] = {0x80, 0x1B};
    putLE16(sub + 2, node);
    putLE16(sub + 4, 0xC001);
    putLE16(sub + 6, 0x1000);
    if (!request(node, pub, sizeof(pub), dk, OP_PUBLICATION_STATUS, st) || st.empty() || st[0] != 0 ||
        !request(node, transmit, sizeof(transmit), dk, OP_NET_TRANSMIT_STATUS, st) ||
        !request(node, sub, sizeof(sub), dk, OP_SUBSCRIPTION_STATUS, st) || st.empty() || st[0] != 0) {
        error = "final setup step failed";
        return false;
    }
    return true;
}

bool MeshController::pair(const FoundDevice &device, int &number, String &error) {
    number = store_.freeNumber();
    if (number < 0) {
        error = "already 100 lights";
        return false;
    }
    link_.disconnect();
    bool connectedOk = false;
    for (int attempt = 0; attempt < 3 && !connectedOk; attempt++) {  // may still be rebooting after a reset
        connectedOk = link_.connectProvisioning(device.address);
        if (!connectedOk) delay(2000);
    }
    if (!connectedOk) {
        error = "could not connect to the light";
        return false;
    }

    Light light;
    light.number = number;
    light.address = store_.nextAddress;
    Serial.printf("Pairing as Light %d (address 0x%04x)\n", number, light.address);
    if (!provision(light.address, light.devKey, light.elements, error)) {
        link_.disconnect();
        return false;
    }
    light.configured = false;
    if (!store_.addLight(light)) {
        error = "could not save the provisioned light; export a backup before restarting";
        link_.disconnect();
        return false;
    }
    lastProxy.valid = true;
    lastProxy.type = device.address.getType();
    strncpy(lastProxy.text, device.address.toString().c_str(), sizeof(lastProxy.text) - 1);
    lastProxy.text[sizeof(lastProxy.text) - 1] = 0;
    saveProxy();
    // Try the existing link first (needed by some Telink lights). Other devices
    // disconnect while switching to the standard proxy service: reconnect once.
    bool ok = link_.switchToProxy() && sendProxyFilter();
    delay(100);
    ok = ok && configure(light, error);
    if (!ok) {
        Serial.println("  reconnecting to finish setup");
        link_.disconnect();
        delay(500);
        error = "";
        ok = link_.connectProxy(device.address, 5000) && sendProxyFilter();
        delay(100);
        ok = ok && configure(light, error);
    }
    if (!ok) {
        if (error.isEmpty()) error = "the light disconnected during setup";
        error += String("; keys saved as Light ") + number + ", retry with 'configure " + number + "'";
        link_.disconnect();
        return false;
    }
    store_.light(number)->configured = true;
    if (!store_.save()) {
        error = "could not save configuration status";
        return false;
    }
    return true;
}

bool MeshController::configureLight(int number, String &error) {
    Light *light = store_.light(number);
    if (!light) { error = "no such light"; return false; }
    if (!ensureReady()) { error = "could not connect to the light"; return false; }
    if (!configure(*light, error)) return false;
    light->configured = true;
    if (!store_.save()) { error = "could not save configuration status"; return false; }
    return true;
}

bool MeshController::forget(int number) {
    if (store_.light(number) == nullptr) return false;
    if (!store_.removeLight(number)) return false;
    if (store_.lights.empty()) link_.disconnect();
    return true;
}

bool MeshController::remove(int number, bool force, String &error) {
    Light *light = store_.light(number);
    if (light == nullptr) {
        error = "no such light";
        return false;
    }
    bool reset = false;
    if (ensureReady()) {
        const uint8_t nodeReset[2] = {0x80, 0x49};
        Bytes st;
        reset = request(light->address, nodeReset, sizeof(nodeReset), light->devKey, OP_NODE_RESET_STATUS, st, 3000, 2);
    }
    if (!reset && !force) {
        error = "the light did not confirm the reset; its keys have been kept";
        return false;
    }
    if (!store_.removeLight(number)) {
        error = "could not save removal; the light may already be reset, but its keys have been kept";
        return false;
    }
    if (store_.lights.empty()) link_.disconnect();
    return true;
}

bool MeshController::newNetwork() {
    link_.disconnect();
    if (!store_.newNetwork()) return false;
    core_.setKeys(store_.netKey, store_.appKey, store_.ivIndex);
    return true;
}
