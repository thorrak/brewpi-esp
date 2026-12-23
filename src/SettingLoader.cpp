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

#include "SettingLoader.h"
#include "Display.h"
#include "PiLink.h"
#include "TempControl.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <thorlog.h>

/**
 * \brief Get the text of a setting that may be sent as a JSON number or as a string
 *
 * \param value - The value that was sent
 * \param decimals - Decimals to round a JSON number to, at least 1
 * \param text - Receives the text. Empty if the value is something else.
 * \param size - Size of the text buffer
 * \returns false if the value is not a string or a finite number, or does not fit
 */
bool SettingLoader::settingText(JsonVariantConst value, uint8_t decimals, char *text, size_t size) {
  text[0] = '\0';
  if (value.is<const char *>()) {
    const char *sent = value.as<const char *>();
    if (strlen(sent) >= size)
      return false;
    strlcpy(text, sent, size);
    return true;
  }
  if (!value.is<double>() || !std::isfinite(value.as<double>()))
    return false;

  // Anything larger is constrained to the same limit, and this keeps the text short
  const double number = std::clamp(value.as<double>(), -99999.0, 99999.0);
  const int length = snprintf(text, size, "%.*f", decimals, number);
  if (length < 0 || (size_t)length >= size)
    return false;

  // Drop the zeros that pad the number. Notifications repeat this text.
  char *end = text + length;
  while (end[-1] == '0') --end;
  if (end[-1] == '.') --end;
  *end = '\0';
  return true;
}

/**
 * \brief Read a whole number, which must fit the setting
 */
template <typename T>
static bool parseWhole(const char *text, T &value) {
  if (!isdigit((unsigned char)text[0]))
    return false;
  char *end;
  const unsigned long number = strtoul(text, &end, 10);
  if (*end != '\0' || number > std::numeric_limits<T>::max())
    return false;
  value = (T)number;
  return true;
}

/**
 * \brief Read a switch, which clients send as true/false or as 1/0
 */
static bool parseSwitch(JsonVariantConst sent, const char *text, uint8_t &value) {
  uint8_t number = 0;
  if (sent.is<bool>())
    number = sent.as<bool>();
  else if (!parseWhole(text, number))
    return false;
  value = number != 0;
  return true;
}

/**
 * \brief Process a single setting key/value pair
 *
 * A value that cannot be used is reported, and leaves the setting as it was.
 *
 * \param kv - The parsed JsonPair of the setting
 */
void SettingLoader::processSettingKeypair(JsonPair kv) {
  // A good chunk of the conversions want a string representation of the value,
  // but the brewpi script presents the data as a number.  Prep a string
  // version in case we need it for this value.
  char str_value[64];
  settingText(kv.value(), 4, str_value, sizeof(str_value));
  bool valid = true;
  uint8_t filter = 0;

  // Serial.printf("SettingLoader::processSettingKeypair: %s = %s\r\n", kv.key().c_str(), str_value);

  if (kv.key() == "mode") {
    char mode = str_value[0];

    if (mode == Modes::fridgeConstant || mode == Modes::beerConstant || mode == Modes::beerProfile ||
        mode == Modes::off || mode == Modes::test) {
      tempControl.setMode(mode);
    } else {
      valid = false;
    }
  }

  else if (kv.key() == "beerSet") {
    valid = setBeerSetting(str_value);
  }

  else if (kv.key() == "fridgeSet") {
    valid = setFridgeSetting(str_value);
  }

  else if (kv.key() == "heatEst") {
    valid = parseFixedPoint(str_value, tempControl.cs.heatEstimator);
  }

  else if (kv.key() == "coolEst") {
    valid = parseFixedPoint(str_value, tempControl.cs.coolEstimator);
  }

  else if (kv.key() == "tempFormat") {
    char format = str_value[0];

    if (format == 'C' || format == 'F') {
      tempControl.cc.tempFormat = format;
      // reprint stationary text to update to right degree unit
      display.printStationaryText();
    } else {
      valid = false;
    }
  }

  else if (kv.key() == "tempSetMin") {
    valid = parseTemp(str_value, tempControl.cc.tempSettingMin);
  }

  else if (kv.key() == "tempSetMax") {
    valid = parseTemp(str_value, tempControl.cc.tempSettingMax);
  }

  else if (kv.key() == "pidMax") {
    valid = parseTempDiff(str_value, tempControl.cc.pidMax);
  }

  else if (kv.key() == "Kp") {
    valid = parseFixedPoint(str_value, tempControl.cc.Kp);
  }

  else if (kv.key() == "Ki") {
    valid = parseFixedPoint(str_value, tempControl.cc.Ki);
  }

  else if (kv.key() == "Kd") {
    valid = parseFixedPoint(str_value, tempControl.cc.Kd);
  }

  else if (kv.key() == "iMaxErr") {
    valid = parseTempDiff(str_value, tempControl.cc.iMaxError);
  }

  else if (kv.key() == "idleRangeH") {
    valid = parseTempDiff(str_value, tempControl.cc.idleRangeHigh);
  }

  else if (kv.key() == "idleRangeL") {
    valid = parseTempDiff(str_value, tempControl.cc.idleRangeLow);
  }

  else if (kv.key() == "heatTargetH") {
    valid = parseTempDiff(str_value, tempControl.cc.heatingTargetUpper);
  }

  else if (kv.key() == "heatTargetL") {
    valid = parseTempDiff(str_value, tempControl.cc.heatingTargetLower);
  }

  else if (kv.key() == "coolTargetH") {
    valid = parseTempDiff(str_value, tempControl.cc.coolingTargetUpper);
  }

  else if (kv.key() == "coolTargetL") {
    valid = parseTempDiff(str_value, tempControl.cc.coolingTargetLower);
  }

  else if (kv.key() == "maxHeatTimeForEst") {
    valid = parseWhole(str_value, tempControl.cc.maxHeatTimeForEstimate);
  }

  else if (kv.key() == "maxCoolTimeForEst") {
    valid = parseWhole(str_value, tempControl.cc.maxCoolTimeForEstimate);
  }

  else if (kv.key() == "fridgeFastFilt") {
    valid = parseWhole(str_value, filter);
    if (valid) tempControl.fridgeSensor->setFastFilterCoefficients(filter);
  }

  else if (kv.key() == "fridgeSlowFilt") {
    valid = parseWhole(str_value, filter);
    if (valid) tempControl.fridgeSensor->setSlowFilterCoefficients(filter);
  }

  else if (kv.key() == "fridgeSlopeFilt") {
    valid = parseWhole(str_value, filter);
    if (valid) tempControl.fridgeSensor->setSlopeFilterCoefficients(filter);
  }

  else if (kv.key() == "beerFastFilt") {
    valid = parseWhole(str_value, filter);
    if (valid) tempControl.beerSensor->setFastFilterCoefficients(filter);
  }

  else if (kv.key() == "beerSlowFilt") {
    valid = parseWhole(str_value, filter);
    if (valid) tempControl.beerSensor->setSlowFilterCoefficients(filter);
  }

  else if (kv.key() == "beerSlopeFilt") {
    valid = parseWhole(str_value, filter);
    if (valid) tempControl.beerSensor->setSlopeFilterCoefficients(filter);
  }

  else if (kv.key() == "lah") {
    valid = parseSwitch(kv.value(), str_value, tempControl.cc.lightAsHeater);
  }

  else if (kv.key() == "hs") {
    valid = parseSwitch(kv.value(), str_value, tempControl.cc.rotaryHalfSteps);
  }

  else {
    // TODO - Come back and replace with ThorLog call
    printf("Unknown key \"%s\" with value \"%s\"", kv.key().c_str(), str_value);
  }

  if (!valid) {
    piLink.print_fmt("Invalid %s \"%s\"", kv.key().c_str(), str_value);
    piLink.printNewLine();
  }
}

// The lowest and highest setpoint that can be used. 23 F and 113 F convert to exactly these values.
static constexpr temperature lowestSetpoint = -5 * TEMP_FIXED_POINT_SCALE + C_OFFSET;  // -5 C
static constexpr temperature highestSetpoint = 45 * TEMP_FIXED_POINT_SCALE + C_OFFSET; // 45 C

/**
 * \brief Read a beer or fridge setpoint sent by a client
 *
 * Every setpoint from serial, HTTP and the upstream server comes through here,
 * so this is where the limits are checked. One outside them is most likely a
 * typing error or in the wrong unit, so it is refused and not moved to the
 * nearest limit.
 *
 * tempSettingMin and tempSettingMax are not used for this. They limit what the
 * controller asks of the fridge, and their defaults would refuse a cold crash.
 *
 * \param text - The temperature, in the configured unit unless it names one
 * \param setpoint - Set to the temperature, or left alone if it is refused
 * \return Whether the setpoint can be used: a temperature from -5 to 45 C (23 to 113 F)
 */
bool SettingLoader::parseSetpoint(const char *text, temperature &setpoint) {
  temperature requested;
  if (!parseTemp(text, requested))
    return false;

  if (requested < lowestSetpoint || requested > highestSetpoint) {
    Log.warning("Setpoint \"%s\" ignored, it is outside -5 to 45 C (23 to 113 F).\r\n", text);
    return false;
  }

  setpoint = requested;
  return true;
}

/**
 * Set the target beer temperature
 * @param val - New temp value
 * @return false if it is not a setpoint that can be used, in which case nothing changes
 */
bool SettingLoader::setBeerSetting(const char *val) {
  temperature newTemp;
  if (!parseSetpoint(val, newTemp))
    return false;

  char annotation[128];
  snprintf(annotation, sizeof(annotation), "Beer temp set to %s", val);

  if (tempControl.cs.mode == 'p') {
    // this excludes gradual updates under 0.2 degrees
    if (abs(newTemp - tempControl.cs.beerSetting) > 100) {
      strlcat(annotation, " by temperature profile", sizeof(annotation));
    }
  } else {
    strlcat(annotation, " in web interface", sizeof(annotation));
  }

  piLink.sendStateNotification(annotation);

  tempControl.setBeerTemp(newTemp);
  return true;
}

/**
 * Set the target fridge temperature
 * @param val - New temp value
 * @return false if it is not a setpoint that can be used, in which case nothing changes
 */
bool SettingLoader::setFridgeSetting(const char *val) {
  temperature newTemp;
  if (!parseSetpoint(val, newTemp))
    return false;

  if (tempControl.cs.mode == 'f') {
    char annotation[128];
    snprintf(annotation, sizeof(annotation), "Fridge temp set to %s in web interface", val);

    piLink.sendStateNotification(nullptr, annotation);
  }

  tempControl.setFridgeTemp(newTemp);
  return true;
}
