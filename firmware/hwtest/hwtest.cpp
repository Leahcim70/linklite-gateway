// Hardware check for the OLED + 4 buttons (no Bluetooth, no mesh code).
// Shows each button's state on the screen and on the USB console, plus an I2C scan.
#include <Arduino.h>
#include <U8g2lib.h>
#include <Wire.h>

#ifdef OLED_SH1106
static U8G2_SH1106_128X64_NONAME_F_HW_I2C display(U8G2_R0, U8X8_PIN_NONE);
#else
static U8G2_SSD1306_128X64_NONAME_F_HW_I2C display(U8G2_R0, U8X8_PIN_NONE);
#endif

static const int PINS[4] = {BTN1_PIN, BTN2_PIN, BTN3_PIN, BTN4_PIN};
static const char *NAMES[4] = {"UP", "DOWN", "#", "*"};
static uint32_t presses[4];
static bool was[4];

void setup() {
    Serial.begin(115200);
    uint32_t t = millis();
    while (!Serial && millis() - t < 3000) delay(10);
    for (int p : PINS) pinMode(p, INPUT_PULLUP);
    Wire.begin(OLED_SDA, OLED_SCL);
    Serial.println("I2C scan:");
    int found = 0;
    for (uint8_t a = 1; a < 127; a++) {
        Wire.beginTransmission(a);
        if (Wire.endTransmission() == 0) {
            Serial.printf("  device at 0x%02X\n", a);
            found++;
        }
    }
    if (!found) Serial.println("  nothing found: check VCC/GND/SDA(GPIO8)/SCL(GPIO9)");
    display.begin();
    display.setFont(u8g2_font_6x12_tr);
}

void loop() {
    display.clearBuffer();
    display.drawStr(0, 10, "HW TEST  press buttons");
    display.drawFrame(0, 0, 128, 64);
    for (int i = 0; i < 4; i++) {
        bool down = digitalRead(PINS[i]) == LOW;
        if (down && !was[i]) {
            presses[i]++;
            Serial.printf("%s (GPIO%d) pressed, count %lu\n", NAMES[i], PINS[i], (unsigned long)presses[i]);
        }
        was[i] = down;
        char buf[32];
        snprintf(buf, sizeof buf, "%-4s GPIO%d %s n=%lu", NAMES[i], PINS[i], down ? "DOWN" : "up  ", (unsigned long)presses[i]);
        int y = 24 + i * 12;
        if (down) display.drawBox(2, y - 10, 124, 12), display.setDrawColor(0);
        display.drawStr(4, y, buf);
        display.setDrawColor(1);
    }
    display.sendBuffer();
    delay(20);
}
