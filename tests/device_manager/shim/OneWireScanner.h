#pragma once
#include <list>
#include "TemperatureFormats.h"
#include "NumberFormats.h"

struct onewire_device_record {
    uint64_t deviceAddress;
    bool connected = true;
    double celsius = 20;
    bool isConnected() const { return connected; }
    long_temperature getTempFixedPoint() const { return long_temperature(celsius * TEMP_FIXED_POINT_SCALE) + C_OFFSET; }
};

struct HostOneWireScanner {
    std::list<onewire_device_record> devices;
    bool init(uint8_t) { return true; }
    onewire_device_record* get_by_bytes(const uint8_t* bytes) {
        for (auto& device : devices) if (device.deviceAddress == bytesToAddress(bytes)) return &device;
        return nullptr;
    }
    template <typename Fn> void for_each(Fn fn) { for (auto& device : devices) fn(device); }
};
inline HostOneWireScanner ow_scanner;
