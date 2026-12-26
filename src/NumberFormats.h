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
#pragma once

#include <stdint.h>

bool parseBytes(uint8_t *data, const char *s, uint8_t len);
void printBytes(const uint8_t *data, uint8_t len, char *buf);

void addressToBytes(uint64_t address, uint8_t *bytes);
uint64_t bytesToAddress(const uint8_t *bytes);

int8_t calibrationFromDisplay(double offset, char tempFormat);
double calibrationToDisplay(int8_t calibration, char tempFormat);
