#pragma once
#include <ArduinoJson.h>
#include "Brewpi.h"
#include "DeviceManager.h"
#include "DeviceNameManager.h"
#include "Logger.h"
struct HostPiLink {
    void print(const char*) {}
    void printNewLine() {}
    void printTemperatures(const char*, const char*) {}
    void receiveJsonMessage(JsonDocument&) {}
};
inline HostPiLink piLink;
