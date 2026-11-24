#include "tdisplay_ui.h"
#ifdef ENABLE_TDISPLAY
#include <Adafruit_ST7789.h>
#include <SPI.h>
#include <WiFi.h>

// Classic TTGO T-Display: ST7789 135x240, GPIO0/35 buttons (35 has an external pull-up).
static Adafruit_ST7789 display(&SPI, 5, 16, 23);
static constexpr int POWER_BUTTON = 0, NEXT_BUTTON = 35, BACKLIGHT = 4;
static constexpr uint16_t BACKGROUND = 0x10e3, MUTED = 0x9cf3, ACCENT = 0x76f2;

void TDisplayUi::begin() {
    pinMode(POWER_BUTTON, INPUT_PULLUP);
    pinMode(NEXT_BUTTON, INPUT);
    pinMode(BACKLIGHT, OUTPUT);
    digitalWrite(BACKLIGHT, HIGH);
    SPI.begin(18, -1, 19, 5);
    display.init(135, 240);
    display.setRotation(1);
    display.setTextWrap(false);
    display.fillScreen(BACKGROUND);
    commands_ = xQueueCreate(4, sizeof(Command));
    touch();
    draw();
    Serial.println("[display] TTGO T-Display 240x135; IO0 power, IO35 next band");
}

bool TDisplayUi::busy() {
    std::lock_guard<std::mutex> lock(mutex_);
    return state_.busy;
}

void TDisplayUi::raw() {
    Serial.printf("TTGO buttons: IO0=%d IO35=%d (pressed=0); display ST7789 240x135\n",
                  digitalRead(POWER_BUTTON), digitalRead(NEXT_BUTTON));
}

void TDisplayUi::workerEntry(void *self) { static_cast<TDisplayUi *>(self)->worker(); }

// Rotation: all bands, Band 1, Band 2, ... (all bands first and after start).
void TDisplayUi::worker() {
    int selected = 0;  // 0 = all bands
    bool first = true;
    for (;;) {
        Command command = Command::Refresh;
        xQueueReceive(commands_, &command, first ? 0 : pdMS_TO_TICKS(10000));
        first = false;
        if (command != Command::Refresh) {
            std::lock_guard<std::mutex> lock(mutex_);
            state_.busy = true;
            state_.note = "Bitte warten ...";
        }
        std::vector<Light> lights;
        {
            MeshController::Guard guard(controller_);
            lights = controller_.store().lights;
        }
        auto found = std::find_if(lights.begin(), lights.end(), [selected](const Light &l) { return l.number == selected; });
        if (command == Command::Next) found = found == lights.end() ? lights.begin() : found + 1;  // past the last: all
        selected = found == lights.end() ? 0 : found->number;
        State result = selected ? one(*found, command) : all(lights, command);
        std::lock_guard<std::mutex> lock(mutex_);
        state_ = result;
    }
}

TDisplayUi::State TDisplayUi::one(const Light &light, Command command) {
    MeshController::Guard guard(controller_);
    State result;
    result.number = light.number;
    LightState actual;
    bool answered = controller_.getState(light, actual);
    bool confirmed = true;
    // Toggle the current band state, never a cached/default value.
    if (answered && command == Command::Toggle) {
        confirmed = controller_.setPower(light, !actual.power);
        answered = controller_.getState(light, actual);
        Serial.printf("[display] Band %d toggle: %s\n", light.number, confirmed ? "confirmed" : "FAILED");
    }
    result.known = answered;
    result.on = actual.power;
    result.note = !confirmed ? "Schalten fehlgeschlagen" : answered ? "Vom Band gelesen" : "Band nicht erreichbar";
    return result;
}

// Toggle: any band on -> all off, otherwise all on. The lock is taken per band so HTTP and
// presence are not held off for the whole round.
TDisplayUi::State TDisplayUi::all(const std::vector<Light> &lights, Command command) {
    State result;
    if (lights.empty()) {
        result.note = "Band im Web koppeln";
        return result;
    }
    result.all = true;
    int on = 0;
    auto read = [&] {
        int answered = 0;
        on = 0;
        for (const Light &light : lights) {
            MeshController::Guard guard(controller_);
            LightState actual;
            if (controller_.getState(light, actual)) {
                answered++;
                on += actual.power;
            }
        }
        return answered;
    };
    int answered = read();
    bool confirmed = true;
    if (answered && command == Command::Toggle) {
        bool target = on == 0;
        for (const Light &light : lights) {
            MeshController::Guard guard(controller_);
            confirmed &= controller_.setPower(light, target);
        }
        Serial.printf("[display] all bands %s: %s\n", target ? "ON" : "OFF", confirmed ? "confirmed" : "FAILED");
        answered = read();
    }
    int total = lights.size();
    result.known = answered > 0;
    result.on = on > 0;
    if (!confirmed) result.note = "Schalten fehlgeschlagen";
    else if (!answered) result.note = "Baender nicht erreichbar";
    else {
        result.note = String(on) + " von " + String(total) + " an";
        if (answered < total) result.note += ", " + String(total - answered) + " nicht erreichbar";
    }
    return result;
}

void TDisplayUi::draw() {
    if (!screenOn()) return;
    State state;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        state = state_;
    }
    bool connected = WiFi.status() == WL_CONNECTED;
    String network = connected ? WiFi.SSID() : WiFi.softAPSSID();
    String address = connected ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
    String label = state.all ? "Alle Baender" : state.number ? "Band " + String(state.number) : "Kein Band";
    const char *power = state.known ? (state.on ? "EIN" : "AUS") : "--";
    String signature = label + power + state.note + network + address + String(connected);
    if (signature == drawn_) return;
    drawn_ = signature;
    display.fillScreen(BACKGROUND);
    auto text = [](int x, int y, int size, uint16_t color, const String &value) {
        display.setCursor(x, y);
        display.setTextSize(size);
        display.setTextColor(color);
        display.print(value);
    };
    text(10, 6, 1, MUTED, "LINKLITE");
    text(140, 6, 1, connected ? ACCENT : ST77XX_YELLOW, connected ? "WLAN verbunden" : "WLAN einrichten");
    text(10, 25, 2, ST77XX_WHITE, label);
    text(10, 48, 3, state.known && state.on ? ACCENT : ST77XX_WHITE, power);
    text(10, 79, 1, MUTED, state.note);
    text(10, 96, 1, MUTED, network.substring(0, 35));
    text(10, 108, 1, ST77XX_WHITE, address);
    display.drawFastHLine(10, 120, 220, MUTED);
    text(10, 125, 1, MUTED, "IO0: Ein/Aus   IO35: Naechstes Band");
}

void TDisplayUi::loop() {
    if (!started_) {
        started_ = true;
        if (!commands_ || xTaskCreate(workerEntry, "display", 12288, this, 1, &task_) != pdPASS) {
            std::lock_guard<std::mutex> lock(mutex_);
            state_.note = "Display-Task Fehler";
        }
    }
    uint32_t now = millis();
    const bool power = powerButton_.update(digitalRead(POWER_BUTTON) == LOW, now);
    const bool next = nextButton_.update(digitalRead(NEXT_BUTTON) == LOW, now);
    const bool wasOn = screenOn();
    const bool allowCommand = idle_.update(now, power || next);
    if (wasOn != screenOn()) {
        if (screenOn()) {
            drawn_ = "";
            draw();
            display.enableDisplay(true);
            digitalWrite(BACKLIGHT, HIGH);
            Serial.println("[display] awake (button consumed)");
        } else {
            digitalWrite(BACKLIGHT, LOW);
            display.fillScreen(ST77XX_BLACK);
            display.enableDisplay(false);
            Serial.println("[display] off after 60 s idle; gateway remains active");
        }
    }
    auto send = [this](Command command) {
        if (!commands_ || !task_ || xQueueSend(commands_, &command, 0) != pdTRUE)
            Serial.println("[display] Command queue unavailable or full");
    };
    if (allowCommand && power) send(Command::Toggle);
    if (allowCommand && next) send(Command::Next);
    if (now - lastDraw_ >= 250) { lastDraw_ = now; draw(); }
}
#endif
