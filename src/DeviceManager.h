/*
 * Copyright 2013 Matthew McGowan
 * Copyright 2013 BrewPi/Elco Jacobs.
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

#include "Actuator.h"
#include "Sensor.h"
#include "TempSensor.h"
#include "OneWireDevices.h"
#include "Pins.h"
#include "EepromStructs.h"
#include "Ticks.h"


typedef uint8_t DeviceAddress[8];

/**
 * \defgroup hardware Hardware
 * \brief Interfacing with hardware devices
 *
 * A user has freedom to connect various devices to the arduino, either via
 * extending the oneWire bus, or by assigning to specific pins, e.g. actuators,
 * switch sensors.  Rather than make this compile-time, the configuration is
 * stored at runtime.  Also, the availability of various sensors will change.
 * E.g. it's possible to have a fridge constant mode without a beer sensor.
 *
 * Since the data has to be persisted to EEPROM, references to the actual uses
 * of the devices have to be encoded.  This is the function of the deviceID.
 *
 * \addtogroup hardware
 * @{
 */

class DeviceConfig;

/**
 * \brief Device slot identifier
 */
typedef int8_t device_slot_t;

/**
 * \brief Check if slot is valid
 */
inline bool isDefinedSlot(device_slot_t s) { return s>=0; }


/**
 * \brief An invalid device slot
 */
const device_slot_t INVALID_SLOT = -1;


/**
 * \brief Describes where the device is most closely associated.
 */
enum DeviceOwner {
	DEVICE_OWNER_NONE=0, //!< No owner
	DEVICE_OWNER_CHAMBER=1, //!< Chamber/Fridge
	DEVICE_OWNER_BEER=2 //!< Beer
};

/**
 * \brief Hardware device type
 */
enum DeviceType {
	DEVICETYPE_NONE = 0, //!< Unconfigured/unknown
	DEVICETYPE_TEMP_SENSOR = 1,		//!< BasicTempSensor - OneWire
	DEVICETYPE_SWITCH_SENSOR = 2,		//!< SwitchSensor - direct pin and onewire are supported
	DEVICETYPE_SWITCH_ACTUATOR = 3	//!< Actuator - both direct pin and onewire are supported
};


/**
 * \brief Check if device is assignable.
 *
 * @param hardware - Hardware device to check
 */
inline bool isAssignable(DeviceType type, DeviceHardware hardware)
{
	return (hardware==DEVICE_HARDWARE_PIN && (type==DEVICETYPE_SWITCH_ACTUATOR || type==DEVICETYPE_SWITCH_SENSOR))
#ifdef HAS_BLUETOOTH
	|| (hardware==DEVICE_HARDWARE_BLUETOOTH_INKBIRD && type==DEVICETYPE_TEMP_SENSOR)
	|| (hardware==DEVICE_HARDWARE_BLUETOOTH_TILT && type==DEVICETYPE_TEMP_SENSOR)
#endif
#ifdef EXTERN_SENSOR_ACTUATOR_SUPPORT
	|| (hardware==DEVICE_HARDWARE_TPLINK_SWITCH && type==DEVICETYPE_SWITCH_ACTUATOR)
#endif
	|| (hardware==DEVICE_HARDWARE_ONEWIRE_TEMP && type==DEVICETYPE_TEMP_SENSOR)
	|| (hardware==DEVICE_HARDWARE_NONE && type==DEVICETYPE_NONE);
}


/**
 * \brief Check if device is a OneWire device.
 *
 * @param hardware - Hardware device to check
 * @returns `true` if device is OneWire, `false` otherwise
 */
inline bool isOneWire(DeviceHardware hardware) {
	return hardware==DEVICE_HARDWARE_ONEWIRE_TEMP;
}

/**
 * \brief Check if device is a Digital Pin device.
 *
 * @param hardware - Hardware device to check
 * @returns `true` if device is a digital pin, `false` otherwise
 */
inline bool isDigitalPin(DeviceHardware hardware) {
	return hardware==DEVICE_HARDWARE_PIN;
}

extern DeviceType deviceType(DeviceFunction id);


/**
 * \brief Determines where devices belongs, based on its function.
 *
 * @param id - Device Function
 */
inline DeviceOwner deviceOwner(DeviceFunction id) {
	return id==0 ? DEVICE_OWNER_NONE : id>=DEVICE_BEER_FIRST ? DEVICE_OWNER_BEER : DEVICE_OWNER_CHAMBER;
}


/**
 * \brief Provides a single alternative value for a given definition point in a device.
 */
struct DeviceAlternatives {
	enum AlternativeType {
		DA_PIN,
    DA_ADDRESS,
    DA_PIO,
    DA_INVERT,
    DA_BOOLVALUE
	};
	AlternativeType type;
	union {
		uint8_t pinNr;					// type == DA_PIN
		uint8_t pio;					// type == DA_PIO
		DeviceAddress address;			// type == DA_ADDRESS
		bool invert;					// type == DA_INVERT
		bool boolValue;					// type == DA_BOOLVALUE
	};

};


/**
 * \brief Function pointer for enumerate device callback
 *
 * @see DeviceManager::enumerateOneWireDevices
 * @see DeviceManager::enumeratePinDevices
 * @see DeviceManager::enumerateInkbirdDevices
 * @see DeviceManager::enumerateTiltDevices
 */
typedef void (*EnumDevicesCallback)(DeviceConfig*, void* pv, JsonDocument* doc);

struct DeviceOutput
{
	device_slot_t	slot;
	char value[10];
};

/**
 * \brief Control structure used by methods to limit/filter processed devices.
 *
 * Various enumerate methods use the DeviceDisplay structure to control which devices are processed.
 * @see DeviceManager::enumDevice
 * @see DeviceManager::UpdateDeviceState
 */
struct DeviceDisplay {
	/**
	 * \brief Constructor
	 */
	DeviceDisplay() : id(-1), value(-1), write(-1), empty(0) {};

	int8_t id;		//!< -1 for all devices, >=0 for specific device
	int8_t value;	//!< set value
	int8_t write;	//!< write value
	int8_t empty;	//!< show unused devices when id==-1, default is 0
};


/**
 * \brief Hardware device definition.
 */
struct DeviceDefinition {
	int8_t id=-1;
	int8_t chamber=0;
	int8_t beer=0;
	int8_t deviceFunction=0;
	int8_t deviceHardware=0;
	int8_t pinNr=0;
	int8_t invert=0;
	int8_t pio=0;
	int8_t deactivate=0;
	int8_t calibrationAdjust=0;
	DeviceAddress address={0xFF};	// This first byte means that no address was given
#ifdef HAS_BLUETOOTH
	NimBLEAddress btAddress;
#endif

#ifdef EXTERN_SENSOR_ACTUATOR_SUPPORT
	char tplink_mac[18];
	char tplink_child_id[3];
#endif

};


/**
 * \brief Hardware filter definition
 */
struct EnumerateHardware
{
	int8_t hardware = -1;	//<! Restrict the types of devices requested
	int8_t pin = -1;		//<! Pin to search
	int8_t values = 0;		//<! Fetch values for the devices.
	int8_t unused = 0;		//<! 0 don't care about unused state, 1 unused only.
	int8_t function = 0;	//<! Restrict to devices that can be used with this function
};

/**
 * Reads or writes a value to a device.
 */
void UpdateDeviceState(DeviceDisplay& dd, DeviceConfig& dc, char* val);


/**
 * \brief Manage the different hardware devices that can be attached.
 *
 * Gives a common interface for interacting with different hardware types.
 */
class DeviceManager
{
public:

	bool isDefaultTempSensor(BasicTempSensor* sensor);

	int8_t enumerateActuatorPins(uint8_t offset)
	{
#if BREWPI_ACTUATOR_PINS
#if BREWPI_STATIC_CONFIG<=BREWPI_SHIELD_REV_A
		switch (offset) {
			case 0: return heatingPin;
			case 1: return coolingPin;
			default:
				return -1;
		}
#elif BREWPI_STATIC_CONFIG>=BREWPI_SHIELD_REV_C
		switch (offset) {
			case 0: return actuatorPin1;
			case 1: return actuatorPin2;
			case 2: return actuatorPin3;
			case 3: return actuatorPin4;
			default: return -1;
		}
#endif			
#endif
		return -1;
	}

	int8_t enumerateSensorPins(uint8_t offset) {
#if BREWPI_SENSOR_PINS
		if (offset==0)
			return doorPin;
#endif
		return -1;
	}

	/**
   * Enumerates the OneWire bus pins.
	 */
	int8_t enumOneWirePins(uint8_t offset) {
		if (offset == 0)
			return oneWirePin;
		return -1;
	}

	static void setupUnconfiguredDevices();
	static void preloadActuatorPins();

	/**
	 * \brief Determines if the given device config is complete.
	 */
	static bool firstUndefinedAlternative(DeviceConfig& config, DeviceAlternatives& alternatives);


	static void installDevice(DeviceConfig& config);

	static void uninstallDevice(DeviceConfig& config);

	static DeviceConfig updateDeviceDefinition(DeviceDefinition dev);
	static void serializeJsonDevice(JsonDocument&, device_slot_t slot, DeviceConfig& config, const char* value);

	static bool isDeviceValid(DeviceConfig& config, DeviceConfig& original, int8_t deviceIndex);

	static void enumerateHardware(JsonDocument& doc, EnumerateHardware spec);
	static void enumerateHardware(JsonDocument& doc);
	static void readJsonIntoHardwareSpec(EnumerateHardware&);
	static DeviceDefinition readJsonIntoDeviceDef(const JsonDocument& doc);

	static bool enumDevice(DeviceDisplay& dd, DeviceConfig& dc, uint8_t idx);

	static void listDevices(JsonDocument& doc);
	static void rawDeviceValues(JsonDocument& doc);

	static bool initOneWireBuses();

private:
	static void enumerateOneWireDevices(EnumerateHardware& h, EnumDevicesCallback callback, JsonDocument* doc);
	static void enumeratePinDevices(EnumerateHardware& h, EnumDevicesCallback callback, JsonDocument* doc);
#ifdef HAS_BLUETOOTH
	static void enumerateInkbirdDevices(EnumerateHardware& h, EnumDevicesCallback callback, JsonDocument* doc);
	static void enumerateTiltDevices(EnumerateHardware& h, EnumDevicesCallback callback, JsonDocument* doc);
#endif
#ifdef EXTERN_SENSOR_ACTUATOR_SUPPORT
	static void enumerateTplinkDevices(EnumerateHardware& h, EnumDevicesCallback callback, JsonDocument* doc);
#endif

	static void enumerateInstalledDevices(EnumerateHardware& h, JsonDocument& doc);

	static void outputEnumeratedDevices(DeviceConfig* config, void* pv, JsonDocument* doc);
	static void handleEnumeratedDevice(DeviceConfig config, EnumerateHardware& h, EnumDevicesCallback callback, JsonDocument* doc);
	static void readTempSensorValue(DeviceHardware hw_type, DeviceConfig::Hardware hw, char* out);
	static void outputRawDeviceValue(DeviceConfig* config, void* pv, JsonDocument* doc);

  	static void readJsonIntoDeviceDisplay(DeviceDisplay&);

	static void updateInstalledDevice(DeviceConfig& config, DeviceConfig& original, uint8_t slot);

	static void* createDevice(DeviceConfig& config, DeviceType dc);
	static void* createOneWireGPIO(DeviceConfig& config, DeviceType dt);

	/**
	 * \brief Check whether the given pin hosts the managed OneWire bus.
	 * Used by isDeviceValid() to validate configured OneWire sensor pins.
	 */
	static bool isValidOneWirePin(uint8_t pin);

};


/**
 * A global instance of DeviceManager
 */
extern DeviceManager deviceManager;
/** @} */
