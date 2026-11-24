#include "../../src/display_idle.h"
#include "../../src/button.h"
#include <cassert>
#include <cstdio>

int main() {
    for (unsigned wakeButton = 1; wakeButton <= 3; ++wakeButton) {
        DisplayIdle screen;
        DebouncedButton power, next;
        auto poll = [&](uint32_t now, unsigned held) {
            const bool p = power.update(held & 1, now);
            const bool n = next.update(held & 2, now);
            return screen.update(now, p || n) ? unsigned(p) + 2 * unsigned(n) : 0u;
        };
        screen.touch(100);
        assert(!poll(60099, 0) && screen.on());
        assert(!poll(60100, 0) && !screen.on());
        assert(!poll(65000, wakeButton));
        assert(!poll(65035, wakeButton) && screen.on());
        assert(!poll(68000, wakeButton)); // Holding the wake button cannot send a command.
        assert(!poll(68010, 0));
        assert(!poll(68045, 0));
        assert(!poll(68050, wakeButton));
        assert(poll(68085, wakeButton) == wakeButton);
        assert(!poll(128084, 0) && screen.on());
        assert(!poll(128085, 0) && !screen.on());
        assert(!poll(140000, 0) && !screen.on()); // Background polling cannot wake the screen.
    }
    DisplayIdle wrap;
    wrap.touch(UINT32_MAX - 10000);
    assert(!wrap.update(49998, false) && wrap.on());
    assert(!wrap.update(49999, false) && !wrap.on());
    assert(!wrap.update(50000, true) && wrap.on());
    puts("PASS: 60 s timeout, either/both wake buttons consumed, hold, next press, rollover");
}
