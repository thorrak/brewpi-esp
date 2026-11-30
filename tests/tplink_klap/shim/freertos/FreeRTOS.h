#pragma once

// Just enough of FreeRTOS (queues, a mutex, tasks) for the TP-Link worker, built on the C++ standard library.

#include "../native_compat.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

using BaseType_t = int;
using TickType_t = uint32_t;  // Milliseconds, here

constexpr BaseType_t pdTRUE = 1;
constexpr BaseType_t pdFALSE = 0;
constexpr BaseType_t pdPASS = 1;
constexpr TickType_t portMAX_DELAY = 0xffffffffu;

inline TickType_t pdMS_TO_TICKS(uint32_t ms) { return ms; }
