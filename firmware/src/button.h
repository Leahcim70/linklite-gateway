#pragma once
#include <cstdint>

// One event per press, after the contact has been stable for 35 ms.
class DebouncedButton {
public:
    bool update(bool pressed, uint32_t now) {
        if (pressed != raw_) { raw_ = pressed; changedAt_ = now; }
        if (pressed == stable_ || uint32_t(now - changedAt_) < 35) return false;
        stable_ = pressed;
        return stable_;
    }
private:
    bool raw_ = false, stable_ = false;
    uint32_t changedAt_ = 0;
};
