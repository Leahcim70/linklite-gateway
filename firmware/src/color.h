#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

struct HslColor { uint16_t lightness = 0, hue = 0, saturation = 0; };
struct RgbColor { uint8_t r = 0, g = 0, b = 0; };

inline HslColor rgbToHsl(RgbColor rgb) {
    double r = rgb.r / 255.0, g = rgb.g / 255.0, b = rgb.b / 255.0;
    double hi = std::max(r, std::max(g, b)), lo = std::min(r, std::min(g, b));
    double d = hi - lo, l = (hi + lo) / 2, h = 0, s = 0;
    if (d > 0) {
        s = d / (1 - std::abs(2 * l - 1));
        h = hi == r ? (g - b) / d : hi == g ? (b - r) / d + 2 : (r - g) / d + 4;
        h /= 6;
        if (h < 0) h += 1;
    }
    return {uint16_t(std::lround(l * 65535)), uint16_t(std::lround(h * 65535)),
            uint16_t(std::lround(s * 65535))};
}

inline RgbColor hslToRgb(HslColor hsl) {
    double h = hsl.hue / 65535.0 * 6, s = hsl.saturation / 65535.0, l = hsl.lightness / 65535.0;
    double c = (1 - std::abs(2 * l - 1)) * s, x = c * (1 - std::abs(std::fmod(h, 2) - 1));
    double m = l - c / 2, r = 0, g = 0, b = 0;
    if (h < 1) { r = c; g = x; }
    else if (h < 2) { r = x; g = c; }
    else if (h < 3) { g = c; b = x; }
    else if (h < 4) { g = x; b = c; }
    else if (h < 5) { r = x; b = c; }
    else { r = c; b = x; }
    return {uint8_t(std::lround((r + m) * 255)), uint8_t(std::lround((g + m) * 255)),
            uint8_t(std::lround((b + m) * 255))};
}
