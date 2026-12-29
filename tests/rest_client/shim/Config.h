#pragma once
#include <cstddef>
#include <cstring>

#define BREWPI_BOARD '3'
#define FIRMWARE_REVISION "test"
#define TEMP_CONTROL_STATIC 1
#define OPTIMIZE_GLOBAL 0

namespace Config {
namespace EepromFormat { constexpr int MAX_DEVICES = 20; }
namespace TempFormat {
constexpr int bufferLen = 12;
constexpr int tempDecimals = 1;
constexpr int tempDiffDecimals = 3;
constexpr int fixedPointDecimals = 3;
}
}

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
#undef strlcat
#define strlcat(dest, src, size) \
    test_strlcpy((dest) + std::strlen(dest), (src), (size) - std::strlen(dest))
