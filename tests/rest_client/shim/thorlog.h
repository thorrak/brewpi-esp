#pragma once
#include <cassert>
#include <type_traits>

// Prints nothing, but rejects a null string, which newlib may not survive.
struct HostLog {
    int warnings = 0;
    template<typename T> static void check(T value) {
        if constexpr (std::is_same_v<T, const char*> || std::is_same_v<T, char*>) assert(value != nullptr);
    }
    template<typename... Args> void error(const char* text, Args... args) { check(text); (check(args), ...); }
    template<typename... Args> void warning(const char* text, Args... args) { check(text); (check(args), ...); warnings++; }
    template<typename... Args> void info(const char* text, Args... args) { check(text); (check(args), ...); }
    template<typename... Args> void verbose(const char* text, Args... args) { check(text); (check(args), ...); }
    void warningln(const char* text) { check(text); warnings++; }
    void infoln(const char* text) { check(text); }
    void verboseln(const char* text) { check(text); }
};
extern HostLog Log;
