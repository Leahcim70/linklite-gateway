#include "../../src/color.h"
#include <cassert>
#include <cstdio>

int main() {
    auto red = rgbToHsl({255, 0, 0});
    assert(red.hue == 0 && red.saturation == 65535 && red.lightness == 32768);
    assert(rgbToHsl({0, 255, 0}).hue == 21845);
    assert(rgbToHsl({0, 0, 255}).hue == 43690);
    assert(rgbToHsl({255, 255, 255}).lightness == 65535);
    assert(rgbToHsl({0, 0, 0}).lightness == 0);
    for (int r = 0; r <= 255; r += 5)
        for (int g = 0; g <= 255; g += 5)
            for (int b = 0; b <= 255; b += 5) {
                auto roundtrip = hslToRgb(rgbToHsl({uint8_t(r), uint8_t(g), uint8_t(b)}));
                assert(roundtrip.r == r && roundtrip.g == g && roundtrip.b == b);
            }
    puts("PASS: primary colors, black/white and 140608 RGB/HSL roundtrips");
}
