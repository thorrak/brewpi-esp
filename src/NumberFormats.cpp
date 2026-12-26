/*
 * Copyright 2012-2013 BrewPi/Elco Jacobs.
 * Copyright 2013 Matthew McGowan.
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

#include "NumberFormats.h"
#include <math.h>
#include <string.h>

static uint8_t hexValue(char c) {
  if (c >= 'a') return c - 'a' + 10;
  return c >= 'A' ? c - 'A' + 10 : c - '0';
}

/**
 * \brief Parse string into 8-bit bytes
 *
 * \param len - Number of bytes. The string must be exactly twice as many hex digits.
 * \return false, with data left unchanged, if the string is anything else
 */
bool parseBytes(uint8_t *data, const char *s, uint8_t len) {
  const size_t digits = 2 * (size_t)len;
  if (strlen(s) != digits || strspn(s, "0123456789abcdefABCDEF") != digits) return false;

  for (uint8_t i = 0; i < len; i++) {
    data[i] = (hexValue(s[2 * i]) << 4) | hexValue(s[2 * i + 1]);
  }
  return true;
}

/**
 * \brief Render 8-bit data as hex
 */
void printBytes(const uint8_t *data, uint8_t len, char *buf) {
  for (int i = 0; i < len; i++) {
    uint8_t b = (data[i] >> 4) & 0x0f;
    *buf++ = (b > 9 ? b - 10 + 'A' : b + '0');
    b = data[i] & 0x0f;
    *buf++ = (b > 9 ? b - 10 + 'A' : b + '0');
  }
  *buf = 0;
}

/**
 * \brief Convert 64-bit OneWire address to 8-byte array
 */
void addressToBytes(uint64_t address, uint8_t *bytes) {
  memcpy(bytes, &address, 8);
}

/**
 * \brief Convert 8-byte array to 64-bit OneWire address
 */
uint64_t bytesToAddress(const uint8_t *bytes) {
  uint64_t address;
  memcpy(&address, bytes, 8);
  return address;
}

/**
 * \brief Convert a calibration offset in the display unit to the nearest sixteenth of a degree C
 *
 * Offsets that do not fit stop at the lowest or highest one that does.
 */
int8_t calibrationFromDisplay(double offset, char tempFormat) {
  const double sixteenths = offset * 16 * (tempFormat == 'F' ? 5.0 / 9.0 : 1.0);
  if (isnan(sixteenths)) return 0;
  if (sixteenths <= INT8_MIN) return INT8_MIN;
  if (sixteenths >= INT8_MAX) return INT8_MAX;
  return (int8_t)lround(sixteenths);
}

/**
 * \brief Convert a calibration offset in sixteenths of a degree C to the display unit
 */
double calibrationToDisplay(int8_t calibration, char tempFormat) {
  return calibration / 16.0 * (tempFormat == 'F' ? 1.8 : 1.0);
}
