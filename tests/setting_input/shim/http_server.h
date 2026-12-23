#pragma once
#include "JsonKeys.h"
#include "SettingLoader.h"

struct Logger {
    template <typename... Args> void info(const char*, Args...) {}
    template <typename... Args> void notice(const char*, Args...) {}
    template <typename... Args> void warning(const char*, Args...) {}
    template <typename... Args> void error(const char*, Args...) {}
};
extern Logger Log;
bool processUpdateModeJson(const JsonDocument& json, bool triggerUpstreamUpdate);
bool processControlConstantsJson(const JsonDocument& json, bool triggerUpstreamUpdate);
