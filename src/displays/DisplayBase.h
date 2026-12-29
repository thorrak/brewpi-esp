/*
 * Copyright 2012-2013 BrewPi/Elco Jacobs.
 * Copyright 2013 Matthew McGowan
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

/**
 * \addtogroup display
 * @{
 */


/**
 * \def DISPLAY_METHOD
 * \brief Declares the methods of a display that has one shared instance as `static`
 */
#define DISPLAY_METHOD	static
#define DISPLAY_FIELD	static
#define DISPLAY_REF
#define DISPLAY_SUPERCLASS

/**
 * When set in flags, the current display will show the room temp, rather than beer temp.
 */
static const uint8_t LCD_FLAG_DISPLAY_ROOM = 0x01;

/**
 * When set, the room temp will automatically alternate between beer and room temp.
 */
static const uint8_t LCD_FLAG_ALTERNATE_ROOM = 0x02;


/** @} */
