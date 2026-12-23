#pragma once
#include "Brewpi.h"
#include "EepromStructs.h"
#include "Modes.h"
#include <map>
#include <string>

enum { IDLE, STATE_OFF, WAITING_TO_COOL, WAITING_TO_HEAT, WAITING_FOR_PEAK_DETECT };

struct Sensor {
    int fast = -1, slow = -1, slope = -1;
    void setFastFilterCoefficients(uint8_t b) { fast = b; }
    void setSlowFilterCoefficients(uint8_t b) { slow = b; }
    void setSlopeFilterCoefficients(uint8_t b) { slope = b; }
};

// The setters under test are copied from TempControl.cpp at build time.
struct TempControl {
    static inline ControlConstants cc;
    static inline ControlSettings cs;
    static inline Sensor beer, fridge;
    static inline Sensor* beerSensor = &beer;
    static inline Sensor* fridgeSensor = &fridge;
    static inline uint8_t state = IDLE;
    static inline temperature storedBeerSetting = INVALID_TEMP;
    static inline unsigned settings_writes = 0, constants_writes = 0;
    static void setMode(char newMode, bool force = false);
    static void setBeerTemp(temperature newTemp);
    static void setFridgeTemp(temperature newTemp);
    static char getMode() { return cs.mode; }
    static void storeSettings() { ++settings_writes; }
    static void storeConstants() { ++constants_writes; }
    static void reset() {}
    static void updatePID() {}
    static void updateState() {}
    static void updateOutputs() {}
    static void resetGlycolControl() {}
};
extern TempControl tempControl;
extern ExtendedSettings extendedSettings;

struct CommandProcessor {
    static void processSettingsJson();
    static void setDeviceNames();
    static void sendControlSettings() {}
    static void sendControlConstants() {}
};
struct DeviceNameManager {
    static inline std::map<std::string, std::string> names;
    static void setDeviceName(const char* device, const char* name) { names[device] = name; }
};
