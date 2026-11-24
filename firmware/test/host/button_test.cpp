#include "../../src/button.h"
#include <cassert>
#include <cstdio>
int main() {
    DebouncedButton b;
    assert(!b.update(false, 0));
    assert(!b.update(true, 10));
    assert(!b.update(false, 15));
    assert(!b.update(true, 20));
    assert(!b.update(true, 54));
    assert(b.update(true, 55));
    assert(!b.update(true, 10000)); // holding must not repeat the power toggle
    assert(!b.update(false, 10001));
    assert(!b.update(false, 10036));
    assert(!b.update(true, 10040));
    assert(b.update(true, 10075));
    DebouncedButton wrap;
    assert(!wrap.update(true, UINT32_MAX - 20));
    assert(!wrap.update(true, 0));
    assert(wrap.update(true, 14));
    puts("PASS: button bounce, hold, release/repress, millis rollover");
}
