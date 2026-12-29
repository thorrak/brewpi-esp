/*
 * Copyright 2012-2013 BrewPi/Elco Jacobs.
 * Copyright 2013 Matthew McGowan.
 * Copyright 2020 Scott Peshak
 *
 * This file is part of BrewPi.
 *
 * BrewPi is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BrewPi is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with BrewPi.  If not, see <http://www.gnu.org/licenses/>.
 */
#pragma once

#include "Brewpi.h"
#include "TemperatureFormats.h"
#include <ArduinoJson.h>

class SettingLoader {
public:
  static void processSettingKeypair(JsonPair kv);
  static bool parseSetpoint(const char *text, temperature &setpoint);
  static bool setBeerSetting(const char *val);
  static bool setFridgeSetting(const char *val);
  static bool settingText(JsonVariantConst value, uint8_t decimals, char *text, size_t size);
};
