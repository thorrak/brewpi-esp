#pragma once
#include <cstddef>
#include <cstdint>

#define BREWPI_SIMULATE 0
#define BACKLIGHT_AUTO_OFF_PERIOD 0
#define IIC_SDA 21
#define IIC_SCL 22

inline bool toggleBacklight = false;
inline void esp_rom_delay_us(uint32_t) {}
