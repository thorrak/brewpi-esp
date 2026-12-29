#pragma once
#include <cstdint>
#include <string>

extern uint64_t native_now_us;
inline int64_t esp_timer_get_time() { return static_cast<int64_t>(native_now_us); }
