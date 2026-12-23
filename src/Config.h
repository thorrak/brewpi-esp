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

/**
 * \file Config.h
 * \brief Compile time configuration flags
 *
 * The values here are used to create local customizations of the values defined in ConfigDefault.h
 */


//////////////////////////////////////////////////////////////////////////
//
// Set verbosity of debug messages 0-3
// 0: means no debug messages
// 1: is typical debug messages required for end users
// 2-3: more verbose debug messages
//
// #ifndef BREWPI_DEBUG
// #define BREWPI_DEBUG 1
// #endif
//
//////////////////////////////////////////////////////////////////////////


//////////////////////////////////////////////////////////////////////////
//
// Define which brewpi shield is used.
// BREWPI_SHIELD_REV_A The RevA shield (ca. Feb 2013), two OneWire buses, door, heat, cool.
// BREWPI_SHIELD_REV_C The RevC shield (ca. May 2013). One common ONeWire bus, 4 actuators. Dynaconfig.
//
#ifndef BREWPI_STATIC_CONFIG
// #define BREWPI_STATIC_CONFIG BREWPI_SHIELD_REV_A
#define BREWPI_STATIC_CONFIG BREWPI_SHIELD_DIY
#endif
//
//////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////
//
// Flag to control use of cascaded filter
//
// #ifndef TEMP_SENSOR_CASCADED_FILTER
// #define TEMP_SENSOR_CASCADED_FILTER 1
// #endif
//
//////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////
//
// Flag to control implementation of TempControl as a static class.
// Should normally be left alone unles you are experimenting with multi-instancing.
//
// #ifndef TEMP_CONTROL_STATIC
// #define TEMP_CONTROL_STATIC 1
// #endif
//
//////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////
//
// Flag to control use of Fast digital pin functions
// 
// #ifndef FAST_DIGITAL_PIN 
// #define FAST_DIGITAL_PIN 0
// #endif
//
//////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////
//
// Enable the LCD menu.
//
// #ifndef BREWPI_MENU
// #define BREWPI_MENU 1
// #endif
//
//////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////
//
// Enable the LCD display. Without this, a NullDisplay is used
//
//#ifndef BREWPI_LCD
//#define BREWPI_LCD 1
//#define BREWPI_IIC 1
//#define BREWPI_TFT 1  // This DISABLES the LCD support and enables TFT support
//#define BREWPI_SHIFT_LCD 1
//#define BACKLIGHT_AUTO_OFF_PERIOD 0 // Disable backlight auto off
//#endif

// UPDATE - With the ESP32 release, we're now going to configure the LCD type using Platformio build flags.
// BREWPI_LCD and one of BREWPI_IIC or BREWPI_TFT should be set at compile time. In all cases however we want to set
// BACKLIGHT_AUTO_OFF_PERIOD to 0 (for now)
#ifdef BREWPI_LCD
#define BACKLIGHT_AUTO_OFF_PERIOD 0 // Disable backlight auto off
#endif



#ifdef BREWPI_TFT
// Check for generic settings for all TFT display types

#if defined(BREWPI_TFT_ILI9341)
// Pin definitions for TFT displays using the ILI9341 driver
#define TFT_CS 14  //for D32 Pro
#define TFT_DC 27  //for D32 Pro
#define TFT_RST 33 //for D32 Pro
#define TS_CS  12 //for D32 Pro
#define TFT_BACKLIGHT 32
#define BREWPI_MENU 0

#elif defined(BREWPI_TFT_ESPI)
// Pin definitions are set in platformio.ini
#define BREWPI_MENU 0
#else
#error "Unknown TFT display type"
#endif

#endif // BREWPI_TFT
//
//////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////
//
#ifndef BREWPI_BUZZER
#define BREWPI_BUZZER 0
#endif
//
//////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////
//
// #ifndef BREWPI_ROTARY_ENCODER
#define BREWPI_ROTARY_ENCODER 0
// #endif
//
//////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////
//
// BREWPI_SENSOR_PINS - can be disabled if only using onewire devices
//
// #ifndef BREWPI_SENSOR_PINS
// #define BREWPI_SENSOR_PINS 1
// #endif
//////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////
//
// BREWPI_ACTUATOR_PINS - can be disabled if only using onewire devices
// #ifndef BREWPI_ACTUATOR_PINS
// #define BREWPI_ACTUATOR_PINS 1
// #endif
//
//////////////////////////////////////////////////////////////////////////


// If a device has bluetooth support, that bluetooth support is specifically for supporting external sensors/relays.
// Enable external sensors/relays as a result. 
#ifdef HAS_BLUETOOTH
#ifndef EXTERN_SENSOR_ACTUATOR_SUPPORT
#define EXTERN_SENSOR_ACTUATOR_SUPPORT
#endif
#endif



//////////////////////////////////////////////////////////////////////////
//
// Pin Configuration - Change the below to match your individual pinout
//
// pins

#if defined(ESP32_STOCK)

#define CONTROLLER_TYPE "ESP32"  // Used in the announce strings

#define heatingPin 25
#define coolingPin 26

#ifndef oneWirePin
#define oneWirePin 13
#endif
#define doorPin    34 // Note - 34 is "input only" and shouldn't be repurposed

#define IIC_SDA 21
#define IIC_SCL 22


// Pay attention when changing the pins for the rotary encoder.
// They should be connected to external interrupt INT0, INT1 and INT3
//#define rotaryAPin 19 // INT1?
//#define rotaryBPin 18 // INT3?
//#define rotarySwitchPin 23 // INT2?


#elif defined(ESP32S2)

#define CONTROLLER_TYPE "ESP32-S2"  // Used in the announce strings

// This matches the physical pin locations used for the ESP8266 so the PCBs can be reused
#define heatingPin 5
#define coolingPin 7
#define oneWirePin 9
#define doorPin    11
#define IIC_SDA 33
#define IIC_SCL 35

// Pay attention when changing the pins for the rotary encoder.
// They should be connected to external interrupt INT0, INT1 and INT3
//#define rotaryAPin 19 // INT1?
//#define rotaryBPin 18 // INT3?
//#define rotarySwitchPin 23 // INT2?

#elif defined(ESP32C3)

#define CONTROLLER_TYPE "ESP32-C3"  // Used in the announce strings

// This matches the physical pin locations used for the ESP8266 so the PCBs can be reused
#define heatingPin 1
#define coolingPin 2
#define oneWirePin 3
#define doorPin    4
#define IIC_SDA 8
#define IIC_SCL 10

// Pay attention when changing the pins for the rotary encoder.
// They should be connected to external interrupt INT0, INT1 and INT3
//#define rotaryAPin 19 // INT1?
//#define rotaryBPin 18 // INT3?
//#define rotarySwitchPin 23 // INT2?



#else
#error "Undefined pins configuration!"

#endif



#ifdef CONNECT_VIA_WIFI
#define WIFI_SETUP_AP_NAME "BrewPiAP"
#define WIFI_SETUP_AP_PASS "brewpiesp"  // Must be 8-63 chars
#endif



// BREWPI_INVERT_ACTUATORS
// TODO - Figure out what the hell this actually does
#define BREWPI_INVERT_ACTUATORS 0

/**
 * \brief Configuration parameters
 */
namespace Config {
  /**
   * \brief PiLink interface configuration
   */
  namespace PiLink {
    /**
     * \brief Speed of serial connection (UART baud rate)
     */
#ifdef CONNECT_VIA_WIFI
    constexpr auto serialSpeed = 115200;
#else
    constexpr auto serialSpeed = 57600;
#endif

    /**
     * \brief Size of buffer used for printf formatting
     */
    constexpr auto printfBufferSize = 128;

    /**
     * \brief Size of the internal line buffer used by PiStream
     *
     * Output is accumulated in this buffer and flushed on printNewLine().
     */
    constexpr uint_fast16_t intBufferSize() {
#if defined(HAS_BLUETOOTH) || defined(EXTERN_SENSOR_ACTUATOR_SUPPORT)
      return 4096;
#else
      return 2048;
#endif
    };

#ifdef CONNECT_VIA_WIFI
    constexpr bool useWifi = true;
#else
    constexpr bool useWifi = false;
#endif
  };


  /**
   * \brief LCD configuration
   */
  namespace Lcd {
    /**
     * \brief Number of text lines
     */
    constexpr auto lines = 4;

    /**
     * \brief Number of text columns
     */
    constexpr auto columns = 20;
  };


  /**
   * \brief Configuration of temperature output
   */
  namespace TempFormat {
    /**
     * \brief Decimal places for a temperature measurement
     */
    constexpr auto tempDecimals = 1;

    /**
     * \brief Decimal places for a fixed temperature
     */
    constexpr auto fixedPointDecimals = 3;

    /**
     * \brief Decimal places for a temperature difference
     */
    constexpr auto tempDiffDecimals = 3;

    /**
     * \brief Length to use for conversion buffers
     */
    constexpr auto bufferLen = 12;

    /**
     * \brief Maximum length of a temp string
     */
    constexpr auto maxLength = 9;
  };


  /**
   * \brief Maximum values when storing information
   */
  namespace EepromFormat {
    constexpr auto MAX_BEERS = 6;	  // TODO - Change to 1
    constexpr auto MAX_CHAMBERS = 4;  // TODO - Change to 1

    /**
     * \brief Maximum number of device slots
     */
    static const int8_t MAX_DEVICES = 20;
  };

  /**
   * \brief Locks Chamber 1/Beer 1, and overrides OneWire pin numbers on sensor assignment
   *
   * Prevents the user from trying to configure probes with other chamber/beer
   * values.  All probe configurations will have their beer & chamber values
   * overwritten with 1. Also overrides the OneWire pin number on sensor
   * assignment to match oneWirePin as defined above.
   */
  constexpr bool forceDeviceDefaults = true;

  /**
   * \brief Prometheus configuration
   */
  namespace Prometheus {
    /**
     * \brief Enable Prometheus instrumentation support
     *
     * Only enabled when WiFi is enabled. The feature doesn't make sense when
     * there is only serial.
     *
     * \see PromServer
     */
    constexpr bool enable() {
      // Enable if wifi is enabled
      return Config::PiLink::useWifi;
    };

    /**
     * \brief TCP port to bind Prometheus HTTP service to
     * \see PromServer
     */
    constexpr auto port = 8080;
  };
};
