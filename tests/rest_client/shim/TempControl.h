#pragma once
#include "Brewpi.h"
#include "EepromStructs.h"
#include "MinTimesTypes.h"

struct FilteredSensor {
    uint8_t fast = 0, slow = 0, slope = 0;
    void setFastFilterCoefficients(uint8_t b) { fast = b; }
    void setSlowFilterCoefficients(uint8_t b) { slow = b; }
    void setSlopeFilterCoefficients(uint8_t b) { slope = b; }
};
enum { IDLE = 0 };

// run.py takes the bodies that save, reset and set filters from TempControl.cpp.
// Setting a mode or temperature only records it: control itself has its own tests. Glycol mode does swap fridge
// constant for beer constant, as in TempControl.cpp.
extern ExtendedSettings extendedSettings;
struct TempControl {
    static ControlConstants cc;
    static ControlSettings cs;
    static FilteredSensor* beerSensor;
    static FilteredSensor* fridgeSensor;
    static uint8_t state;
    static temperature storedBeerSetting;

    static void setMode(char mode, bool = false) {
        cs.mode = extendedSettings.glycol && mode == Modes::fridgeConstant ? Modes::beerConstant : mode;
    }
    static void setBeerTemp(temperature value) { cs.beerSetting = value; }
    static void setFridgeTemp(temperature value) { cs.fridgeSetting = value; }
    static void resetGlycolControl() {}
    static void updateOutputs() {}

    static void storeSettings();
    static void loadDefaultSettings();
    static void resetSettingsToDefaults();
    static void storeConstants();
    static void loadDefaultConstants();
    static void resetConstantsToDefaults();
    static void initFilters();

    static void getControlSettingsDoc(JsonDocument& doc) { doc.to<JsonObject>(); }
    static void getControlConstantsDoc(JsonDocument& doc) { doc.to<JsonObject>(); }
    static void getControlVariablesDoc(JsonDocument& doc) { doc.to<JsonObject>(); }
};
extern TempControl tempControl;
extern MinTimes minTimes;
namespace WaterTest { inline bool controlOwned() { return false; } }
