#include "DeviceManager.h"
#include "DeviceNameManager.h"
#include "EepromManager.h"
#include "JsonKeys.h"
#include "NumberFormats.h"
#include "OneWireScanner.h"
#include "TempControl.h"
#include "WaterTest.h"
#include "getGuid.h"
#ifdef HAS_BLUETOOTH
#include "wireless/BTScanner.h"
#endif
#include "tplink/TPLinkScanner.h"
#undef NDEBUG
#include <cassert>
#include <iostream>
#include <string>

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
    deviceManager.setupUnconfiguredDevices();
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

static void accepts_the_addresses_other_hardware_sends() {
    erase();
    // Pins have no address, but a client may send an empty or all-zero one.
    update(R"({"i":0,"c":1,"b":0,"f":3,"h":1,"p":26,"x":true,"a":""})");
    assert(eepromManager.fetchDevice(0).deviceFunction == DEVICE_CHAMBER_COOL);
    update(R"({"i":1,"c":1,"b":0,"f":2,"h":1,"p":25,"x":true,"a":"0000000000000000"})");
    assert(eepromManager.fetchDevice(1).deviceFunction == DEVICE_CHAMBER_HEAT);
    update(R"({"i":0,"c":1,"b":0,"f":3,"h":7,"a":"68:FF:7B:A0:3D:03","n":""})");
    assert(std::string(eepromManager.fetchDevice(0).hw.tplink_mac) == "68:FF:7B:A0:3D:03");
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

int main() {
    parses_only_whole_addresses();
    rejects_device_updates_with_a_bad_address();
    accepts_the_addresses_other_hardware_sends();
    ignores_saved_devices_with_a_bad_address();
    std::cout << "Device addresses passed\n";
}
