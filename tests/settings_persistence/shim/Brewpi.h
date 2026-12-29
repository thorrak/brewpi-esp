#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace Config { namespace EepromFormat { constexpr int MAX_DEVICES = 20; } }

inline size_t test_strlcpy(char* dest, const char* src, size_t size) {
    const size_t length = std::strlen(src);
    if (size) {
        const size_t count = length < size - 1 ? length : size - 1;
        std::memcpy(dest, src, count);
        dest[count] = '\0';
    }
    return length;
}
#undef strlcpy
#define strlcpy test_strlcpy
