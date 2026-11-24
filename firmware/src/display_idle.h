#pragma once
#include <cstdint>

class DisplayIdle {
public:
    void touch(uint32_t now) { lastActivity_ = now; }
    uint32_t idleMs(uint32_t now) const { return now - lastActivity_; }
    bool on() const { return on_; }

    // Call once per loop with both debounced press events, so waking consumes both.
    bool update(uint32_t now, bool pressed) {
        if (pressed) {
            const bool allowCommand = on_;
            on_ = true;
            touch(now);
            return allowCommand;
        }
        if (idleMs(now) >= 60000) on_ = false;
        return false;
    }
private:
    uint32_t lastActivity_ = 0;
    bool on_ = true;
};
