#pragma once
#include <ArduinoJson.h>
#include <cstdio>
#include <string>

struct PiLink {
    std::string incoming, output, beer_note, fridge_note;
    void receiveJsonMessage(JsonDocument& doc) { deserializeJson(doc, incoming); }
    void sendStateNotification(const char* beer = nullptr, const char* fridge = nullptr) {
        beer_note = beer ? beer : "";
        fridge_note = fridge ? fridge : "";
    }
    template <typename... Args> void print_fmt(const char* format, Args... args) {
        char text[128];
        std::snprintf(text, sizeof(text), format, args...);
        output += text;
    }
    void printNewLine() { output += '\n'; }
};
extern PiLink piLink;
