#pragma once

// newlib (which the firmware is built against) provides strlcpy/strlcat. Not every host libc does.
#include <cstddef>
#include <cstring>

inline size_t native_strlcpy(char *dest, const char *src, size_t size) {
    const size_t length = strlen(src);
    if (size > 0) {
        const size_t copy = length < size - 1 ? length : size - 1;
        memcpy(dest, src, copy);
        dest[copy] = '\0';
    }
    return length;
}

inline size_t native_strlcat(char *dest, const char *src, size_t size) {
    const size_t length = strnlen(dest, size);
    if (length == size) return size + strlen(src);
    return length + native_strlcpy(dest + length, src, size - length);
}

#define strlcpy native_strlcpy
#define strlcat native_strlcat
