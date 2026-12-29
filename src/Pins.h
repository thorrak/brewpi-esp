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

#pragma once

#include "Brewpi.h"



#if BREWPI_STATIC_CONFIG==BREWPI_SHIELD_REV_C

#ifndef oneWirePin
#define oneWirePin A4
#endif

#ifndef actuatorPin1
#define actuatorPin1 2
#endif

#ifndef actuatorPin2
#define actuatorPin2 5
#endif

#ifndef actuatorPin3
#define actuatorPin3 6
#endif

#ifndef actuatorPin4
#define actuatorPin4 A5
#endif

#endif 

#if BREWPI_STATIC_CONFIG==BREWPI_SHIELD_REV_A || BREWPI_STATIC_CONFIG==BREWPI_SHIELD_REV_C

#ifndef doorPin
#define doorPin		4
#endif

#define BREWPI_INVERT_ACTUATORS 1

#elif BREWPI_STATIC_CONFIG==BREWPI_SHIELD_DIY

// pins
#ifndef oneWirePin // So we can specify a single bus if we prefer
#error "A single oneWirePin must be defined"
#endif

#ifndef coolingPin
#define coolingPin 12
#endif

#ifndef heatingPin
#define heatingPin 13
#endif

#ifndef doorPin
#define doorPin    A5
#endif

#ifndef BREWPI_INVERT_ACTUATORS
#define BREWPI_INVERT_ACTUATORS 0
#endif


#endif

// You can use the internal pull-up resistors instead of external ones for the doorPin
#ifndef USE_INTERNAL_PULL_UP_RESISTORS
#define USE_INTERNAL_PULL_UP_RESISTORS 1
#endif