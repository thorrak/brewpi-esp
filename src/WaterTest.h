#pragma once

#include <ArduinoJson.h>
#include <cstdint>
#include <string>

namespace WaterTest {
// init may run before settings/device installation; never starts outputs.
void init();
// Call only from the running control loop, after startup tasks are established.
// Idempotent; permits tick() to launch short-lived background upload work.
void startBackgroundServices();
void tick();
bool active();
// Includes queued start and completed test held OFF awaiting explicit resume.
bool controlOwned();
// True while Bluetooth scanning should stay off: it shares the radio with WiFi, and
// packets held up by a scan arrive in bursts that a test has no memory for. False
// once control is resumed, because a Bluetooth probe may be needed again.
bool needsRadio();
bool requestStart(JsonVariantConst body, std::string &error);
bool requestStop(std::string &error);
bool requestResume(JsonVariantConst body, std::string &error);
void status(JsonDocument &doc);
// Scanner calls once per physical read attempt (including failed conversion/read).
// Address uses the scanner's uint64_t byte order. Does no flash or network I/O.
void onSample(uint64_t address, int16_t rawSixteenths, bool valid, uint64_t conversionStartUs, uint64_t readUs);
} // namespace WaterTest
