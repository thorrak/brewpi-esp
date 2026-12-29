#include "wireless/BTScanner.h"

#include <atomic>
#include <cassert>
#include <string>
#include <type_traits>

uint64_t native_now_us = 0;

// Sensor decoding is not under test.
void inkbird::update(int16_t, uint16_t, uint8_t, int16_t) {}
void tilt::update(TiltColor, uint16_t, uint16_t, uint8_t, int16_t) {}
TiltColor tilt::uuid_to_color_no(std::string) { return TILT_COLOR_NONE; }

// The NimBLE task writes this and the control loop reads it. A plain 64-bit
// value is two loads on the ESP32, so the loop could combine two timestamps.
static_assert(std::is_same<decltype(btScanner::last_detected_device_at), std::atomic<uint64_t>>::value,
              "the last advertisement time is shared between tasks");

static constexpr uint64_t second = 1000000;
static constexpr uint64_t threshold = 120 * second;

static void advertise() {
    // Any advertisement proves that the radio works, not only a known sensor.
    NimBLEAdvertisedDevice device;
    NimBLEDevice::getScan()->callbacks->onResult(&device);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    const std::string scenario = argv[1];
    bt_scanner.init();
    if (scenario == "nothing_heard") {
        // Silence is normal where no BLE device is in range.
        for (uint64_t hour = 0; hour < 24 * 60; ++hour) {
            native_now_us += 3600 * second;
            assert(!bt_scanner.scanning_failed());
        }
    } else if (scenario == "heard_then_silent") {
        native_now_us = 3600 * second;
        assert(!bt_scanner.scanning_failed());
        advertise();
        assert(!bt_scanner.scanning_failed());
        native_now_us += threshold;
        assert(!bt_scanner.scanning_failed());
        ++native_now_us;
        assert(bt_scanner.scanning_failed());
        // The radio came back before the loop acted on it.
        advertise();
        assert(!bt_scanner.scanning_failed());
        // An advertisement can arrive after the loop has read the clock.
        --native_now_us;
        assert(!bt_scanner.scanning_failed());
    } else if (scenario == "paused") {
        // A Chill Test keeps the scanner off for hours. That silence must not restart the board.
        NimBLEScan &radio = *NimBLEDevice::getScan();
        native_now_us = 3600 * second;
        bt_scanner.scan();
        advertise();
        assert(radio.scanning && radio.starts == 1);
        for (unsigned pass = 0; pass < 1000; ++pass) {
            native_now_us += 30 * second;
            bt_scanner.pause();
            assert(!radio.scanning && radio.stops == 1);
            assert(!bt_scanner.scanning_failed());
            if (pass == 0) advertise(); // one that was on its way when the scan stopped
        }
        assert(!bt_scanner.scanning_failed());
        native_now_us += 24 * 3600 * second;
        assert(!bt_scanner.scanning_failed());
        // Scanning starts again afterwards, and the watchdog with it.
        bt_scanner.scan();
        assert(radio.scanning && radio.starts == 2);
        advertise();
        native_now_us += threshold + 1;
        assert(bt_scanner.scanning_failed());
    } else {
        assert(scenario == "still_heard");
        for (unsigned n = 0; n < 1000; ++n) {
            native_now_us += threshold - second;
            assert(!bt_scanner.scanning_failed());
            advertise();
        }
    }
}
