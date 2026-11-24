#include "store.h"

#include <ArduinoJson.h>
#include <LittleFS.h>
#include <Preferences.h>

#include <algorithm>

#include "mesh_prov.h"  // meshRandom

namespace {

const char *STATE_FILE = "/mesh.json";
const uint32_t SEQ_BLOCK = 256;  // sequence numbers reserved per flash write
Preferences prefs;

String toHex(const uint8_t *p, size_t n) {
    static const char *d = "0123456789abcdef";
    String s;
    for (size_t i = 0; i < n; i++) {
        s += d[p[i] >> 4];
        s += d[p[i] & 15];
    }
    return s;
}

bool fromHex(const char *s, uint8_t *out, size_t n) {
    if (s == nullptr || strlen(s) != n * 2) return false;
    for (size_t i = 0; i < n; i++) {
        char b[3] = {s[2 * i], s[2 * i + 1], 0};
        char *end;
        out[i] = (uint8_t)strtoul(b, &end, 16);
        if (*end) return false;
    }
    return true;
}

}  // namespace

bool Store::begin() {
    if (!LittleFS.begin(true)) return false;  // formats the partition on first use
    prefs.begin("mesh", false);
    seq_ = prefs.getUInt("seq", 0);
    reserveSeq(seq_);

    File f = LittleFS.open(STATE_FILE, "r");
    if (!f) {
        Serial.println("No saved network: creating a new one");
        return newNetwork();
    }
    String json = f.readString();
    f.close();
    String error;
    if (!importJson(json, error)) {
        Serial.printf("Saved network unreadable (%s)\n", error.c_str());
        return false;
    }
    return true;
}

void Store::reserveSeq(uint32_t from) {
    seqReserved_ = from + SEQ_BLOCK;
    prefs.putUInt("seq", seqReserved_);
}

uint32_t Store::nextSeq() {
    if (seq_ >= seqReserved_) reserveSeq(seq_);
    return seq_++;
}

bool Store::newNetwork() {
    meshRandom(netKey, 16);
    meshRandom(appKey, 16);
    ivIndex = 0;
    src = 0x0001;
    nextAddress = 0x0100;
    lights.clear();
    seq_ = 0;  // new keys: no light has seen any of our sequence numbers
    reserveSeq(0);
    return save();
}

String Store::exportJson() {
    JsonDocument doc;
    doc["version"] = 1;
    doc["net_key"] = toHex(netKey, 16);
    doc["app_key"] = toHex(appKey, 16);
    doc["iv_index"] = ivIndex;
    doc["src"] = src;
    doc["seq"] = seq_;
    doc["next_address"] = nextAddress;
    JsonArray arr = doc["lights"].to<JsonArray>();
    for (const Light &l : lights) {
        JsonObject o = arr.add<JsonObject>();
        o["number"] = l.number;
        o["address"] = l.address;
        o["dev_key"] = toHex(l.devKey, 16);
        o["elements"] = l.elements;
        o["configured"] = l.configured;
        o["sig_onoff"] = l.sigOnOff;
    }
    String out;
    serializeJson(doc, out);
    return out;
}

bool Store::importJson(const String &json, String &error) {
    JsonDocument doc;
    if (deserializeJson(doc, json)) {
        error = "invalid JSON";
        return false;
    }
    uint8_t nk[16], ak[16];
    if (!fromHex(doc["net_key"], nk, 16) || !fromHex(doc["app_key"], ak, 16)) {
        error = "missing or bad net_key/app_key";
        return false;
    }
    std::vector<Light> list;
    for (JsonObject o : doc["lights"].as<JsonArray>()) {
        Light l;
        l.number = o["number"] | 0;
        l.address = o["address"] | 0;
        l.elements = o["elements"] | 1;
        l.configured = o["configured"] | true;
        l.sigOnOff = o["sig_onoff"] | false;
        if (l.number < 1 || l.number > MAX_LIGHTS || l.address == 0 || !fromHex(o["dev_key"], l.devKey, 16)) {
            error = "bad light entry";
            return false;
        }
        list.push_back(l);
    }
    memcpy(netKey, nk, 16);
    memcpy(appKey, ak, 16);
    ivIndex = doc["iv_index"] | 0;
    src = doc["src"] | 0x0001;
    nextAddress = doc["next_address"] | 0x0100;
    lights = list;
    std::sort(lights.begin(), lights.end(), [](const Light &a, const Light &b) { return a.number < b.number; });
    uint32_t seq = doc["seq"] | 0;
    if (seq > seq_) {  // never go backwards
        seq_ = seq;
        reserveSeq(seq_);
    }
    return save();
}

bool Store::save() {
    File f = LittleFS.open("/mesh.tmp", "w");
    if (!f) return false;
    String json = exportJson();
    bool ok = f.print(json) == json.length();
    f.close();
    return ok && LittleFS.rename("/mesh.tmp", STATE_FILE);  // atomic replace
}

int Store::freeNumber() const {
    for (int n = 1; n <= MAX_LIGHTS; n++) {
        bool used = false;
        for (const Light &l : lights) used |= l.number == n;
        if (!used) return n;
    }
    return -1;
}

Light *Store::light(int number) {
    for (Light &l : lights)
        if (l.number == number) return &l;
    return nullptr;
}

const Light *Store::lightByAddress(uint16_t address) const {
    for (const Light &l : lights)
        if (address >= l.address && address < l.address + l.elements) return &l;
    return nullptr;
}

bool Store::addLight(const Light &light) {
    lights.push_back(light);
    std::sort(lights.begin(), lights.end(), [](const Light &a, const Light &b) { return a.number < b.number; });
    if (light.address + light.elements > nextAddress) nextAddress = light.address + light.elements;
    return save();
}

bool Store::removeLight(int number) {
    auto it = std::find_if(lights.begin(), lights.end(), [&](const Light &l) { return l.number == number; });
    if (it == lights.end()) return false;
    Light removed = *it;
    size_t index = it - lights.begin();
    lights.erase(it);
    if (save()) return true;
    lights.insert(lights.begin() + index, removed);
    return false;
}
