#include "DeviceManager.h"
#include "DeviceNameManager.h"
#include "EepromManager.h"
#include "JsonKeys.h"
#include "NumberFormats.h"
#include "OneWireScanner.h"
#include "TempControl.h"
#include "TempSensorDisconnected.h"
#include "WaterTest.h"
#include "thorlog.h"
#include "getGuid.h"
#ifdef HAS_BLUETOOTH
#include "wireless/BTScanner.h"
#include "InkbirdTempSensor.h"
#endif
#include "tplink/TPLinkScanner.h"
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <cmath>
#include <iostream>
#include <string>

extern ValueActuator defaultActuator;
extern DisconnectedTempSensor defaultTempSensor;
static long live_objects = 0;
void* operator new(size_t size) { ++live_objects; return std::malloc(size); }
void operator delete(void* object) noexcept { if (object) --live_objects; std::free(object); }
void operator delete(void* object, size_t) noexcept { operator delete(object); }

TicksImpl ticks;
DelayImpl wait;
ValueActuator alarm_actuator;
Logger logger;
void Logger::logMessageVaArg(const char, const LOG_ID_TYPE, const char*, ...) {}
void getGuid(char* out) { out[0] = '\0'; }
bool WaterTest::controlOwned() { return false; }
std::string DeviceNameManager::getDeviceName(const char* device) { return device; }

#ifdef HAS_BLUETOOTH
btScanner bt_scanner;
std::list<inkbird> lInkbirds;
std::list<tilt> lTilts;
btScanner::btScanner() {}
inkbird* btScanner::get_inkbird(const NimBLEAddress address) {
    for (auto& device : lInkbirds) if (device.deviceAddress == address) return &device;
    return nullptr;
}
inkbird* btScanner::get_or_create_inkbird(const NimBLEAddress address) {
    if (!get_inkbird(address)) lInkbirds.emplace_back(address);
    return get_inkbird(address);
}
tilt* btScanner::get_tilt(const NimBLEAddress address) {
    for (auto& device : lTilts) if (device.deviceAddress == address) return &device;
    return nullptr;
}
tilt* btScanner::get_or_create_tilt(const NimBLEAddress address) {
    if (!get_tilt(address)) lTilts.emplace_back(address);
    return get_tilt(address);
}
bool inkbird::isConnected() { return true; }
long_temperature inkbird::getTempFixedPoint() { return intToLongTemp(20); }
bool tilt::isConnected() { return true; }
long_temperature tilt::getTempFixedPoint() { return intToLongTemp(20); }
std::string tilt::get_color_string() { return "Red"; }
#endif

static JsonDocument parse(const std::string& text) {
    JsonDocument doc;
    assert(!deserializeJson(doc, text));
    return doc;
}

// What the web page, Fermentrack and the serial link all end up calling.
static DeviceConfig update(const std::string& text) {
    return DeviceManager::updateDeviceDefinition(DeviceManager::readJsonIntoDeviceDef(parse(text)));
}

static std::string onewire(int slot, int function, const std::string& address, const std::string& extra = "") {
    return "{\"i\":" + std::to_string(slot) + ",\"c\":1,\"b\":0,\"f\":" + std::to_string(function) +
           ",\"h\":2,\"a\":\"" + address + "\"" + extra + "}";
}

static std::string file(int slot) { return "/dev" + std::to_string(slot); }

static void write_file(int slot, const std::string& text) {
    FILE* out = fs_open(file(slot).c_str(), "w");
    assert(out && fwrite(text.data(), 1, text.size(), out) == text.size());
    fclose(out);
}

static std::string read_file(int slot) {
    FILE* in = fs_open(file(slot).c_str(), "r");
    if (!in) return "";
    char text[512];
    const size_t size = fread(text, 1, sizeof(text), in);
    fclose(in);
    return std::string(text, size);
}

// Forget everything in memory, as a restart does. The calls and their order are those in setup().
static void restart() {
    for (Actuator** output : {&tempControl.cooler, &tempControl.heater, &tempControl.light, &tempControl.fan}) {
        if (*output != &defaultActuator) delete *output;
        *output = &defaultActuator;
    }
    for (TempSensor* wrapper : {tempControl.beerSensor, tempControl.fridgeSensor}) {
        if (!deviceManager.isDefaultTempSensor(&wrapper->sensor())) delete &wrapper->sensor();
        wrapper->setSensor(&defaultTempSensor);
    }
    if (!deviceManager.isDefaultTempSensor(tempControl.ambientSensor)) delete tempControl.ambientSensor;
    tempControl.ambientSensor = &defaultTempSensor;
    eepromManager = EepromManager();
    tempControl.cc.setDefaults();
    DeviceManager::preloadActuatorPins();
    tempControl.init();
    eepromManager.applySettings();
}

static void erase() {
    ESPEepromAccess::zapData();
    ow_scanner.devices.clear();
    tp_link_scanner.lTPLinkPlugs.clear();
#ifdef HAS_BLUETOOTH
    lInkbirds.clear();
    lTilts.clear();
#endif
    extendedSettings.setDefaults();
    restart();
}

static const std::string probe = "28FF93A7A4150307";

static void parses_only_whole_addresses() {
    struct { uint8_t data[8]; uint8_t after[24]; } out;
    auto parsed = [&](const std::string& text) {
        std::memset(&out, 0xEE, sizeof(out));
        const std::string exact = text;  // No spare bytes, so reading past the end is caught.
        const bool ok = parseBytes(out.data, exact.c_str(), 8);
        for (uint8_t byte : out.after) assert(byte == 0xEE);
        if (!ok) for (uint8_t byte : out.data) assert(byte == 0xEE);
        return ok;
    };
    auto printed = [&] { char text[17]; printBytes(out.data, 8, text); return std::string(text); };

    assert(parsed(probe) && printed() == probe);
    assert(parsed("28ff93a7a4150307") && printed() == probe);
    assert(parsed("28fF93a7A4150307") && printed() == probe);
    assert(parsed("0000000000000000") && printed() == "0000000000000000");
    for (const char* bad : {"", "2", "28FF93A7A415030", "28FF93A7A4150", "28FF93A7A41503070", "28FF93A7A415030700",
                            "28FF93A7A415030G", "28FF93A7A41503 7", "28:FF:93:A7:A4:1", "-8FF93A7A4150307",
                            "28FF93A7@4150307", "28FF93A7`4150307"})
        assert(!parsed(bad));
    assert(!parsed(std::string(2000, 'A')));
}

static void rejects_device_updates_with_a_bad_address() {
    erase();
    ow_scanner.devices.push_back({bytesToAddress((const uint8_t*)"\x28\xFF\x93\xA7\xA4\x15\x03\x07")});
    update(onewire(2, DEVICE_CHAMBER_TEMP, probe));
    assert(tempControl.fridgeSensor->isConnected());
    const std::string saved = read_file(2);
    assert(saved.find(probe) != std::string::npos);

    for (const std::string& bad : {std::string("28FF93A7A415030"), std::string("28FF"), std::string("nonsense"),
                                   std::string(), probe + "00", std::string(2000, 'A')}) {
        update(onewire(2, DEVICE_CHAMBER_TEMP, bad));
        update(onewire(3, DEVICE_CHAMBER_ROOM_TEMP, bad));
        assert(tempControl.fridgeSensor->isConnected());
        assert(deviceManager.isDefaultTempSensor(tempControl.ambientSensor));
        assert(read_file(2) == saved && eepromManager.fetchDevice(3).deviceFunction == DEVICE_NONE);
    }
    // Some clients send lower case.
    update(onewire(2, DEVICE_CHAMBER_TEMP, "28ff93a7a4150307"));
    assert(tempControl.fridgeSensor->isConnected());
    assert(read_file(2).find(probe) != std::string::npos);
}

static void rejects_device_updates_with_a_bad_calibration() {
    erase();
    update(onewire(2, DEVICE_CHAMBER_TEMP, probe, R"(,"j":"-1.5")"));
    assert(eepromManager.fetchDevice(2).hw.calibration == -24);
    for (const char* bad : {"None", "nan", "inf", "1,5", "1.5 C", "-", " "})
        update(onewire(2, DEVICE_CHAMBER_TEMP, probe, std::string(R"(,"j":")") + bad + "\""));
    assert(eepromManager.fetchDevice(2).hw.calibration == -24);
    // The controller pads this text with spaces when it reports it. Some clients send no text at all for no offset.
    update(onewire(2, DEVICE_CHAMBER_TEMP, probe, R"(,"j":" 0.500")"));
    assert(eepromManager.fetchDevice(2).hw.calibration == 8);
    update(onewire(2, DEVICE_CHAMBER_TEMP, probe, R"(,"j":"")"));
    assert(eepromManager.fetchDevice(2).hw.calibration == 0);
}

// Only the slot matters for removing a device.
static void removes_devices_whatever_else_is_sent() {
    for (const std::string& rest : {std::string(R"("a":"")"), std::string(R"("a":"nonsense")"),
                                    R"("a":")" + probe + R"(","j":"None")"}) {
        erase();
        update(onewire(2, DEVICE_CHAMBER_TEMP, probe));
        assert(eepromManager.fetchDevice(2).deviceFunction == DEVICE_CHAMBER_TEMP);
        update(R"({"i":2,"c":0,"b":0,"f":0,"h":2,)" + rest + "}");
        assert(eepromManager.fetchDevice(2).deviceFunction == DEVICE_NONE);
        assert(!tempControl.fridgeSensor->isConnected());
    }
}

static void accepts_the_addresses_other_hardware_sends() {
    erase();
    // Pins have no address, but a client may send an empty or all-zero one.
    update(R"({"i":0,"c":1,"b":0,"f":3,"h":1,"p":26,"x":true,"a":""})");
    assert(eepromManager.fetchDevice(0).deviceFunction == DEVICE_CHAMBER_COOL);
    update(R"({"i":1,"c":1,"b":0,"f":2,"h":1,"p":25,"x":true,"a":"0000000000000000"})");
    assert(eepromManager.fetchDevice(1).deviceFunction == DEVICE_CHAMBER_HEAT);
    update(R"({"i":4,"c":1,"b":0,"f":3,"h":7,"a":"68:FF:7B:A0:3D:03","n":""})");
    assert(std::string(eepromManager.fetchDevice(4).hw.tplink_mac) == "68:FF:7B:A0:3D:03");
#ifdef HAS_BLUETOOTH
    update(R"({"i":2,"c":1,"b":0,"f":5,"h":5,"a":"49:42:06:00:05:08","j":"0.000"})");
    assert(eepromManager.fetchDevice(2).hw.btAddress.toString() == "49:42:06:00:05:08");
    update(R"({"i":3,"c":1,"b":1,"f":9,"h":6,"a":"df:02:b9:9d:38:25","j":"0.000"})");
    assert(eepromManager.fetchDevice(3).hw.btAddress.toString() == "df:02:b9:9d:38:25");
#endif
}

static void ignores_saved_devices_with_a_bad_address() {
    erase();
    const std::string damaged = R"({"c":1,"b":0,"f":5,"h":2,"p":13,"x":false,"d":false,"a":"28FF93A7A41503070707","j":"0.000"})";
    write_file(0, damaged);
    write_file(1, R"({"c":1,"b":0,"f":6,"h":2,"p":)" + std::to_string(oneWirePin) + R"(,"x":false,"d":false,"a":"28FF93A7A4150307","j":"0.000"})");
    write_file(2, R"({"c":1,"b":0,"f":5,"h":2,"p":)" + std::to_string(oneWirePin) + R"(,"x":false,"d":false,"a":[40,255,147,167,164,21,3,7],"j":"0.000"})");
    write_file(3, R"({"c":1,"b":0,"f":3,"h":1,"p":26,"x":true,"d":false,"r":"Cool"})");
    restart();
    assert(eepromManager.fetchDevice(0).deviceFunction == DEVICE_NONE);
    assert(eepromManager.fetchDevice(0).deviceHardware == DEVICE_HARDWARE_NONE);
    assert(read_file(0) == damaged);
    for (int slot : {1, 2}) {
        char text[17];
        printBytes(eepromManager.fetchDevice(slot).hw.address, 8, text);
        assert(text == probe);
    }
    assert(eepromManager.fetchDevice(3).deviceFunction == DEVICE_CHAMBER_COOL);
}

// ---- Replacing devices while the controller is running ----

static const std::string fridge_probe = "2811111111111101", beer_probe = "2822222222222202";
static const std::string cooler_on_pin = R"({"i":0,"c":1,"b":0,"f":3,"h":1,"p":26,"x":true})";
static const std::string heater_on_pin = R"({"i":1,"c":1,"b":0,"f":2,"h":1,"p":25,"x":true})";
static const std::string no_device_in_slot_0 = R"({"i":0,"c":0,"b":0,"f":0,"h":1,"p":26,"x":true})";

static onewire_device_record& connect_probe(const std::string& address, double celsius) {
    uint8_t bytes[8];
    assert(parseBytes(bytes, address.c_str(), 8));
    ow_scanner.devices.push_back({bytesToAddress(bytes), true, celsius});
    return ow_scanner.devices.back();
}

static bool relay_on(int pin) { return Host::levels[pin] == 0; }  // The relays here are inverted.

static unsigned relay_writes(int pin, bool on) {
    unsigned count = 0;
    for (const auto& write : Host::pin_writes) count += write.pin == pin && (write.level == 0) == on;
    return count;
}

// One pass of the control part of brewpiLoop().
static void run(int seconds) {
    while (seconds-- > 0) {
        Host::now_us += 1000000;
        tempControl.updateTemperatures();
        tempControl.detectPeaks();
        tempControl.updatePID();
        tempControl.updateState();
        tempControl.updateOutputs();
    }
}

static int seconds_until(bool (*done)(), int limit = 3000) {
    for (int seconds = 0; seconds < limit; ++seconds) {
        if (done()) return seconds;
        run(1);
    }
    assert(!"never happened");
    return -1;
}
static bool cooling() { return tempControl.stateIsCooling(); }
static bool heating() { return tempControl.stateIsHeating(); }

// A chamber held at a fixed temperature, which keeps the cooler or heater running.
static void start_chamber(double fridge, bool cool = true) {
    erase();
    connect_probe(fridge_probe, fridge);
    connect_probe(beer_probe, fridge);
    update(cooler_on_pin);
    update(heater_on_pin);
    update(onewire(2, DEVICE_CHAMBER_TEMP, fridge_probe));
    update(onewire(3, DEVICE_BEER_TEMP, beer_probe));
    tempControl.setMode(Modes::fridgeConstant);
    tempControl.cs.fridgeSetting = intToTemp(12);
    seconds_until(cool ? cooling : heating);
    run(5);
    Host::pin_writes.clear();
}

// Fermentrack sends every device again after any one of them is edited.
static void resend_everything() {
    update(cooler_on_pin);
    update(heater_on_pin);
    update(onewire(2, DEVICE_CHAMBER_TEMP, fridge_probe, R"(,"j":0.0)"));
    update(onewire(3, DEVICE_BEER_TEMP, beer_probe, R"(,"j":"0.000")"));
}

static void unchanged_devices_are_left_running() {
    start_chamber(20);
    const Actuator* cooler = tempControl.cooler;
    const BasicTempSensor* fridge = &tempControl.fridgeSensor->sensor();
    const std::string files[] = {read_file(0), read_file(1), read_file(2), read_file(3)};
    resend_everything();
    run(1);
    resend_everything();
    assert(relay_on(26) && cooling() && relay_writes(26, false) == 0);
    assert(tempControl.cooler == cooler && &tempControl.fridgeSensor->sensor() == fridge);
    for (int slot = 0; slot < 4; ++slot) assert(read_file(slot) == files[slot]);

    start_chamber(4, false);
    resend_everything();
    run(1);
    assert(relay_on(25) && heating() && relay_writes(25, false) == 0);
}

static void unchanged_plug_is_left_running() {
    const std::string plug = R"({"i":4,"c":1,"b":0,"f":3,"h":7,"a":"68:FF:7B:A0:3D:03","n":"01"})";
    start_chamber(20);
    tp_link_scanner.lTPLinkPlugs.push_back({"68:FF:7B:A0:3D:03", "01", "Fridge"});
    tp_link_scanner.lTPLinkPlugs.push_back({"68:FF:7B:A0:3D:03", "02", "Other outlet"});
    TPLinkPlug& first = tp_link_scanner.lTPLinkPlugs.front();
    TPLinkPlug& second = tp_link_scanner.lTPLinkPlugs.back();
    update(plug);
    seconds_until(cooling);
    run(5);
    assert(first.last_read_on && first.switched_on == 1);
    update(plug);
    run(5);
    assert(cooling() && first.last_read_on && first.switched_on == 1 && first.switched_off == 0);

    // The other outlet of the same strip is different hardware.
    update(R"({"i":5,"c":1,"b":0,"f":3,"h":7,"a":"68:FF:7B:A0:3D:03","n":"02"})");
    assert(!first.last_read_on && tempControl.getState() == IDLE);
    run(5);
    assert(!second.last_read_on);
}

// The new relay must wait as long as the old one would have. That it is another relay does not matter:
// usually it is the same compressor on a different wire.
static void moved_cooler_waits_for_the_minimum_off_time() {
    const std::string changed[] = {
        R"({"i":4,"c":1,"b":0,"f":3,"h":1,"p":27,"x":true})",   // Another pin, which needs another slot
        R"({"i":0,"c":1,"b":0,"f":3,"h":1,"p":26,"x":false})",  // The other polarity
    };
    for (const std::string& definition : changed) {
        start_chamber(20);
        assert(relay_on(26));
        const temperature estimator = tempControl.cs.coolEstimator;
        update(definition);  // No control pass happens between removing the old relay and adding the new one.
        assert(tempControl.getState() == IDLE && !tempControl.cooler->isActive());
        assert(tempControl.timeSinceCooling() == 0);
        const int waited = seconds_until(cooling);
        assert(waited >= minTimes.MIN_COOL_OFF_TIME_FRIDGE_CONSTANT && waited <= minTimes.MIN_COOL_OFF_TIME_FRIDGE_CONSTANT + 2);
        assert(tempControl.cooler->isActive());
        assert(tempControl.cs.coolEstimator == estimator);  // Nothing is learned from a cycle that was cut short.
    }
}

// The controller last recorded the time while it was cooling, which can be a while ago if something held up the loop.
static void off_time_starts_when_the_output_is_removed() {
    start_chamber(20);
    Host::now_us += 40 * 1000000;
    update(R"({"i":4,"c":1,"b":0,"f":3,"h":1,"p":27,"x":true})");
    assert(seconds_until(cooling) >= minTimes.MIN_COOL_OFF_TIME_FRIDGE_CONSTANT);

    start_chamber(4, false);
    Host::now_us += 40 * 1000000;
    update(R"({"i":4,"c":1,"b":0,"f":2,"h":1,"p":27,"x":true})");
    assert(seconds_until(heating) >= minTimes.MIN_HEAT_OFF_TIME);

    // In test mode the outputs are switched by hand, whatever the state says.
    start_chamber(20);
    tempControl.setMode(Modes::test);
    run(2000);
    assert(!cooling() && tempControl.timeSinceCooling() > minTimes.MIN_COOL_OFF_TIME_FRIDGE_CONSTANT);
    tempControl.cooler->setActive(true);
    update(R"({"i":4,"c":1,"b":0,"f":3,"h":1,"p":27,"x":true})");
    tempControl.setMode(Modes::fridgeConstant);
    tempControl.cs.fridgeSetting = intToTemp(12);
    assert(seconds_until(cooling) >= minTimes.MIN_COOL_OFF_TIME_FRIDGE_CONSTANT);
}

static void removed_cooler_is_still_protected_when_added_again() {
    start_chamber(20);
    update(no_device_in_slot_0);
    assert(tempControl.getState() == IDLE && !relay_on(26));
    run(10);
    update(cooler_on_pin);
    const int waited = 10 + seconds_until(cooling);
    assert(waited >= minTimes.MIN_COOL_OFF_TIME_FRIDGE_CONSTANT);
}

static void moved_heater_waits_for_the_minimum_off_time() {
    start_chamber(4, false);
    update(R"({"i":4,"c":1,"b":0,"f":2,"h":1,"p":27,"x":true})");
    assert(tempControl.getState() == IDLE && !relay_on(25));
    assert(seconds_until(heating) >= minTimes.MIN_HEAT_OFF_TIME);

    // The light does the heating when that option is on.
    start_chamber(4, false);
    tempControl.cc.lightAsHeater = 1;
    update(R"({"i":5,"c":1,"b":0,"f":4,"h":1,"p":27,"x":true})");
    run(2);
    assert(relay_on(27) && heating());
    update(R"({"i":6,"c":1,"b":0,"f":4,"h":1,"p":14,"x":true})");
    assert(tempControl.getState() == IDLE && !relay_on(27));
    assert(seconds_until(heating) >= minTimes.MIN_HEAT_OFF_TIME);
}

static void replacing_an_idle_output_does_not_stop_the_other() {
    start_chamber(20);
    update(R"({"i":4,"c":1,"b":0,"f":2,"h":1,"p":27,"x":true})");
    run(1);
    assert(cooling() && relay_on(26) && relay_writes(26, false) == 0);
}

static void glycol_pump_is_protected_too() {
    erase();
    extendedSettings.glycol = true;
    minTimes.setDefaults();
    connect_probe(beer_probe, 20);
    update(cooler_on_pin);
    update(onewire(3, DEVICE_BEER_TEMP, beer_probe));
    tempControl.setMode(Modes::beerConstant);
    tempControl.cs.beerSetting = intToTemp(12);
    seconds_until(cooling);
    Host::pin_writes.clear();
    update(cooler_on_pin);
    assert(cooling() && relay_on(26) && relay_writes(26, false) == 0);

    update(R"({"i":4,"c":1,"b":0,"f":3,"h":1,"p":27,"x":true})");
    assert(tempControl.getState() == IDLE && !relay_on(26) && !relay_on(27));
    assert(tempControl.timeSinceCooling() == 0);
    const int moved = seconds_until(cooling);
    // The same wait as after any other interruption, such as a mode change.
    tempControl.setMode(Modes::beerConstant, true);
    assert(!relay_on(27));
    assert(moved > 1 && moved == seconds_until(cooling));
}

static void unchanged_wireless_sensors_are_kept() {
#ifdef HAS_BLUETOOTH
    const std::string inkbird = R"({"i":5,"c":1,"b":0,"f":5,"h":5,"a":"49:42:06:00:05:08","j":)";
    const std::string red_tilt = R"({"i":6,"c":1,"b":1,"f":9,"h":6,"a":"df:02:b9:9d:38:25","j":)";
    start_chamber(20);
    update(inkbird + "0}");
    update(red_tilt + "0}");
    const BasicTempSensor* fridge = &tempControl.fridgeSensor->sensor();
    const BasicTempSensor* beer = &tempControl.beerSensor->sensor();
    update(inkbird + "0}");
    update(red_tilt + "0}");
    assert(&tempControl.fridgeSensor->sensor() == fridge && &tempControl.beerSensor->sensor() == beer);
    assert(extendedSettings.tiltGravSensor == NimBLEAddress("df:02:b9:9d:38:25", 1));

    update(inkbird + "1.0}");
    update(red_tilt + "-1.0}");
    assert(tempControl.fridgeSensor->readRawCached() == intToTemp(21));
    assert(tempControl.beerSensor->readRawCached() == intToTemp(19));
    // A Tilt and an Inkbird are different hardware, and so is another Inkbird.
    update(R"({"i":7,"c":1,"b":0,"f":5,"h":5,"a":"49:42:06:00:05:09","j":1.0})");
    assert(static_cast<InkbirdTempSensor&>(tempControl.fridgeSensor->sensor()).btAddress.toString() == "49:42:06:00:05:09");
#endif
}

static void calibration_changes_apply_without_stopping_the_cooler() {
    start_chamber(20);
    update(onewire(2, DEVICE_CHAMBER_TEMP, fridge_probe, R"(,"j":1.5)"));
    assert(tempControl.fridgeSensor->readRawCached() == intToTemp(20) + 768);
    assert(tempControl.fridgeSensor->readFastFiltered() == intToTemp(20) + 768);
    run(1);
    assert(cooling() && relay_on(26) && relay_writes(26, false) == 0);
    assert(eepromManager.fetchDevice(2).hw.calibration == 24);
    restart();
    assert(eepromManager.fetchDevice(2).hw.calibration == 24);
    assert(tempControl.fridgeSensor->sensor().read() == intToTemp(20) + 768);

    const long before = live_objects;
    for (int offset : {1, 2, 3}) update(onewire(2, DEVICE_CHAMBER_TEMP, fridge_probe, ",\"j\":" + std::to_string(offset)));
    assert(live_objects == before);  // The old sensor is gone.

    // The same calibration on another probe is a different device.
    update(onewire(5, DEVICE_CHAMBER_TEMP, beer_probe, R"(,"j":3)"));
    ow_scanner.devices.back().celsius = 5;
    assert(tempControl.fridgeSensor->sensor().read() == intToTemp(8));

    // The room sensor is not wrapped in filters like the other two.
    update(onewire(4, DEVICE_CHAMBER_ROOM_TEMP, probe));
    connect_probe(probe, 10);
    update(onewire(4, DEVICE_CHAMBER_ROOM_TEMP, probe, R"(,"j":-2)"));
    assert(tempControl.ambientSensor->read() == intToTemp(8));
}

static void same_device_can_move_to_a_free_slot() {
    start_chamber(20);
    update(R"({"i":7,"c":1,"b":0,"f":3,"h":1,"p":26,"x":true})");
    run(1);
    assert(cooling() && relay_on(26) && relay_writes(26, false) == 0);
    assert(eepromManager.fetchDevice(0).deviceFunction == DEVICE_NONE);
    restart();
    assert(eepromManager.fetchDevice(0).deviceFunction == DEVICE_NONE);
    assert(eepromManager.fetchDevice(7).deviceFunction == DEVICE_CHAMBER_COOL);

    // It cannot take the slot of a device that does another job.
    start_chamber(20);
    const Actuator* heater = tempControl.heater;
    update(R"({"i":1,"c":1,"b":0,"f":3,"h":1,"p":26,"x":true})");
    run(1);
    assert(cooling() && relay_on(26) && relay_writes(26, false) == 0);
    assert(tempControl.heater == heater);
    restart();
    assert(eepromManager.fetchDevice(0).deviceFunction == DEVICE_CHAMBER_COOL);
    assert(eepromManager.fetchDevice(1).deviceFunction == DEVICE_CHAMBER_HEAT);
}

// A slot keeps the calibration of its last sensor in memory until it is saved, which must not matter to a relay.
static void relay_in_a_slot_that_held_a_sensor() {
    start_chamber(20);
    update(onewire(5, DEVICE_CHAMBER_ROOM_TEMP, probe, R"(,"j":2)"));
    update(onewire(5, DEVICE_NONE, probe));
    const std::string cooler_in_slot_5 = R"({"i":5,"c":1,"b":0,"f":3,"h":1,"p":27,"x":true})";
    update(cooler_in_slot_5);
    const Actuator* cooler = tempControl.cooler;
    update(cooler_in_slot_5);
    assert(tempControl.cooler == cooler && !tempControl.cooler->isActive());
}

// After a failed save, the saved device is not the one in use.
static void compares_with_the_device_in_use() {
    start_chamber(20);
    const std::string on_27 = R"({"i":4,"c":1,"b":0,"f":3,"h":1,"p":27,"x":true})";
    assert(mkdir("./settings.tmp", 0700) == 0);  // Stops every save.
    update(on_27);
    assert(rmdir("./settings.tmp") == 0);
    seconds_until(cooling);
    run(2);
    assert(relay_on(27) && !relay_on(26));
    Host::pin_writes.clear();
    update(on_27);  // Trying again saves it, and has no reason to stop the cooler.
    run(1);
    assert(cooling() && relay_on(27) && relay_writes(27, false) == 0);
    assert(read_file(4).find("\"p\":27") != std::string::npos);

    assert(mkdir("./settings.tmp", 0700) == 0);
    update(cooler_on_pin);
    assert(rmdir("./settings.tmp") == 0);
    update(on_27);  // The file still says 27, but 26 is in use.
    assert(!relay_on(26));
    seconds_until(cooling);
    run(2);
    assert(relay_on(27) && !relay_on(26));
}

// ---- Slots that are in use ----

static const std::string in_each_slot[] = {
    cooler_on_pin,
    onewire(0, DEVICE_CHAMBER_TEMP, fridge_probe),
    R"({"i":0,"c":1,"b":0,"f":3,"h":7,"a":"68:FF:7B:A0:3D:03","n":"01"})",
#ifdef HAS_BLUETOOTH
    R"({"i":0,"c":1,"b":0,"f":5,"h":5,"a":"49:42:06:00:05:08"})",
    R"({"i":0,"c":1,"b":1,"f":9,"h":6,"a":"df:02:b9:9d:38:25"})",
#endif
};
static const std::string other_hardware[] = {
    R"({"i":0,"c":1,"b":0,"f":3,"h":1,"p":27,"x":true})",
    R"({"i":0,"c":1,"b":0,"f":2,"h":1,"p":27,"x":true})",
    onewire(0, DEVICE_CHAMBER_TEMP, beer_probe),
    onewire(0, DEVICE_CHAMBER_ROOM_TEMP, beer_probe),
    R"({"i":0,"c":1,"b":0,"f":3,"h":7,"a":"68:FF:7B:A0:3D:03","n":"02"})",
    R"({"i":0,"c":1,"b":0,"f":3,"h":7,"a":"68:FF:7B:A0:3D:04","n":"01"})",
#ifdef HAS_BLUETOOTH
    R"({"i":0,"c":1,"b":0,"f":5,"h":5,"a":"49:42:06:00:05:09"})",
    R"({"i":0,"c":1,"b":1,"f":9,"h":6,"a":"df:02:b9:9d:38:26"})",
    // The same address, but another kind of sensor
    R"({"i":0,"c":1,"b":0,"f":5,"h":6,"a":"49:42:06:00:05:08"})",
#endif
};

static const void* running(int function) {
    switch (function) {
        case DEVICE_CHAMBER_COOL: return tempControl.cooler;
        case DEVICE_CHAMBER_HEAT: return tempControl.heater;
        case DEVICE_CHAMBER_TEMP: return &tempControl.fridgeSensor->sensor();
        case DEVICE_BEER_TEMP: return &tempControl.beerSensor->sensor();
        default: return tempControl.ambientSensor;
    }
}

static void keeps_the_device_in_a_slot_that_is_in_use() {
    for (const std::string& installed : in_each_slot) {
        erase();
        update(installed);
        const std::string saved = read_file(0);
        const int functions[] = {DEVICE_CHAMBER_COOL, DEVICE_CHAMBER_HEAT, DEVICE_CHAMBER_TEMP, DEVICE_BEER_TEMP, DEVICE_CHAMBER_ROOM_TEMP};
        std::vector<const void*> before;
        for (int function : functions) before.push_back(running(function));
        const DeviceFunction job = eepromManager.fetchDevice(0).deviceFunction;
        assert(job != DEVICE_NONE);
#ifdef HAS_BLUETOOTH
        const NimBLEAddress gravity = extendedSettings.tiltGravSensor;
#endif

        for (const std::string& definition : other_hardware) {
            Log.warnings = 0;
            const DeviceConfig kept = update(definition);
            assert(Log.warnings == 1);
            assert(kept.deviceFunction == job && kept.deviceHardware == eepromManager.fetchDevice(0).deviceHardware);
            assert(read_file(0) == saved);
            for (size_t i = 0; i < before.size(); ++i) assert(running(functions[i]) == before[i]);
#ifdef HAS_BLUETOOTH
            assert(extendedSettings.tiltGravSensor == gravity);
#endif
        }

        // The slot is free again once the device is removed.
        update(R"({"i":0,"c":0,"b":0,"f":0,"h":2,"a":"nonsense"})");
        Log.warnings = 0;
        for (const std::string& definition : other_hardware) {
            update(definition);
            assert(eepromManager.fetchDevice(0).deviceFunction != DEVICE_NONE && Log.warnings == 0);
            update(R"({"i":0,"c":0,"b":0,"f":0})");
            assert(eepromManager.fetchDevice(0).deviceFunction == DEVICE_NONE);
        }
    }
}

static void refused_device_does_not_stop_the_cooler() {
    start_chamber(20);
    for (const std::string& definition : other_hardware) update(definition);
    run(1);
    assert(cooling() && relay_on(26) && relay_writes(26, false) == 0);
}

static void device_can_be_changed_in_its_own_slot() {
    start_chamber(20);
    Log.warnings = 0;
    update(onewire(2, DEVICE_CHAMBER_ROOM_TEMP, fridge_probe, R"(,"j":1.0)"));
    assert(eepromManager.fetchDevice(2).deviceFunction == DEVICE_CHAMBER_ROOM_TEMP && eepromManager.fetchDevice(2).hw.calibration == 16);
    assert(tempControl.ambientSensor->isConnected() && !tempControl.fridgeSensor->isConnected());
    update(R"({"i":2,"c":1,"b":1,"f":9,"h":2,"a":")" + fridge_probe + "\"}");  // Takes the job of the probe in slot 3
    assert(eepromManager.fetchDevice(2).beer == 1 && eepromManager.fetchDevice(3).deviceFunction == DEVICE_NONE);
    update(R"({"i":1,"c":1,"b":0,"f":2,"h":1,"p":25,"x":false})");
    assert(!eepromManager.fetchDevice(1).hw.invert);
    update(R"({"i":1,"c":1,"b":0,"f":4,"h":1,"p":25,"x":false})");
    assert(eepromManager.fetchDevice(1).deviceFunction == DEVICE_CHAMBER_LIGHT && tempControl.heater == &defaultActuator);

    // Without an address the slot keeps the one it has.
    update(R"({"i":2,"c":1,"b":0,"f":5,"h":2,"j":2.0})");
    assert(tempControl.fridgeSensor->isConnected() && eepromManager.fetchDevice(2).hw.calibration == 32);
    assert(read_file(2).find(fridge_probe) != std::string::npos);
    assert(Log.warnings == 0);

    // A slot that is free again has none to keep.
    update(onewire(2, DEVICE_NONE, fridge_probe));
    update(R"({"i":2,"c":1,"b":0,"f":5,"h":2})");
    assert(read_file(2).find("\"a\":\"0000000000000000\"") != std::string::npos);
}

// A failed probe or relay is replaced by giving its job to another one.
static void new_device_in_a_free_slot_takes_over_the_function() {
    start_chamber(20);
    connect_probe(probe, 15);
    Log.warnings = 0;
    update(onewire(5, DEVICE_CHAMBER_TEMP, probe));
    update(R"({"i":6,"c":1,"b":0,"f":2,"h":1,"p":27,"x":true})");
    assert(eepromManager.fetchDevice(2).deviceFunction == DEVICE_NONE && eepromManager.fetchDevice(1).deviceFunction == DEVICE_NONE);
    assert(tempControl.fridgeSensor->sensor().read() == intToTemp(15));
    assert(cooling() && relay_on(26) && Log.warnings == 0);
}

// ---- Calibration ----

// Calibration as the web page and Fermentrack see it.
static std::string shown_calibration(int slot) {
    DeviceConfig device = eepromManager.fetchDevice(slot);
    JsonDocument doc;
    device.toJson(doc);
    assert(doc["cal16"].isNull());  // The stored form is for the file only, not for clients.
    return doc[DeviceDefinitionKeys::calibrateadjust].as<std::string>();
}

static int stored_calibration(int slot) { return eepromManager.fetchDevice(slot).hw.calibration; }

static void set_unit(char unit) {
    tempControl.cc.tempFormat = unit;
    tempControl.storeConstants();
}

static void every_calibration_survives_a_restart(char unit) {
    erase();
    set_unit(unit);
    update(onewire(2, DEVICE_CHAMBER_TEMP, fridge_probe));
    update(onewire(3, DEVICE_CHAMBER_ROOM_TEMP, beer_probe));
    connect_probe(fridge_probe, 20);
    for (int value = -128; value <= 127; ++value) {
        DeviceConfig device = eepromManager.fetchDevice(2);
        device.hw.calibration = value;
        eepromManager.storeDevice(device, 2);
        assert(stored_calibration(2) == value);
        const std::string shown = shown_calibration(2);
        const double exact = value / 16.0 * (unit == 'F' ? 1.8 : 1);
        assert(std::fabs(std::stod(shown) - exact) <= 0.00051);

        restart();
        assert(tempControl.cc.tempFormat == unit);
        assert(stored_calibration(2) == value && shown_calibration(2) == shown);
        assert(tempControl.fridgeSensor->sensor().read() == intToTemp(20) + value * 32);

        // A client may send back what it was shown, as text or as a number.
        update(onewire(3, DEVICE_CHAMBER_ROOM_TEMP, beer_probe, ",\"j\":\"" + shown + "\""));
        assert(stored_calibration(3) == value);
        update(onewire(3, DEVICE_CHAMBER_ROOM_TEMP, beer_probe, ",\"j\":" + shown));
        assert(stored_calibration(3) == value);
    }
}

static void entered_calibration_is_rounded_to_the_nearest_step(char unit) {
    erase();
    set_unit(unit);
    const double per_step = (unit == 'F' ? 1.8 : 1) / 16;
    for (int hundredths = -2000; hundredths <= 2000; ++hundredths) {
        const double entered = hundredths / 100.0;
        const std::string text = std::to_string(entered);
        const double applied = [&] {
            const auto device = DeviceManager::readJsonIntoDeviceDef(parse(onewire(2, 5, probe, ",\"j\":" + text)));
            const auto same = DeviceManager::readJsonIntoDeviceDef(parse(onewire(2, 5, probe, ",\"j\":\"" + text + "\"")));
            assert(device.calibrationAdjust == same.calibrationAdjust);
            return device.calibrationAdjust * per_step;
        }();
        // Out of range values stop at the limit instead of changing sign.
        const double possible = std::min(std::max(entered, -128 * per_step), 127 * per_step);
        assert(std::fabs(applied - possible) <= per_step / 2 + 1e-9);
    }
    for (const char* text : {"\"\"", "null"}) {
        const auto device = DeviceManager::readJsonIntoDeviceDef(parse(onewire(2, 5, probe, std::string(",\"j\":") + text)));
        assert(device.id == 2 && device.calibrationAdjust == 0);
    }
    // Text that is not a number refuses the whole update.
    for (const char* text : {"\"abc\"", "\"nan\"", "\"-inf\""})
        assert(DeviceManager::readJsonIntoDeviceDef(parse(onewire(2, 5, probe, std::string(",\"j\":") + text))).id == -1);
    assert(DeviceManager::readJsonIntoDeviceDef(parse(onewire(2, 5, probe, ",\"j\":1e300"))).calibrationAdjust == 127);
    assert(DeviceManager::readJsonIntoDeviceDef(parse(onewire(2, 5, probe, ",\"j\":\"-1e300\""))).calibrationAdjust == -128);
}

static void calibration_does_not_drift() {
    erase();
    connect_probe(fridge_probe, 20);
    set_unit('F');
    update(onewire(2, DEVICE_CHAMBER_TEMP, fridge_probe, R"(,"j":1.0)"));
    assert(stored_calibration(2) == 9 && shown_calibration(2) == "1.012");
    for (int i = 0; i < 5; ++i) {
        update(onewire(2, DEVICE_CHAMBER_TEMP, fridge_probe, ",\"j\":\"" + shown_calibration(2) + "\""));
        restart();
        assert(stored_calibration(2) == 9 && shown_calibration(2) == "1.012");
    }
    set_unit('C');
    assert(shown_calibration(2) == "0.562");
    restart();
    assert(stored_calibration(2) == 9);
#ifdef HAS_BLUETOOTH
    set_unit('F');
    update(R"({"i":3,"c":1,"b":1,"f":9,"h":6,"a":"df:02:b9:9d:38:25","j":-3.0})");
    update(R"({"i":4,"c":1,"b":0,"f":5,"h":5,"a":"49:42:06:00:05:08","j":3.0})");
    restart();
    assert(stored_calibration(3) == -27 && stored_calibration(4) == 27);
#endif
}

// Files from before the raw value was saved hold only text in the display unit, and the unit is not known when they are
// read. How they are read is unchanged, and they stay as they are until the device is changed.
static void older_files_are_read_as_before() {
    // These were read from the files by the firmware before this change.
    const struct { const char* text; int calibration; } saved[] = {
        {"0.898", 14}, {"2.924", 46}, {"-3.037", -49}, {"1.000", 16}, {"0.000", 0}, {"-0.063", -1}, {"7.938", 127}, {"-14.400", 25},
    };
    for (const auto& device : saved) {
        for (char unit : {'C', 'F'}) {
            erase();
            connect_probe(fridge_probe, 20);
            set_unit(unit);
            const std::string old = R"({"c":1,"b":0,"f":5,"h":2,"p":)" + std::to_string(oneWirePin) +
                R"(,"x":false,"d":false,"a":")" + fridge_probe + R"(","j":")" + device.text + "\"}";
            write_file(2, old);
            restart();
            assert(stored_calibration(2) == device.calibration);
            // Fermentrack sending the same device back is not a change.
            update(onewire(2, DEVICE_CHAMBER_TEMP, fridge_probe, ",\"j\":\"" + shown_calibration(2) + "\""));
            restart();
            assert(read_file(2) == old);
            update(onewire(2, DEVICE_CHAMBER_TEMP, fridge_probe, R"(,"j":0.5)"));
            restart();
            assert(stored_calibration(2) == (unit == 'F' ? 4 : 8));
        }
    }
}

// Older firmware ignores the new key and reads the text.
static void saved_text_is_kept_for_older_firmware() {
    erase();
    set_unit('F');
    update(onewire(2, DEVICE_CHAMBER_TEMP, fridge_probe, R"(,"j":1.0)"));
    const JsonDocument doc = parse(read_file(2));
    assert(doc[DeviceDefinitionKeys::calibrateadjust] == "1.012");
    assert(doc["cal16"] == 9);
    update(cooler_on_pin);
    assert(read_file(0).find("\"j\"") == std::string::npos && read_file(0).find("cal16") == std::string::npos);
}

// A factory reset removes every device. The compressor needs its rest just the same when the cooler is set up again.
static void factory_reset_keeps_the_minimum_off_time() {
    start_chamber(20);
    run(2 * minTimes.MIN_COOL_OFF_TIME_FRIDGE_CONSTANT);
    if (!cooling()) seconds_until(cooling);
    assert(relay_on(26));
    assert(eepromManager.initializeEeprom());
    assert(!relay_on(26) && tempControl.getState() == IDLE);
    update(cooler_on_pin);
    update(onewire(2, DEVICE_CHAMBER_TEMP, fridge_probe));
    tempControl.setMode(Modes::fridgeConstant);
    tempControl.cs.fridgeSetting = intToTemp(12);
    assert(seconds_until(cooling) >= minTimes.MIN_COOL_OFF_TIME_FRIDGE_CONSTANT);
}

// The HTTP server can look at the output at any point, so it must not find the one that is about to be deleted.
static bool found_removed_cooler;
static void output_is_replaced_before_it_is_deleted() {
    start_chamber(20);
    static Actuator* removed;
    removed = tempControl.cooler;
    found_removed_cooler = false;
    Host::on_pin_write = [](int pin) { if (pin == 26 && tempControl.cooler == removed) found_removed_cooler = true; };
    update(R"({"i":4,"c":1,"b":0,"f":3,"h":1,"p":27,"x":true})");
    Host::on_pin_write = nullptr;
    assert(!relay_on(26) && !found_removed_cooler);
}

// ---- Listing the hardware ----

static const std::string plug_mac = "68:FF:7B:A0:3D:03";
static const std::string cooler_on_plug = R"({"i":4,"c":1,"b":0,"f":3,"h":7,"a":"68:FF:7B:A0:3D:03","n":"01"})";

static JsonDocument hardware(EnumerateHardware spec = EnumerateHardware()) {
    JsonDocument doc;
    DeviceManager::enumerateHardware(doc, spec);
    return doc;
}

// The only entry for a slot.
static JsonObjectConst in_slot(const JsonDocument& doc, int slot) {
    JsonObjectConst found;
    for (JsonObjectConst device : doc.as<JsonArrayConst>()) {
        if (device["i"] != slot) continue;
        assert(found.isNull());
        found = device;
    }
    return found;
}
static bool lists(const JsonDocument& doc, int slot) { return !in_slot(doc, slot).isNull(); }
static bool marked(const JsonDocument& doc, int slot) { return in_slot(doc, slot)["m"] == true; }

static void lists_only_what_is_found_when_nothing_is_installed() {
    erase();
    connect_probe(fridge_probe, 20);
    tp_link_scanner.lTPLinkPlugs.push_back({"68:FF:7B:A0:3D:03", "01", "Fridge"});
    auto pin = [](int number, const char* alias) {
        return R"({"c":1,"b":0,"f":0,"h":1,"p":)" + std::to_string(number) + R"(,"x":true,"d":false,"r":")" + alias + R"(","i":-1},)";
    };
    std::string text;
    serializeJson(hardware(), text);
    assert(text == R"([{"c":1,"b":0,"f":0,"h":2,"p":)" + std::to_string(oneWirePin) + R"(,"x":false,"d":false,"a":")" + fridge_probe +
        R"(","j":"0.000","i":-1},)" + pin(heatingPin, "Heat") + pin(coolingPin, "Cool") + pin(doorPin, "Door") +
        R"({"c":1,"b":0,"f":0,"h":7,"p":0,"x":false,"d":false,"a":"68:FF:7B:A0:3D:03","n":"01","r":"Fridge","i":-1}])");
}

static void lists_installed_devices_that_were_not_found() {
    erase();
    update(R"({"i":1,"c":1,"b":0,"f":2,"h":1,"p":)" + std::to_string(heatingPin) + "}");
    update(onewire(2, DEVICE_CHAMBER_TEMP, fridge_probe, R"(,"j":1.5)"));
    update(cooler_on_plug);
    restart();
    const size_t pins = 3;
    for (int values : {0, 1}) {
        EnumerateHardware spec;
        spec.values = values;
        const JsonDocument doc = hardware(spec);
        assert(marked(doc, 2) && marked(doc, 4));
        assert(in_slot(doc, 2)["a"] == fridge_probe && in_slot(doc, 2)["f"] == int(DEVICE_CHAMBER_TEMP) && in_slot(doc, 2)["j"] == "1.500");
        assert(in_slot(doc, 4)["a"] == plug_mac && in_slot(doc, 4)["n"] == "01" && in_slot(doc, 4)["f"] == int(DEVICE_CHAMBER_COOL));
        assert(in_slot(doc, 4)["r"].isNull() && in_slot(doc, 4)["v"].isNull());
        // The same as for a probe that was found but does not answer.
        if (values) assert(in_slot(doc, 2)["v"] == "null");
        else assert(in_slot(doc, 2)["v"].isNull());
        assert(lists(doc, 1) && in_slot(doc, 1)["m"].isNull());
    }

    // Once they are found they are listed by the scanners, and not a second time.
    connect_probe(fridge_probe, 20);
    tp_link_scanner.lTPLinkPlugs.push_back({"68:FF:7B:A0:3D:03", "01", "Fridge"});
    EnumerateHardware spec;
    spec.values = 1;
    const JsonDocument doc = hardware(spec);
    assert(doc.size() == pins + 2 && lists(doc, 1) && lists(doc, 2) && lists(doc, 4));
    for (JsonObjectConst device : doc.as<JsonArrayConst>()) assert(device["m"].isNull());
    assert(in_slot(doc, 2)["v"].as<std::string>().find("20.0") != std::string::npos && in_slot(doc, 4)["r"] == "Fridge");

    // Another outlet of the same strip is not this one.
    std::strcpy(tp_link_scanner.lTPLinkPlugs.front().child_id, "02");
    assert(marked(hardware(), 4) && hardware().size() == pins + 3);
}

static void lists_wireless_sensors_that_were_not_found() {
#ifdef HAS_BLUETOOTH
    erase();
    update(R"({"i":2,"c":1,"b":0,"f":5,"h":5,"a":"49:42:06:00:05:08"})");
    update(R"({"i":3,"c":1,"b":1,"f":9,"h":6,"a":"df:02:b9:9d:38:25"})");
    // Installing a wireless sensor adds it to the scanner's list. This must not depend on that.
    lInkbirds.clear();
    lTilts.clear();
    EnumerateHardware spec;
    spec.values = 1;
    JsonDocument doc = hardware(spec);
    assert(marked(doc, 2) && in_slot(doc, 2)["a"] == "49:42:06:00:05:08" && in_slot(doc, 2)["v"] == "null");
    assert(marked(doc, 3) && in_slot(doc, 3)["a"] == "df:02:b9:9d:38:25" && in_slot(doc, 3)["v"] == "null");

    bt_scanner.get_or_create_inkbird(NimBLEAddress("49:42:06:00:05:08", 0));
    bt_scanner.get_or_create_tilt(NimBLEAddress("df:02:b9:9d:38:25", 1));
    doc = hardware(spec);
    assert(lists(doc, 2) && !marked(doc, 2) && lists(doc, 3) && !marked(doc, 3));
#endif
}

static void lists_every_slot_that_has_the_same_hardware() {
    erase();
    connect_probe(fridge_probe, 20);
    update(onewire(2, DEVICE_CHAMBER_TEMP, fridge_probe));
    update(onewire(5, DEVICE_CHAMBER_ROOM_TEMP, fridge_probe));
    update(cooler_on_pin);
    update(R"({"i":6,"c":1,"b":0,"f":4,"h":1,"p":26,"x":true})");
    update(R"({"i":7,"c":1,"b":0,"f":7,"h":1,"p":27,"x":true})");  // Not one of the pins that are offered
    JsonDocument doc = hardware();
    for (int slot : {0, 2, 5, 6, 7}) assert(lists(doc, slot) && in_slot(doc, slot)["m"].isNull());

    ow_scanner.devices.clear();
    doc = hardware();
    for (int slot : {0, 6, 7}) assert(lists(doc, slot) && in_slot(doc, slot)["m"].isNull());
    assert(marked(doc, 2) && marked(doc, 5));
}

static void filters_apply_to_devices_that_were_not_found() {
    erase();
    update(cooler_on_pin);
    update(onewire(2, DEVICE_CHAMBER_TEMP, fridge_probe));
    update(R"({"i":4,"c":1,"b":0,"f":2,"h":7,"a":"68:FF:7B:A0:3D:03","n":"01"})");
    update(R"({"i":7,"c":1,"b":0,"f":7,"h":1,"p":27,"x":true})");
    auto slots = [](void (*set)(EnumerateHardware&)) {
        EnumerateHardware spec;
        set(spec);
        const JsonDocument doc = hardware(spec);
        std::string found;
        for (int slot : {0, 2, 4, 7}) if (lists(doc, slot)) found += std::to_string(slot);
        return found;
    };
    assert(slots([](EnumerateHardware&) {}) == "0247");
    assert(slots([](EnumerateHardware& spec) { spec.hardware = DEVICE_HARDWARE_ONEWIRE_TEMP; }) == "2");
    assert(slots([](EnumerateHardware& spec) { spec.hardware = DEVICE_HARDWARE_TPLINK_SWITCH; }) == "4");
    assert(slots([](EnumerateHardware& spec) { spec.hardware = DEVICE_HARDWARE_PIN; }) == "07");
    assert(slots([](EnumerateHardware& spec) { spec.function = DEVICE_BEER_TEMP; }) == "2");
    assert(slots([](EnumerateHardware& spec) { spec.function = DEVICE_CHAMBER_HEAT; }) == "047");
    assert(slots([](EnumerateHardware& spec) { spec.function = DEVICE_CHAMBER_DOOR; }) == "07");
    // A wireless device has no pin. One that was found is listed whatever the pin, and so is one that was not.
    assert(slots([](EnumerateHardware& spec) { spec.pin = 27; }) == "47");
    assert(slots([](EnumerateHardware& spec) { spec.pin = oneWirePin; }) == "24");
    assert(slots([](EnumerateHardware& spec) { spec.unused = 1; }) == "");
}

int main() {
    parses_only_whole_addresses();
    rejects_device_updates_with_a_bad_address();
    rejects_device_updates_with_a_bad_calibration();
    removes_devices_whatever_else_is_sent();
    accepts_the_addresses_other_hardware_sends();
    ignores_saved_devices_with_a_bad_address();
    std::cout << "Device addresses passed\n";

    unchanged_devices_are_left_running();
    unchanged_plug_is_left_running();
    moved_cooler_waits_for_the_minimum_off_time();
    off_time_starts_when_the_output_is_removed();
    removed_cooler_is_still_protected_when_added_again();
    moved_heater_waits_for_the_minimum_off_time();
    replacing_an_idle_output_does_not_stop_the_other();
    glycol_pump_is_protected_too();
    unchanged_wireless_sensors_are_kept();
    calibration_changes_apply_without_stopping_the_cooler();
    same_device_can_move_to_a_free_slot();
    relay_in_a_slot_that_held_a_sensor();
    compares_with_the_device_in_use();
    output_is_replaced_before_it_is_deleted();
    factory_reset_keeps_the_minimum_off_time();
    std::cout << "Device replacement passed\n";

    keeps_the_device_in_a_slot_that_is_in_use();
    refused_device_does_not_stop_the_cooler();
    device_can_be_changed_in_its_own_slot();
    new_device_in_a_free_slot_takes_over_the_function();
    std::cout << "Slots in use passed\n";

    for (char unit : {'C', 'F'}) {
        every_calibration_survives_a_restart(unit);
        entered_calibration_is_rounded_to_the_nearest_step(unit);
    }
    calibration_does_not_drift();
    older_files_are_read_as_before();
    saved_text_is_kept_for_older_firmware();
    std::cout << "Calibration passed\n";

    lists_only_what_is_found_when_nothing_is_installed();
    lists_installed_devices_that_were_not_found();
    lists_wireless_sensors_that_were_not_found();
    lists_every_slot_that_has_the_same_hardware();
    filters_apply_to_devices_that_were_not_found();
    std::cout << "Hardware list passed\n";
}
