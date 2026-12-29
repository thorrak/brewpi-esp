#pragma once
#include "JsonKeys.h"
#include "SettingLoader.h"
#include "thorlog.h"

bool processUpdateModeJson(const JsonDocument& json, bool triggerUpstreamUpdate);
bool processControlConstantsJson(const JsonDocument& json, bool triggerUpstreamUpdate);
