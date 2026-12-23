/*
 * Copyright 2012-2013 BrewPi/Elco Jacobs.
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

#include "Brewpi.h"
#include "TemperatureFormats.h"
#include <string.h>
#include <ctype.h>
#include <cstdlib>
#include <limits.h>
#include "TempControl.h"

// See header file for details about the temp format used.

/**
 * \brief Format temperature value as C-str
 *
 * Result can have maximum length of : sign + 3 digits integer part + point + 3
 * digits fraction part + '\0' = 9 bytes;
 * Only 1, 2 or 3 decimal places allowed.
 *
 * \param s - Buffer string to write result to
 * \param rawValue - temperature value
 * \param numDecimals - Precision to use when converting
 * \param maxLength - Size of buffer string
 * \returns pointer to the buffer string
 */
char * tempToString(char * s, long_temperature rawValue, uint8_t numDecimals, uint8_t maxLength){
	if(rawValue == INVALID_TEMP){
		strcpy(s, "null");
		return s;
	}
	rawValue = convertFromInternalTemp(rawValue);
	return fixedPointToString(s, rawValue, numDecimals, maxLength);
}


/**
 * \brief Format temperature diff value as C-str
 *
 * \param s - Buffer string to write result to
 * \param rawValue - temperature value
 * \param numDecimals - Precision to use when converting
 * \param maxLength - Size of buffer string
 * \returns pointer to the buffer string
 */
char * tempDiffToString(char * s, long_temperature rawValue, uint8_t numDecimals, uint8_t maxLength){
	rawValue = convertFromInternalTempDiff(rawValue);
	return fixedPointToString(s, rawValue, numDecimals, maxLength);
}


/**
 * \brief Format fixed point value as C-str
 *
 * \param s - Buffer string to write result to
 * \param rawValue - fixed point value
 * \param numDecimals - Precision to use when converting
 * \param maxLength - Size of buffer string
 * \returns pointer to the buffer string
 */
char * fixedPointToString(char * s, temperature rawValue, uint8_t numDecimals, uint8_t maxLength){
	return fixedPointToString(s, long_temperature(rawValue), numDecimals, maxLength);
}



/**
 * \brief Format fixed point value as C-str
 *
 * \param s - Buffer string to write result to
 * \param rawValue - fixed point value
 * \param numDecimals - Precision to use when converting
 * \param maxLength - Size of buffer string
 * \returns pointer to the buffer string
 */
char * fixedPointToString(char * s, long_temperature rawValue, uint8_t numDecimals, uint8_t maxLength){
	s[0] = ' ';
	bool negative = false;
	if(rawValue < 0l){
		s[0] = '-';
		rawValue = -rawValue;
		negative = true;
	}
	
	int intPart = longTempDiffToInt(rawValue); // rawValue is supposed to be without internal offset
	uint16_t fracPart;
	const char* fmt;
	uint16_t scale;
	switch (numDecimals)
	{
		case 1:
			fmt = "%d.%01d";
			scale = 10;
			break;
		case 2:
			fmt = "%d.%02d";
			scale = 100;
			break;
		default:
			fmt = "%d.%03d";
			scale = 1000;
	}
	fracPart = ((rawValue & TEMP_FIXED_POINT_MASK) * scale + TEMP_FIXED_POINT_SCALE/2) >> TEMP_FIXED_POINT_BITS; // add 256 for rounding
	if(fracPart >= scale){
		intPart++;
		fracPart = 0;
	}
	if(negative)
		snprintf(&s[1], maxLength-1, fmt,  intPart, fracPart);
	else
		snprintf(&s[0], maxLength, fmt,  intPart, fracPart);
	return s;
}


static const char * skipSpaces(const char * text){
	while(*text == ' ') text++;
	return text;
}


/**
 * \brief Read a decimal number, such as "19.20" or "-0.5", as a fixed point value
 *
 * \param text - Moved past the number and any spaces around it. Not moved if there is no number.
 * \param value - Receives the number, rounded to the nearest fixed point value. Unchanged if there is no number.
 * \returns true if there was a number
 */
static bool readNumber(const char *& text, long_temperature & value){
	const char * next = skipSpaces(text);
	const bool negative = *next == '-';
	if(negative || *next == '+') next++;
	// Either side of the point can be left out, but not both
	if(!isdigit((unsigned char) next[*next == '.' ? 1 : 0])) return false;

	// Digits that make no difference are skipped, so that nothing here can overflow:
	// 10000 degrees is already far out of range, and a millionth is far below the resolution.
	long_temperature intPart = 0;
	for(; isdigit((unsigned char) *next); next++){
		if(intPart < 10000) intPart = intPart * 10 + (*next - '0');
	}
	long_temperature fracPart = 0;
	long_temperature scale = 1;
	if(*next == '.'){
		next++;
		for(; isdigit((unsigned char) *next); next++){
			if(scale < 1000000){
				fracPart = fracPart * 10 + (*next - '0');
				scale *= 10;
			}
		}
	}
	fracPart = ((fracPart << TEMP_FIXED_POINT_BITS) + scale / 2) / scale;

	const long_temperature absVal = (intPart << TEMP_FIXED_POINT_BITS) + fracPart;
	value = negative ? -absVal : absVal;
	text = skipSpaces(next);
	return true;
}


/**
 * \brief Read a temperature
 *
 * \param text - Number, optionally followed by its unit (C or F). Without one it is in tempControl.cc.tempFormat units.
 * \param value - Receives the temperature, constrained to what can be represented. Unchanged if the text is not a temperature.
 * \returns true if the text is a temperature
 */
bool parseTemp(const char * text, temperature & value){
	long_temperature rawTemp = 0;
	if(!readNumber(text, rawTemp)) return false;

	char tempFormat = tempControl.cc.tempFormat;
	if(*text == 'C' || *text == 'F'){
		tempFormat = *text;
		text = skipSpaces(text + 1);
	}
	if(*text != '\0') return false;

	value = constrainTemp16(convertToInternalTemp(rawTemp, tempFormat));
	return true;
}


/**
 * \brief Read a temperature difference in tempControl.cc.tempFormat units
 *
 * \param text - Number to read
 * \param value - Receives the difference, constrained to what can be represented. Unchanged if the text is not a number.
 * \returns true if the text is a number
 */
bool parseTempDiff(const char * text, temperature & value){
	long_temperature rawTempDiff = 0;
	if(!readNumber(text, rawTempDiff) || *text != '\0') return false;
	value = constrainTemp16(convertToInternalTempDiff(rawTempDiff));
	return true;
}


/**
 * \brief Read a number that has no unit
 *
 * \param text - Number to read
 * \param value - Receives the number, constrained to what can be represented. Unchanged if the text is not a number.
 * \returns true if the text is a number
 */
bool parseFixedPoint(const char * text, temperature & value){
	long_temperature rawValue = 0;
	if(!readNumber(text, rawValue) || *text != '\0') return false;
	value = constrainTemp16(rawValue);
	return true;
}


/**
 * \brief Convert a c-str into a temperature diff
 *
 * \param numberString - String to convert
 * \returns converted temperature diff, or 0 if the string is not a number
 */
temperature stringToTempDiff(const char * numberString){
	temperature value = 0;
	parseTempDiff(numberString, value);
	return value;
}


/**
 * \brief Convert a c-str into a fixed point
 *
 * \param numberString - String to convert
 * \returns converted fixed point temperature, or 0 if the string is not a number
 */
long_temperature stringToFixedPoint(const char * numberString){
	long_temperature value = 0;
	return readNumber(numberString, value) && *numberString == '\0' ? value : 0;
}

/**
 * Receives the tempFormat temp format in fixed point and converts it to the internal format
 * It scales the value for Fahrenheit and adds the offset needed for absolute
 * temperatures. For temperature differences, use no offset.
 *
 * @param rawTemp - Temperature to convert
 * @param addOffset - Flag to control if temp offsets are added.  Should be
 * `true` when working with absolute temps, `false` when working with
 * differences.
 * @param tempFormat - The format of the temperature to convert
 */
long_temperature convertToInternalTempImpl(long_temperature rawTemp, bool addOffset, char tempFormat){
	if(tempFormat == 'F'){ // value received is in F, convert to C
		rawTemp = (rawTemp) * 5 / 9;
		if(addOffset){
			rawTemp += F_OFFSET;
		}
	}
	else{
		if(addOffset){
			rawTemp += C_OFFSET;
		}
	}
	return rawTemp;
}

/**
 * Receives the external temp format in fixed point and converts it to the internal format
 * It scales the value for Fahrenheit and adds the offset needed for absolute
 * temperatures. For temperature differences, use no offset.
 *
 * @param rawTemp - Temperature to convert
 * @param addOffset - Flag to control if temp offsets are added.  Should be
 * `true` when working with absolute temps, `false` when working with
 * differences.
 */
long_temperature convertToInternalTempImpl(long_temperature rawTemp, bool addOffset){
	return convertToInternalTempImpl(rawTemp, addOffset, tempControl.cc.tempFormat);
}

// convertAndConstrain adds an offset, then scales with *9/5 for Fahrenheit. Use it without the offset argument for temperature differences
long_temperature convertFromInternalTempImpl(long_temperature rawTemp, bool addOffset){
	if(tempControl.cc.tempFormat == 'F'){ // value received is in F, convert to C
		if(addOffset){
			rawTemp -= F_OFFSET;
		}
		rawTemp = rawTemp * 9 / 5;
	}
	else{
		if(addOffset){
			rawTemp -= C_OFFSET;
		}
	}
	return rawTemp;
}

/**
 * \brief Convert a fixed point temperature to decimal value rounded to nearest tenth
 *
 * @param temp - Temperature to convert
 */
int fixedToTenths(long_temperature temp){
	temp = convertFromInternalTemp(temp);
	return (int) ((10 * temp + intToTempDiff(5)/10) / intToTempDiff(1)); // return rounded result in tenth of degrees
}


/**
 * \brief Convert a decimal value temperature to the internal representation
 *
 * \param temp - Temperature to convert
 */
temperature tenthsToFixed(int temp){
	long_temperature fixedPointTemp = convertToInternalTemp(((long_temperature) temp * intToTempDiff(1) + 5) / 10);
	return constrainTemp16(fixedPointTemp);
}

/**
 * \brief Constrain a temp within bounds
 *
 * @param valLong - Temperature to constrain
 * @param lower - Lower bound
 * @param upper - Upper bound
 * @return The value of `valLong` if it is within the bounds.  `lower` if `valLong` is below, `upper` if `valLong` is above.
 */
temperature constrainTemp(long_temperature valLong, temperature lower, temperature upper){
	temperature val = constrainTemp16(valLong);

	if(val < lower){
		return lower;
	}

	if(val > upper){
		return upper;
	}
	return temperature(valLong);
}


/**
 * \brief Constrain a temp within bounds of MIN_TEMP and MAX_TEMP
 *
 * @param val - Temperature to constrain
 * @return The value of `val` if it is within the bounds.  `MIN_TEMP` if `val` is below, `MAX_TEMP` if `val` is above.
 * @see MIN_TEMP
 * @see MAX_TEMP
 */
temperature constrainTemp16(long_temperature val)
{
	if(val<MIN_TEMP){
		return MIN_TEMP;
	}
	if(val>MAX_TEMP){
		return MAX_TEMP;
	}
	return val;
}

temperature multiplyFactorTemperatureLong(temperature factor, long_temperature b)
{
	return constrainTemp16(((long_temperature) factor * (b-C_OFFSET))>>TEMP_FIXED_POINT_BITS);
}

temperature multiplyFactorTemperatureDiffLong(temperature factor, long_temperature b)
{
	return constrainTemp16(((long_temperature) factor * b)>>TEMP_FIXED_POINT_BITS);
}


temperature multiplyFactorTemperature(temperature factor, temperature b)
{
	return constrainTemp16(((long_temperature) factor * ((long_temperature) b - C_OFFSET))>>TEMP_FIXED_POINT_BITS);
}

temperature multiplyFactorTemperatureDiff(temperature factor, temperature b)
{
	return constrainTemp16(((long_temperature) factor * (long_temperature) b )>>TEMP_FIXED_POINT_BITS);
}


/**
 * \brief Convert a temperature to a double.
 * Used for JSON conversion.
 *
 * \param rawTemp - Temperature value to convert
 * \param numDecimals - Number of decimal places to include
 * \todo Do a direct conversion instead of going to string
 */
double tempToDouble(long_temperature rawTemp, uint8_t numDecimals) {
  char tempString[Config::TempFormat::bufferLen];
  tempToString(tempString, rawTemp, numDecimals, Config::TempFormat::bufferLen);
  const char *start = tempString;
  while (*start == ' ') start++;
  return strtod(start, nullptr);
}

/**
 * \brief Convert a temperature difference to a double.
 * Used for JSON conversion.
 *
 * \param rawTempDiff - Temperature difference value to convert
 * \param numDecimals - Number of decimal places to include
 * \todo Do a direct conversion instead of going to string
 */
double tempDiffToDouble(long_temperature rawTempDiff, uint8_t numDecimals) {
    char tempString[Config::TempFormat::bufferLen];
    tempDiffToString(tempString, rawTempDiff, numDecimals, Config::TempFormat::bufferLen);
    const char *start = tempString;
    while (*start == ' ') start++;
    return strtod(start, nullptr);
}

/**
 * \brief Convert a temperature to a double.
 * Used for JSON conversion.
 *
 * \param rawFixedPoint - Fixed point value to convert
 * \param numDecimals - Number of decimal places to include
 * \todo Do a direct conversion instead of going to string
 */
double fixedPointToDouble(long_temperature rawFixedPoint, uint8_t numDecimals) {
    char tempString[Config::TempFormat::bufferLen];
    fixedPointToString(tempString, rawFixedPoint, numDecimals, Config::TempFormat::bufferLen);
    const char *start = tempString;
    while (*start == ' ') start++;
    return strtod(start, nullptr);
}
