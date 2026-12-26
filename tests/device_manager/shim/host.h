#pragma once
// Included before everything else. Clock, logging and string helpers that ESP-IDF supplies.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>
#include <sys/wait.h>
// The firmware has a global called wait, which is a function on the host.
#define wait firmware_wait

namespace Host { inline uint64_t now_us = 0; }
inline int64_t esp_timer_get_time() { return Host::now_us; }

inline size_t host_strlcpy(char* dest, const char* src, size_t size) {
    const size_t length = std::strlen(src);
    if (size) {
        const size_t count = length < size - 1 ? length : size - 1;
        std::memcpy(dest, src, count);
        dest[count] = '\0';
    }
    return length;
}
#undef strlcpy
#define strlcpy host_strlcpy
