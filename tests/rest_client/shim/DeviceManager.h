#pragma once
#include <ArduinoJson.h>
#include <string>
#include <vector>

struct DeviceDefinition { std::string json; };
struct EnumerateHardware { int values = 0; };
// Records what reaches the device table; its own checks are not under test here.
struct DeviceManager {
    std::vector<std::string> updated;
    static DeviceDefinition readJsonIntoDeviceDef(const JsonDocument& doc) {
        DeviceDefinition dev;
        serializeJson(doc, dev.json);
        return dev;
    }
    void updateDeviceDefinition(const DeviceDefinition& dev) { updated.push_back(dev.json); }
    void enumerateHardware(JsonDocument& doc, EnumerateHardware) { doc.to<JsonArray>(); }
};
extern DeviceManager deviceManager;
