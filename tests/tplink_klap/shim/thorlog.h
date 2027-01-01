#pragma once

#include <cstdarg>
#include <cstdio>
#include <cstdlib>

// Set KLAP_TEST_LOG to see what the firmware would have logged
struct NativeLog {
    void info(const char *format, ...) { va_list args; va_start(args, format); print(format, args); va_end(args); }
    void warning(const char *format, ...) { va_list args; va_start(args, format); print(format, args); va_end(args); }
    void error(const char *format, ...) { va_list args; va_start(args, format); print(format, args); va_end(args); }

private:
    void print(const char *format, va_list args) {
        if (getenv("KLAP_TEST_LOG")) vfprintf(stderr, format, args);
    }
};

inline NativeLog Log;
