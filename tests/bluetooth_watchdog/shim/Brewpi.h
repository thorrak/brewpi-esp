#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using long_temperature = int32_t;
extern uint64_t native_now_us;
inline int64_t esp_timer_get_time() { return static_cast<int64_t>(native_now_us); }
