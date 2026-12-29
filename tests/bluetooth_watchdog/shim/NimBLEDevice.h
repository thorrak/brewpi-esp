#pragma once
// Only the NimBLE-Arduino surface that the scanner uses.
#include <cstdint>
#include <string>

constexpr int ESP_PWR_LVL_P9 = 9;

class NimBLEAddress {
public:
    NimBLEAddress(uint64_t address, uint8_t) : value(address) {}
    operator uint64_t() const { return value; }
    bool operator==(const NimBLEAddress &other) const { return value == other.value; }

private:
    uint64_t value;
};

struct NimBLEAdvertisedDevice {
    std::string name, manufacturerData;
    std::string getName() const { return name; }
    std::string getManufacturerData() const { return manufacturerData; }
    NimBLEAddress getAddress() const { return NimBLEAddress(1, 0); }
    int getRSSI() const { return -60; }
};

struct NimBLEScanCallbacks {
    virtual ~NimBLEScanCallbacks() = default;
    virtual void onResult(const NimBLEAdvertisedDevice *) {}
};

struct NimBLEScan {
    NimBLEScanCallbacks *callbacks = nullptr;
    void setScanCallbacks(NimBLEScanCallbacks *value) { callbacks = value; }
    void setMaxResults(int) {}
    void setActiveScan(bool) {}
    bool scanning = false;
    unsigned starts = 0, stops = 0;
    bool isScanning() const { return scanning; }
    bool start(uint32_t, bool, bool) { ++starts; return scanning = true; }
    void stop() { ++stops; scanning = false; }
    void clearResults() {}
};

struct NimBLEDevice {
    static void init(const char *) {}
    static void setPower(int) {}
    static NimBLEScan *getScan() { static NimBLEScan scan; return &scan; }
};
