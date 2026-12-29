#pragma once
#include "JsonKeys.h"
#include "http_server.h"

struct Logger { void warning(const char*) {} };
extern Logger Log;
namespace WaterTest { bool controlOwned(); }
bool processDeviceUpdateJson(const JsonDocument& json, bool triggerUpstreamUpdate);
