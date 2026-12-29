#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define logDebug(...) ((void)0)

namespace Config { namespace TempFormat {
constexpr auto tempDecimals = 1;
constexpr auto fixedPointDecimals = 3;
constexpr auto tempDiffDecimals = 3;
constexpr auto bufferLen = 12;
} }

inline size_t test_strlcpy(char* dest, const char* src, size_t size) {
    const size_t length = std::strlen(src);
    if (size) {
        const size_t count = length < size - 1 ? length : size - 1;
        std::memcpy(dest, src, count);
        dest[count] = '\0';
    }
    return length;
}
inline size_t test_strlcat(char* dest, const char* src, size_t size) {
    const size_t used = std::strlen(dest);
    return used + test_strlcpy(dest + used, src, size - used);
}
#undef strlcpy
#undef strlcat
#define strlcpy test_strlcpy
#define strlcat test_strlcat
