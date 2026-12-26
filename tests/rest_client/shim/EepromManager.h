#pragma once
#include "EepromStructs.h"
struct EepromManager { bool initializeEeprom(); };
extern EepromManager eepromManager;
extern ExtendedSettings extendedSettings;
extern UpstreamSettings upstreamSettings;
