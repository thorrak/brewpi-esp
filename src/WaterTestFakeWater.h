#pragma once

// Bench use only: lets a Chill Test run on a board with no water to cool.
// Build with CHILL_TEST_FAKE_WATER defined; normal builds never include this.
//
//   PLATFORMIO_BUILD_FLAGS="-D CHILL_TEST_FAKE_WATER" ~/.platformio/penv/bin/pio run -e esp32_wifi_tft --target upload
//
// While a test runs, the beer probe's temperature is replaced by this model,
// which cools when the relay is on. The probe must still be connected: its read
// times and faults are real. Unplug the pump, because the test's temperature
// limits see only the model. Results upload like those of any other test.
//
// Add -D CHILL_TEST_FAKE_SPEED=14 to finish the 7.5 hours in about 35 minutes.
// Only the test's own clock runs faster; the network, web pages and memory stay
// in real time. The probe cannot be read that often, so readings are made up
// between its real ones, and stop if the real ones do.

#include <algorithm>
#include <cmath>
#include <cstdint>

#ifndef CHILL_TEST_FAKE_SPEED
#define CHILL_TEST_FAKE_SPEED 1
#endif

// The test's clock in microseconds. It never jumps or runs backwards, and runs
// at normal speed when no test is running.
class WaterTestFakeClock {
public:
  static constexpr uint64_t speed = CHILL_TEST_FAKE_SPEED;
  static constexpr uint64_t readingGapUs = 2000000;
  uint64_t at(uint64_t realUs) const {
    if (realUs < realBase)
      return testBase - std::min(testBase, realBase - realUs);
    const uint64_t real = realUs - realBase;
    // A slow loop pass must not age the last reading: a pass gets at most 8 fast
    // seconds, and any more time in it runs at normal speed.
    const uint64_t quick = fast ? std::min(real, 8000000 / speed) : 0;
    return testBase + quick * speed + (real - quick);
  }
  // Call once per loop pass.
  void pass(uint64_t realUs, bool testRunning) {
    testBase = at(realUs);
    realBase = realUs;
    fast = speed > 1 && testRunning;
  }

private:
  uint64_t realBase = 0, testBase = 0;
  bool fast = false;
};

class WaterTestFakeWater {
public:
  void start(double nowS, int16_t rawSixteenths) {
    lastS = nowS;
    waterC = rawSixteenths / 16.0;
    lineC = jacketC = 0;
  }
  // Call before each relay change, with the relay's state since the last call.
  void advance(double nowS, bool pumpOn) {
    while (lastS < nowS) {
      const double dt = std::min(1.0, nowS - lastS);
      const double toJacket = lineC / lineSeconds, toWater = jacketC / jacketSeconds;
      lineC += dt * ((pumpOn ? coolingPerPumpSecond : 0) - toJacket);
      jacketC += dt * (toJacket - toWater);
      waterC += dt * (warmingPerSecond - toWater);
      lastS += dt;
    }
  }
  int16_t raw() const { return static_cast<int16_t>(std::lround(waterC * 16)); }

private:
  // Fitted to the real recording in tests/water_test_core/recorded_trace.h.
  static constexpr double coolingPerPumpSecond = .0206, warmingPerSecond = .000044;
  static constexpr double lineSeconds = 180, jacketSeconds = 160;
  double lastS = 0, waterC = 0;
  double lineC = 0, jacketC = 0; // cooling on its way to the water
};
