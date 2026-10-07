// OLED + 4 buttons user interface for the standalone remote.
// Buttons (right side of the board, top to bottom): K1 UP, K2 DOWN, K3 '#' = power (long: all lights),
// K4 '*' = mode (long: back to Light). In Light mode UP/DOWN = previous/next light; when adjusting, UP = more.
// Screen turns off after SCREEN_TIMEOUT_S; the first press wakes it (and `#` also toggles the light).
// Compiled out (empty) when the board has no screen configured (OLED_SDA not defined).
#pragma once

#include <Arduino.h>

#include "mesh_controller.h"

// Seconds of inactivity before the screen turns off (Bluetooth stays connected, so a press
// still reacts at once). Set at build time (platformio.ini: -DSCREEN_TIMEOUT_S=60); 0 = always on.
#ifndef SCREEN_TIMEOUT_S
#define SCREEN_TIMEOUT_S 30
#endif

// Battery option: deep sleep after this many idle seconds (0 = never; the normal build). Any button
// wakes the board (it reboots, reconnects directly to the remembered light, and a `#` wake also toggles
// power). Set in a build environment: -DSLEEP_AFTER_S=5. Not for 30 s after console input (development).
#ifndef SLEEP_AFTER_S
#define SLEEP_AFTER_S 0
#endif

// Check ~1.5 s after each change that the light followed (needs the light's replies, so a longer wake).
// The battery build turns it off (-DVERIFY_SYNC=0): the remote just sends and goes back to sleep.
#ifndef VERIFY_SYNC
#define VERIFY_SYNC 1
#endif

// Board LED (a WS2812 RGB LED, e.g. GPIO48 on the S3 Super Mini): switched off at boot and before sleep.
// Build setting -DLED_PIN=48; leave it undefined for boards without such an LED. (A plain power LED wired
// to the supply cannot be switched off by software: remove it on the board.)
inline void boardLedOff() {
#ifdef LED_PIN
    neopixelWrite(LED_PIN, 0, 0, 0);
#endif
}

class Ui {
public:
    explicit Ui(MeshController &controller) : c_(controller) {}
    void begin();
    void loop();  // call often; never waits for Bluetooth (a background task talks to the lights)
    void raw();   // print raw button levels (console command "buttons")
    void touch() { lastActivity_ = millis(); }
    void noteConsole() { lastConsole_ = millis() | 1; }  // console input received: do not sleep for a while (development)  // user did something: restart the idle timer
    uint32_t idleMs() const { return millis() - lastActivity_; }
    void wake();  // screen on
    // Run the CPU faster for `ms` (it idles at CPU_MHZ to save power and heat).
    void boost(uint32_t ms, uint32_t mhz = 0);
    bool screenOn() const { return screenOn_; }
    bool busy();  // a command, check or connection is still in progress (do not sleep yet)

private:
    enum Mode { MODE_LIGHT, MODE_BRIGHT, MODE_TEMP, MODE_SETUP, MODE_COUNT };
    // What the screen shows for a light (and what we want it to be). The UI changes the values
    // and raises a send* flag; the worker sends the latest value and clears the flag.
    struct Cache {
        volatile bool known = false;
        volatile bool power = false;
        volatile int bright = 50;
        volatile int kelvin = 4000;
        volatile bool sendPower = false, sendBright = false, sendTemp = false, needRead = false;
        volatile bool online = false;  // answered us through the mesh (a light of the network, in range, powered)
        volatile bool probe = false;   // check whether it answers (does not change what the screen shows)
        // Sync (remote -> light only): after the user changes something, check ~1.5 s later that
        // the light followed and re-send (3 times at most) if not. The light's values never replace ours.
        volatile bool verifyPower = false, verifyBright = false, verifyTemp = false;
        volatile uint32_t verifyAt = 0;  // 0 = nothing to verify
        volatile uint8_t retries = 0;
        bool syncing() const { return sendPower || sendBright || sendTemp || verifyAt; }
    };

    Cache *cache(int number) { return &caches_[constrain(number, 0, 100)]; }
    Cache *selected();
    void draw();
    void message(const char *line1, const char *line2 = "");
    void onButton(int index, bool longPress, bool repeat);
    void doAdd();
    void doRemove();
    int removeTarget();  // light number Setup > Remove would act on (0 = none chosen)
    void allPower();
    void setState(int number, const LightState &s);
    void userChanged(Cache *k, bool power, bool bright, bool temp);
    void loadState();  // last state per light, remembered in flash (the remote is the master)
    void saveState();
    static void workerEntry(void *self);
    void worker();
    void noteAnswer(bool answered);  // self-recovery bookkeeping (worker task)
    void applyBoost();
    void checkDisplay();  // restart the I2C bus + display if the OLED stopped answering
    [[noreturn]] void sleepNow();  // return to the idle speed when the boost has run out
    bool anySend();  // any command waiting to be sent to a light?

    MeshController &c_;
    Cache caches_[101];  // indexed by light number (1-100)
    int sel_ = 0;  // 0 = all lights (default), 1..n = store.lights[sel_ - 1]
    Mode mode_ = MODE_LIGHT;
    int setupItem_ = 0;  // 0 add, 1 remove
    uint32_t lastAction_ = 0;
    uint32_t lastActivity_ = 0;
    volatile bool dirty_ = true;
    bool ok_ = false;
    bool started_ = false;
    volatile bool screenOn_ = true;
    volatile bool syncFailed_ = false;
    uint32_t lastReconnect_ = 0, lastProbe_ = 0;
    int probeIdx_ = 0;
    int silentReads_ = 0;
    uint32_t lastRecover_ = 0;
    int onlineCount();
    uint32_t boostUntil_ = 0;  // 0 = running at the idle speed
    uint32_t saveAt_ = 0;
    uint32_t lastConsole_ = 0;  // 0 = never
    uint64_t wakeMask_ = 0;  // buttons (GPIO bits) that woke us from deep sleep  // when to write the state to flash (0 = nothing to save)
    volatile bool wantConnect_ = false;
    volatile bool sendFailed_ = false;
    volatile const char *status_ = nullptr;  // worker activity shown on screen ("Connecting...")
    String note_;  // short status line (last result)
    uint32_t noteAt_ = 0;
};
