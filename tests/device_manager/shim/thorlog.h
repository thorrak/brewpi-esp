#pragma once
struct HostLog {
    template<typename... Args> void error(const char*, Args...) {}
    unsigned warnings = 0;
    template<typename... Args> void warning(const char*, Args...) { ++warnings; }
    template<typename... Args> void notice(const char*, Args...) {}
};
inline HostLog Log;
