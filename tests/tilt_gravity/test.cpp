#include "wireless/Tilt.h"

#include <cassert>

uint64_t native_now_us = 0;

static constexpr uint64_t second = 1000000;
static constexpr uint64_t minute = 60 * second;

int main() {
    // A Tilt that was configured but never heard has no gravity, even just after a restart.
    tilt device(NimBLEAddress(1, 0));
    assert(!device.hasRecentGravity());

    native_now_us = 10 * second;
    assert(!device.hasRecentGravity());
    device.update(TILT_COLOR_RED, 68, 1050, 0, -60);
    assert(device.hasRecentGravity());
    assert(device.getGravity() == 1050);

    // The temperature stops being used after 90 seconds. The gravity is kept for five minutes.
    native_now_us = 10 * second + 2 * minute;
    assert(!device.isConnected());
    assert(device.hasRecentGravity());
    native_now_us = 10 * second + 5 * minute;
    assert(device.hasRecentGravity());
    ++native_now_us;
    assert(!device.hasRecentGravity());

    // The firmware version a Tilt sends now and then is not a reading.
    device.update(TILT_COLOR_RED, 999, 1005, 0, -60);
    assert(!device.hasRecentGravity());

    // It comes back with the next reading, also when uptime no longer fits 32 bits.
    native_now_us = uint64_t(100) * 24 * 60 * minute;
    device.update(TILT_COLOR_RED, 68, 1012, 0, -60);
    native_now_us += 4 * minute;
    assert(device.hasRecentGravity());
    assert(device.getGravity() == 1012);
}
