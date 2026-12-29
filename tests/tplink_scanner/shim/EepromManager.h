#pragma once
#include "EepromStructs.h"

struct EepromManager {
    DeviceConfig fetchDevice(uint8_t slot);
};
extern EepromManager eepromManager;
