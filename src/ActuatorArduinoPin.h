/* 
 * File:   ArduinoActuator.h
 * Author: mat
 *
 * Created on 19 August 2013, 20:32
 */

#pragma once

#include "Actuator.h"
#include <driver/gpio.h>

class DigitalPinActuator ACTUATOR_BASE_CLASS_DECL
{
	private:
	bool invert;
	uint8_t pin;
	bool active = false;
	public:
	DigitalPinActuator(uint8_t pin, bool invert) {
		this->invert = invert;
		this->pin = pin;
		setActive(false);
		gpio_set_direction((gpio_num_t)pin, GPIO_MODE_OUTPUT);
	}
	
	void setActive(bool active_setting);
	
	bool isActive() { return active; }
};
