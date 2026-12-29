#pragma once
#include <ArduinoJson.h>
#include <cstdint>
#include <functional>
#include <vector>

using DeviceAddress = uint8_t[8];
#include "DeviceDefinition.h"

struct DeviceManager {
    std::vector<DeviceDefinition> applied;
    std::function<void()> while_applying; // Reading a sensor takes a while, and requests keep arriving
    static DeviceDefinition readJsonIntoDeviceDef(const JsonDocument& doc);
    void updateDeviceDefinition(DeviceDefinition dev) {
        if (while_applying) while_applying();
        applied.push_back(dev);
    }
};
extern DeviceManager deviceManager;
