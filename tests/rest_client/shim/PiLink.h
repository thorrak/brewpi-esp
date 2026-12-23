#pragma once
struct PiLink {
    template<typename... Args> void print_fmt(const char*, Args...) {}
    void print(const char*) {}
    void printNewLine() {}
    void sendStateNotification(const char* = nullptr, const char* = nullptr) {}
};
extern PiLink piLink;
