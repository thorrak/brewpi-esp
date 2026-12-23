#pragma once
struct HostLog {
    template<typename... Args> void error(const char*, Args...) {}
    template<typename... Args> void warning(const char*, Args...) {}
    template<typename... Args> void notice(const char*, Args...) {}
};
inline HostLog Log;
