#pragma once
#include "Config.h"
#include <ArduinoJson.h>
bool bp_wifi_is_connected();
void bp_wifi_disconnect(bool erase_credentials);
