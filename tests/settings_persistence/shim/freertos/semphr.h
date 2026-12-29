#pragma once
#include <mutex>
struct StaticSemaphore_t { std::mutex mutex; };
using SemaphoreHandle_t = StaticSemaphore_t*;
inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* storage) { return storage; }
inline int xSemaphoreTake(SemaphoreHandle_t handle, unsigned) { handle->mutex.lock(); return 1; }
inline int xSemaphoreGive(SemaphoreHandle_t handle) { handle->mutex.unlock(); return 1; }
