#pragma once

#include <cstddef>
#include <cstdint>
#include <random>

inline void esp_fill_random(void *buffer, size_t length) {
    static std::random_device source;
    uint8_t *bytes = static_cast<uint8_t *>(buffer);
    for (size_t i = 0; i < length; i++) bytes[i] = static_cast<uint8_t>(source());
}
