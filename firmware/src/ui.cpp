#include "ui.h"

#ifdef OLED_SDA
#include <U8g2lib.h>
#include <Preferences.h>
#if SLEEP_AFTER_S > 0
#include <driver/rtc_io.h>
#include <esp_sleep.h>
#endif
#include <Wire.h>

#ifdef OLED_SH1106
static U8G2_SH1106_128X64_NONAME_F_HW_I2C display(U8G2_R0, U8X8_PIN_NONE);
#else
static U8G2_SSD1306_128X64_NONAME_F_HW_I2C display(U8G2_R0, U8X8_PIN_NONE);
#endif

static const int BTN_PINS[4] = {BTN1_PIN, BTN2_PIN, BTN3_PIN, BTN4_PIN};
#ifdef BUTTONS_ACTIVE_HIGH
static const int PRESSED = HIGH;
#else
static const int PRESSED = LOW;
#endif

#ifndef OLED_CONTRAST
#define OLED_CONTRAST 100  // 0-255
#endif

#ifndef CPU_MHZ
#define CPU_MHZ 80  // idle speed (keep in sync with main.cpp)
#endif
#ifndef CPU_BOOST_MHZ
#define CPU_BOOST_MHZ 160  // briefly after a button press
#endif
#ifndef CPU_BOOST_MS
#define CPU_BOOST_MS 1500
#endif
#ifndef CPU_PAIR_MHZ
#define CPU_PAIR_MHZ 240  // pairing does elliptic-curve maths
#endif

static const uint32_t LONG_MS = 700;      // long press
static const uint32_t REPEAT_DELAY = 400; // hold -> repeat for -/+
static const uint32_t REPEAT_MS = 120;
static const char *MODE_NAMES[] = {"LIGHT", "BRIGHT", "TEMP", "SETUP"};

#if SLEEP_AFTER_S > 0
RTC_DATA_ATTR static int rtcSelected = 0;  // selected entry survives deep sleep
#endif

// The OLED can be left holding SDA low if the chip was reset in the middle of a transfer (it
// keeps its power): clock SCL until it lets go, then send a STOP, before (re)starting the I2C driver.
static void i2cBusClear() {
    pinMode(OLED_SDA, INPUT_PULLUP);
    pinMode(OLED_SCL, OUTPUT);
    for (int i = 0; i < 16 && digitalRead(OLED_SDA) == LOW; i++) {
        digitalWrite(OLED_SCL, LOW);
        delayMicroseconds(5);
        digitalWrite(OLED_SCL, HIGH);
        delayMicroseconds(5);
    }
    pinMode(OLED_SDA, OUTPUT);  // STOP: SDA low -> high while SCL is high
    digitalWrite(OLED_SDA, LOW);
    delayMicroseconds(5);
    digitalWrite(OLED_SDA, HIGH);
    delayMicroseconds(5);
}

void Ui::begin() {
#if SLEEP_AFTER_S > 0
    sel_ = rtcSelected;
    if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT1) wakeMask_ = esp_sleep_get_ext1_wakeup_status();
#endif
    touch();
    for (int pin : BTN_PINS) pinMode(pin, PRESSED == LOW ? INPUT_PULLUP : INPUT_PULLDOWN);
    i2cBusClear();
    Wire.begin(OLED_SDA, OLED_SCL);
    ok_ = display.begin();
    display.setBusClock(400000);
    display.setContrast(OLED_CONTRAST);  // dimmer = less current
    display.setFont(u8g2_font_6x12_tr);
    message("Linklite remote", "starting...");
}

void Ui::setState(int number, const LightState &s) {
    Cache *k = cache(number);
    if (!s.known) return;
    k->power = s.power;
    k->bright = constrain(s.brightness, 1, 100);
    k->kelvin = constrain(s.kelvin, 2700, 6500);
    k->known = true;
    dirty_ = true;
}

// The user changed power/brightness/temperature: the worker sends it, then verifies it.
void Ui::userChanged(Cache *k, bool power, bool bright, bool temp) {
    k->sendPower |= power;
    k->sendBright |= bright;
    k->sendTemp |= temp;
#if VERIFY_SYNC
    k->verifyPower |= power;
    k->verifyBright |= bright;
    k->verifyTemp |= temp;
    k->retries = 0;
    k->verifyAt = millis() + 1500;
#endif
    k->known = true;
    saveAt_ = millis() + 3000;  // remember it (debounced)
}

struct Saved {
    uint8_t known, power, bright, kelvin100;
};

void Ui::loadState() {
    Saved saved[101] = {};
    Preferences prefs;
    if (!prefs.begin("ui", true)) return;
    if (prefs.getBytesLength("st") == sizeof(saved)) prefs.getBytes("st", saved, sizeof(saved));
    prefs.end();
    for (int n = 0; n <= 100; n++) {
        if (!saved[n].known) continue;
        Cache &k = caches_[n];
        k.power = saved[n].power;
        k.bright = constrain((int)saved[n].bright, 1, 100);
        k.kelvin = constrain((int)saved[n].kelvin100 * 100, 2700, 6500);
        k.known = true;
    }
}

void Ui::saveState() {
    Saved saved[101] = {};
    for (int n = 0; n <= 100; n++) {
        const Cache &k = caches_[n];
        if (!k.known) continue;
        saved[n] = {1, (uint8_t)k.power, (uint8_t)k.bright, (uint8_t)(k.kelvin / 100)};
    }
    Preferences prefs;
    if (!prefs.begin("ui", false)) return;
    prefs.putBytes("st", saved, sizeof(saved));
    prefs.end();
}

int Ui::onlineCount() {
    if (!c_.connected()) return 0;
    int n = 0;
    for (const Light &l : c_.store().lights) n += cache(l.number)->online;
    return n;
}

Ui::Cache *Ui::selected() {
    auto &lights = c_.store().lights;
    if (lights.empty()) return nullptr;
    if (sel_ > (int)lights.size()) sel_ = lights.size();  // 0 = all lights, 1..n = a light
    return sel_ == 0 ? cache(0) : cache(lights[sel_ - 1].number);
}

// Background task: owns all communication with the lights, so the buttons never wait for Bluetooth.
void Ui::workerEntry(void *self) { static_cast<Ui *>(self)->worker(); }

bool Ui::anySend() {
    for (int n = 1; n <= 100; n++)
        if (caches_[n].sendPower || caches_[n].sendBright || caches_[n].sendTemp) return true;
    return false;
}

// Several silent reads in a row while the link looks fine: the connection may be stuck (or the
// light may have dropped us). Reconnect from scratch, at most once a minute.
void Ui::noteAnswer(bool answered) {
    if (answered) {
        silentReads_ = 0;
        return;
    }
    if (++silentReads_ < 3 || millis() - lastRecover_ < 60000) return;
    silentReads_ = 0;
    lastRecover_ = millis();
    Serial.println("[recover] light not answering: reconnecting");
    c_.disconnect();
    c_.forgetProxy();
    wantConnect_ = true;
}

void Ui::worker() {
    for (;;) {
        bool did = false;
        if (wantConnect_) {
            wantConnect_ = false;
            did = true;
            status_ = "Connecting...";
            dirty_ = true;
            {
                MeshController::Guard g(c_);
                bool linked = c_.ensureConnected();
                for (const Light &l : c_.store().lights) {
                    if (linked && SLEEP_AFTER_S == 0) cache(l.number)->probe = true;  // which lights answer? (not in the battery build)
                    else cache(l.number)->online = false;
                }
            }
            status_ = nullptr;
            dirty_ = true;
        }
        for (int n = 1; n <= 100; n++) {
            Cache &k = caches_[n];
            bool verifyDue = k.verifyAt && (int32_t)(millis() - k.verifyAt) >= 0;
            if (!(k.sendPower || k.sendBright || k.sendTemp || k.needRead || k.probe || verifyDue)) continue;
            did = true;
            MeshController::Guard g(c_);
            const Light *found = c_.store().light(n);
            if (found == nullptr) {  // removed meanwhile
                k.sendPower = k.sendBright = k.sendTemp = k.needRead = k.probe = false;
                k.verifyAt = 0;
                continue;
            }
            Light light = *found;
            if (!c_.connected()) {
                status_ = "Connecting...";
                dirty_ = true;
            }
            // Clear a flag before sending: a change made meanwhile raises it again.
            if (k.sendPower) {
                k.sendPower = false;
                bool sent = c_.setPower(light, k.power, false);
                Serial.printf("[tx] Light %d power %s: %s\n", n, k.power ? "ON" : "OFF", sent ? "sent" : "FAILED");
                if (!sent) sendFailed_ = true;
            }
            if (k.sendBright) {
                k.sendBright = false;
                if (!c_.setBrightness(light, k.bright, false)) sendFailed_ = true;
            }
            if (k.sendTemp) {
                k.sendTemp = false;
                if (!c_.setTemperature(light, k.kelvin, false)) sendFailed_ = true;
            }
            // Commands first: reads (verification, probes) wait until every pending command is out.
            if (anySend()) {
                status_ = nullptr;
                dirty_ = true;
                continue;
            }
            if (k.verifyAt && !(k.sendPower || k.sendBright || k.sendTemp) && (int32_t)(millis() - k.verifyAt) >= 0) {
                LightState s;
                bool ok = c_.getState(light, s, 800);  // short wait: a light that does not answer quickly will not
                if (anySend()) continue;  // cancelled for a new command: check again later (verifyAt stays due)
                k.online = ok;
                noteAnswer(ok);
                if (!(k.sendPower || k.sendBright || k.sendTemp)) {  // user didn't change anything meanwhile
                    bool bad = false;
                    if (ok) {
                        // A reply may omit a value (reported as 0): only compare what the light told us.
                        bool brightBad = s.brightness > 0 && abs(s.brightness - k.bright) > 1;
                        bool tempBad = s.kelvin > 0 && abs(s.kelvin - k.kelvin) > 100;
                        bad = (k.verifyPower && s.power != k.power) || (k.verifyBright && brightBad) || (k.verifyTemp && tempBad);
                    }
                    if (ok && !bad) {
                        k.verifyAt = 0;  // the light has what we asked for
                        k.verifyPower = k.verifyBright = k.verifyTemp = false;
                    } else if (k.retries < (ok ? 3 : 1)) {  // an unreachable light is not worth many retries
                        k.retries = k.retries + 1;
                        if (ok) {  // re-send only what differs
                            k.sendPower = k.verifyPower && s.power != k.power;
                            k.sendBright = k.verifyBright && s.brightness > 0 && abs(s.brightness - k.bright) > 1;
                            k.sendTemp = k.verifyTemp && s.kelvin > 0 && abs(s.kelvin - k.kelvin) > 100;
                        }
                        k.verifyAt = millis() + 1500;
                    } else {  // gave up (the light is unreachable or ignores us); keep our value
                        k.verifyAt = 0;
                        k.verifyPower = k.verifyBright = k.verifyTemp = false;
                        syncFailed_ = true;
                    }
                }
            }
            if (k.needRead) {
                k.needRead = false;
                LightState s;
                bool ok = c_.getState(light, s, 1500);
                if (anySend()) {  // cancelled for a new command: read again later
                    k.needRead = true;
                    continue;
                }
                k.online = ok;
                if (!(k.sendPower || k.sendBright || k.sendTemp)) {  // don't overwrite what the user just set
                    if (ok) setState(n, s);
                    else k.known = true;  // no answer: show defaults rather than "..." forever
                }
                if (!ok) sendFailed_ = true;
            }
            if (k.probe) {
                k.probe = false;
                LightState s;
                bool answered = c_.getState(light, s, 800);
                if (anySend()) k.probe = true;  // cancelled for a new command: probe again later
                else {
                    k.online = answered;  // reachability only: the screen keeps the remote's own values
                    noteAnswer(answered);
                }
            }
            status_ = nullptr;
            dirty_ = true;
        }
        if (!did) {
            {
                MeshController::Guard g(c_);
                c_.poll();  // lights' own messages (their time requests)
                uint32_t now = millis();
                bool haveLights = !c_.store().lights.empty();
                if (haveLights && !c_.connected() && now - lastReconnect_ > 10000) {  // link dropped: reconnect
                    lastReconnect_ = now;
                    wantConnect_ = true;
                } else if (haveLights && screenOn_ && c_.connected() && now - lastProbe_ > 20000) {  // only while the screen is on
                    lastProbe_ = now;  // one light per round: who is still reachable?
                    const auto &ls = c_.store().lights;
                    cache(ls[probeIdx_++ % ls.size()].number)->probe = true;
                }
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}

void Ui::message(const char *l1, const char *l2) {
    display.clearBuffer();
    display.setFont(u8g2_font_7x13B_tr);
    display.drawStr((128 - display.getStrWidth(l1)) / 2, 28, l1);
    display.setFont(u8g2_font_6x12_tr);
    display.drawStr((128 - display.getStrWidth(l2)) / 2, 46, l2);
    display.sendBuffer();
}

static void bar(int x, int y, int w, int percent, bool highlight) {
    display.drawFrame(x, y, w, 7);
    int fill = (w - 4) * constrain(percent, 0, 100) / 100;
    display.drawBox(x + 2, y + 2, fill, 3);
    if (highlight) display.drawFrame(x - 2, y - 2, w + 4, 11);
}

void Ui::draw() {
    auto &lights = c_.store().lights;
    display.clearBuffer();
    display.setFont(u8g2_font_6x12_tr);

    // Header: light x/n on the left, mode on the right (inverted).
    char buf[40];
    if (lights.empty()) snprintf(buf, sizeof buf, "No lights");
    else if (sel_ == 0) snprintf(buf, sizeof buf, "All %d/%u online", onlineCount(), (unsigned)lights.size());
    else snprintf(buf, sizeof buf, "Light %d (%d/%u)", lights[sel_ - 1].number, sel_, (unsigned)lights.size());
    display.drawStr(0, 10, buf);
    int mw = display.getStrWidth(MODE_NAMES[mode_]) + 4;
    display.drawBox(128 - mw, 0, mw, 12);
    display.setDrawColor(0);
    display.drawStr(128 - mw + 2, 10, MODE_NAMES[mode_]);
    display.setDrawColor(1);

    if (mode_ == MODE_SETUP) {
        char removeText[24] = "Remove light";
        if (int target = removeTarget()) snprintf(removeText, sizeof removeText, "Remove Light %d", target);
        const char *items[] = {"Add light", removeText};
        for (int i = 0; i < 2; i++) {
            int y = 28 + i * 14;
            if (i == setupItem_) display.drawStr(0, y, ">");
            display.drawStr(10, y, items[i]);
        }
        display.setFont(u8g2_font_5x7_tr);
        display.drawStr(0, 63, setupItem_ == 0 ? "Press # to start" : "HOLD # to confirm");
    } else if (lights.empty()) {
        display.drawStr(0, 32, "Put a light in pairing");
        display.drawStr(0, 46, "mode, then * > Setup");
    } else {
        Cache *k = selected();
        display.setFont(u8g2_font_logisoso24_tr);
        bool all = sel_ == 0;
        int on = 0;
        bool syncing = k->syncing();
        for (const Light &l : lights) {
            on += cache(l.number)->power;
            syncing |= all && cache(l.number)->syncing();
        }
        // All lights looks like a normal light: ON if any light is on (the remote's own record), else OFF.
        const char *state = all ? (on > 0 ? "ON" : "OFF") : !k->known ? "..." : k->power ? "ON" : "OFF";
        display.drawStr(0, 40, state);
        display.setFont(u8g2_font_6x12_tr);
        snprintf(buf, sizeof buf, "%d%%", k->bright);
        display.drawStr(128 - display.getStrWidth(buf), 28, buf);
        snprintf(buf, sizeof buf, "%dK", k->kelvin);
        display.drawStr(128 - display.getStrWidth(buf), 40, buf);
        display.setFont(u8g2_font_5x7_tr);
        if (syncing) display.drawStr(70, 30, "sync");  // change in flight to the light
        if (!c_.connected()) display.drawStr(70, 38, "no BT");
        else if (sel_ > 0 && !k->online) display.drawStr(70, 38, "offline");
        display.setFont(u8g2_font_6x12_tr);
        bar(0, 45, 124, k->bright, mode_ == MODE_BRIGHT);
        bar(0, 56, 124, (k->kelvin - 2700) * 100 / 3800, mode_ == MODE_TEMP);
    }
    const char *status = (const char *)status_;
    bool showNote = note_.length() && millis() - noteAt_ < 3000;
    if (status || showNote) {  // worker activity wins over the last result
        display.setFont(u8g2_font_5x7_tr);
        display.setDrawColor(0);
        display.drawBox(0, 14, 128, 9);
        display.setDrawColor(1);
        display.drawStr(1, 21, status ? status : note_.c_str());
    }
    display.sendBuffer();
}

void Ui::allPower() {
    auto &lights = c_.store().lights;
    if (lights.empty()) return;
    bool any = false;
    for (const Light &l : lights) any |= cache(l.number)->power;
    bool on = !any;  // any on -> all off, otherwise all on
    for (const Light &l : lights) {
        Cache *k = cache(l.number);
        k->power = on;
        userChanged(k, true, false, false);
    }
    dirty_ = true;
}

void Ui::doAdd() {
    boost(120000, CPU_PAIR_MHZ);  // full speed while pairing
    MeshController::Guard guard(c_);  // pairing owns Bluetooth: the worker waits
    message("Searching...", "light in pairing mode");
    std::vector<FoundDevice> found = c_.scanNew();
    if (found.empty()) {
        note_ = "No light found";
    } else {
        message("Pairing...", "wait ~20 s");
        int number;
        String error;
        if (c_.pair(found[0], number, error)) {
            char buf[32];
            snprintf(buf, sizeof buf, "Paired: Light %d", number);
            note_ = buf;
            int idx = 0;
            for (size_t i = 0; i < c_.store().lights.size(); i++)
                if (c_.store().lights[i].number == number) idx = i;
            sel_ = idx + 1;
            cache(number)->known = false;
            cache(number)->needRead = true;
            mode_ = MODE_LIGHT;
        } else {
            note_ = "Pair failed: " + error;
        }
    }
    noteAt_ = millis();
    dirty_ = true;
    boostUntil_ = millis() + 500;  // pairing done: back to the idle speed shortly
}

int Ui::removeTarget() {
    auto &lights = c_.store().lights;
    if (lights.empty()) return 0;
    if (sel_ > 0) return lights[min(sel_, (int)lights.size()) - 1].number;
    return lights.size() == 1 ? lights[0].number : 0;  // "All lights" with several lights: pick one first
}

void Ui::doRemove() {
    int number = removeTarget();
    if (number == 0) {
        note_ = c_.store().lights.empty() ? "No lights" : "Select a light first";
        noteAt_ = millis();
        dirty_ = true;
        return;
    }
    MeshController::Guard guard(c_);
    char buf[32];
    snprintf(buf, sizeof buf, "Light %d removed", number);
    if (c_.forget(number)) {  // only forgotten on this remote: nothing is sent to the light
        note_ = buf;
        cache(number)->known = false;
        cache(number)->online = false;
        cache(number)->sendPower = cache(number)->sendBright = cache(number)->sendTemp = false;
        cache(number)->verifyAt = 0;
    } else {
        note_ = "No such light";
    }
    if (sel_ > (int)c_.store().lights.size()) sel_ = c_.store().lights.size();
    noteAt_ = millis();
    dirty_ = true;
}

// index 0..3 = buttons 1..4. `repeat` is a held-button auto-repeat tick (only for 1/2).
void Ui::onButton(int index, bool longPress, bool repeat) {
    auto &lights = c_.store().lights;
    int n = lights.size();
    dirty_ = true;
    struct Done {  // restart the idle timer when the command (which may block) has finished
        Ui *ui;
        ~Done() { ui->lastAction_ = millis(); }
    } done{this};

    if (index == 3) {  // MODE
        mode_ = longPress ? MODE_LIGHT : (Mode)((mode_ + 1) % MODE_COUNT);
        if (mode_ == MODE_SETUP) setupItem_ = 0;
        return;
    }
    if (index == 2) {  // POWER
        if (mode_ == MODE_SETUP) {
            if (setupItem_ == 0 && !longPress) doAdd();
            else if (setupItem_ == 1 && longPress) doRemove();
        } else if (longPress) {
            allPower();
        } else if (n && sel_ == 0) {
            allPower();
        } else if (n) {
            Cache *k = selected();
            k->power = !k->power;
            userChanged(k, true, false, false);  // the worker sends and verifies it; the screen shows it at once
            note_ = "";
        }
        return;
    }
    // index 0 = UP (previous light / more), 1 = DOWN (next light / less)
    int dir = index == 0 ? -1 : 1;       // list direction
    int step = -dir;                      // up = increase
    if (mode_ == MODE_LIGHT) {
        if (repeat || !n) return;
        sel_ = (sel_ + dir + n + 1) % (n + 1);  // All lights, Light 1, Light 2, ...
        Cache *k = selected();
        if (sel_ > 0 && !k->known) k->needRead = true;  // never seen this light: read it once
    } else if (mode_ == MODE_SETUP) {
        if (!repeat) setupItem_ = 1 - setupItem_;
    } else if (n) {
        Cache *k = selected();
        note_ = "";
        bool bright = mode_ == MODE_BRIGHT;
        if (bright) k->bright = constrain(k->bright + step * (repeat ? 5 : 1), 1, 100);
        else k->kelvin = constrain(k->kelvin + step * (repeat ? 200 : 100), 2700, 6500);
        if (sel_ == 0) {  // All lights: push the value to every light
            for (const Light &l : lights) {
                Cache *lk = cache(l.number);
                lk->bright = k->bright;
                lk->kelvin = k->kelvin;
                userChanged(lk, false, bright, !bright);
            }
            saveAt_ = millis() + 3000;
        } else {
            userChanged(k, false, bright, !bright);
        }
    }
}

void Ui::boost(uint32_t ms, uint32_t mhz) {
    if (mhz == 0) mhz = CPU_BOOST_MHZ;
    if (mhz > ESP.getCpuFreqMHz()) setCpuFrequencyMhz(mhz);
    boostUntil_ = max(millis() + ms, boostUntil_ ? boostUntil_ : 0);
    if (boostUntil_ == 0) boostUntil_ = 1;
}

void Ui::applyBoost() {
    if (boostUntil_ && (int32_t)(millis() - boostUntil_) >= 0) {
        boostUntil_ = 0;
        setCpuFrequencyMhz(CPU_MHZ);
    }
}

bool Ui::busy() {
    if (wantConnect_) return true;
    for (int n = 1; n <= 100; n++) {
        const Cache &k = caches_[n];
        if (k.sendPower || k.sendBright || k.sendTemp || k.needRead || k.probe || k.verifyAt) return true;
    }
    return false;
}

#if SLEEP_AFTER_S > 0
void Ui::sleepNow() {
    MeshController::Guard g(c_);  // let the worker finish; never released: the worker must not reconnect now
    c_.disconnect();              // release the light for the phone app
    if (saveAt_) saveState();
    rtcSelected = sel_;
    display.clearBuffer();
    display.sendBuffer();
    display.setPowerSave(1);
    boardLedOff();
    uint64_t mask = 0;
    for (int pin : BTN_PINS) mask |= 1ULL << pin;
    for (uint32_t t = millis(); millis() - t < 5000;) {  // a held button would wake us at once
        bool any = false;
        for (int pin : BTN_PINS) any |= digitalRead(pin) == PRESSED;
        if (!any) break;
        delay(10);
    }
    for (int pin : BTN_PINS) {  // keep the pull resistors on during deep sleep
        rtc_gpio_init((gpio_num_t)pin);
        rtc_gpio_set_direction((gpio_num_t)pin, RTC_GPIO_MODE_INPUT_ONLY);
        if (PRESSED == LOW) {
            rtc_gpio_pulldown_dis((gpio_num_t)pin);
            rtc_gpio_pullup_en((gpio_num_t)pin);
        } else {
            rtc_gpio_pullup_dis((gpio_num_t)pin);
            rtc_gpio_pulldown_en((gpio_num_t)pin);
        }
    }
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);
    esp_sleep_enable_ext1_wakeup(mask, PRESSED == LOW ? ESP_EXT1_WAKEUP_ANY_LOW : ESP_EXT1_WAKEUP_ANY_HIGH);
    Serial.println("[sleep] deep sleep");
    Serial.flush();
    esp_deep_sleep_start();
}
#endif

// A transfer can time out (e.g. while Bluetooth or a flash write blocks interrupts) and leave the
// I2C driver in an error state for good. Check that the OLED answers; if not, restart the bus and the display.
void Ui::checkDisplay() {
    Wire.beginTransmission(0x3C);
    if (Wire.endTransmission() == 0) return;
    static uint32_t lastRecover = 0;
    if (millis() - lastRecover < 2000) return;
    lastRecover = millis();
    Serial.println("[i2c] screen not answering: restarting the bus");
    Wire.end();
    i2cBusClear();
    Wire.begin(OLED_SDA, OLED_SCL);
    ok_ = display.begin();
    display.setBusClock(400000);
    display.setContrast(OLED_CONTRAST);
    display.setPowerSave(screenOn_ ? 0 : 1);
    dirty_ = true;
}

void Ui::wake() {
    boost(CPU_BOOST_MS);
    touch();
    if (screenOn_) return;
    screenOn_ = true;
    lastProbe_ = 0;  // radio was quiet while the screen was off: check the lights now
    display.setPowerSave(0);
    dirty_ = true;
}

void Ui::raw() {
    Serial.printf("Buttons (pressed = %s):", PRESSED == LOW ? "LOW" : "HIGH");
    for (int i = 0; i < 4; i++) Serial.printf("  K%d(GPIO%d)=%d", i + 1, BTN_PINS[i], digitalRead(BTN_PINS[i]));
    Wire.beginTransmission(0x3C);
    int err = Wire.endTransmission();  // 0 = the OLED answers on the I2C bus
    Serial.printf("  OLED %s; I2C probe error %d; CPU %lu MHz\n", ok_ ? "ok" : "not found", err, (unsigned long)getCpuFrequencyMhz());
}

void Ui::loop() {
    struct State {
        bool down = false;
        bool longDone = false;
        uint32_t since = 0, lastRepeat = 0, lastChange = 0;
    };
    static State st[4];
    static bool first = true;
    uint32_t now = millis();
    if (!started_) {  // the controller is ready now: start the worker, connect in the background
        started_ = true;
        c_.onStatus = [this](uint16_t src, const std::map<int, uint32_t> &) {  // any report = that light is reachable
            if (const Light *l = c_.store().lightByAddress(src)) {
                cache(l->number)->online = true;
                dirty_ = true;
            }
        };
        caches_[0].known = true;  // "all lights": its own brightness/temperature, default 50% / 4000K
        c_.shouldCancel = [this] { return anySend(); };  // a command is waiting: stop reading, send it
        loadState();
        Serial.printf("[wake] button mask 0x%llx\n", (unsigned long long)wakeMask_);
        if (wakeMask_ & (1ULL << BTN3_PIN)) {  // woken by `#`: do what it was pressed for
            Serial.println("[wake] # pressed: toggling power");
            onButton(2, false, false);
        }
        xTaskCreatePinnedToCore(workerEntry, "lights", 16384, this, 1, nullptr, tskNO_AFFINITY);  // single-core chips (C3, C6) have no core 1
        if (!c_.store().lights.empty()) {
            wantConnect_ = true;
            for (const Light &l : c_.store().lights)
                if (!cache(l.number)->known) cache(l.number)->needRead = true;  // never seen this light: read it once
        }
    }
    if (syncFailed_) {
        syncFailed_ = false;
        note_ = "Light did not follow";
        noteAt_ = millis();
        dirty_ = true;
    }
    if (saveAt_ && (int32_t)(millis() - saveAt_) >= 0) {
        saveAt_ = 0;
        saveState();
    }
    applyBoost();
#if SLEEP_AFTER_S > 0
    bool consoleActive = lastConsole_ != 0 && millis() - lastConsole_ < 30000;  // someone is typing at the console
    if (started_ && !consoleActive && idleMs() > SLEEP_AFTER_S * 1000UL && !busy()) sleepNow();
    static uint32_t lastWhy = 0;
    if (started_ && idleMs() > SLEEP_AFTER_S * 1000UL && (consoleActive || busy()) && millis() - lastWhy > 2000) {
        lastWhy = millis();
        Serial.printf("[sleep] waiting: console=%d busy=%d connect=%d\n", consoleActive, busy(), (int)wantConnect_);
    }
#endif
    if (sendFailed_) {
        sendFailed_ = false;
        note_ = "Light not reachable";
        noteAt_ = millis();
        dirty_ = true;
    }
    if (first) {  // a button held at power-up is not a command: ignore it until released
        first = false;
        for (int i = 0; i < 4; i++)
            if (digitalRead(BTN_PINS[i]) == PRESSED) st[i].down = st[i].longDone = true, st[i].since = now;
    }
    for (int i = 0; i < 4; i++) {
        State &b = st[i];
        bool down = digitalRead(BTN_PINS[i]) == PRESSED;
        if (down != b.down && now - b.lastChange > 30) {  // debounce
            b.lastChange = now;
            b.down = down;
            if (down) {
                b.since = now;
                b.longDone = false;
                b.lastRepeat = now;
                bool wasOff = !screenOn_;
                wake();
                if (wasOff && i != 2) b.longDone = true;  // first press only wakes the screen; `#` still toggles power
                else if (i < 2) onButton(i, false, false);  // -/+ act on press
            } else if (!b.longDone && i >= 2) {
                onButton(i, false, false);  // power/mode: short press on release
            }
        } else if (down) {
            if (i >= 2 && !b.longDone && now - b.since >= LONG_MS) {
                b.longDone = true;
                onButton(i, true, false);
            } else if (i < 2 && now - b.since >= REPEAT_DELAY && now - b.lastRepeat >= REPEAT_MS) {
                b.lastRepeat = now;
                b.longDone = true;
                onButton(i, false, true);
            }
        }
    }
    if (lastAction_ > lastActivity_) lastActivity_ = lastAction_;  // blocking commands count from when they finish
    // idleMs() reads the clock afresh: `now` predates any blocking command run above, and
    // lastActivity_ may be later than it (unsigned wrap-around would turn the screen off at once).
    if (screenOn_ && SCREEN_TIMEOUT_S > 0 && idleMs() > SCREEN_TIMEOUT_S * 1000UL) {
        screenOn_ = false;
        display.setPowerSave(1);  // OLED off; everything else (Bluetooth connection) keeps running
    }
    uint32_t sinceNote = millis() - noteAt_;
    if (note_.length() && sinceNote >= 3000 && sinceNote < 3100) dirty_ = true;  // hide the note
    static uint32_t lastDraw = 0;
    if (!screenOn_) {
        // nothing to draw
    } else if (dirty_ && now - lastDraw > 30) {
        lastDraw = now;
        dirty_ = false;
        checkDisplay();
        draw();
    }
}

#else  // no screen configured

void Ui::begin() {}
void Ui::loop() {}
void Ui::wake() {}
void Ui::workerEntry(void *) {}
bool Ui::busy() { return false; }
void Ui::sleepNow() { for (;;) delay(1000); }
void Ui::boost(uint32_t, uint32_t) {}
void Ui::applyBoost() {}
void Ui::checkDisplay() {}
bool Ui::anySend() { return false; }
void Ui::noteAnswer(bool) {}
void Ui::worker() {}
void Ui::setState(int, const LightState &) {}
int Ui::onlineCount() { return 0; }
void Ui::loadState() {}
void Ui::saveState() {}
void Ui::userChanged(Cache *, bool, bool, bool) {}
void Ui::raw() { Serial.println("No screen/buttons configured for this board (see platformio.ini)."); }
#endif
