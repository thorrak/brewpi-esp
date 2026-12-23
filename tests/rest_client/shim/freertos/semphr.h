#pragma once
struct StaticSemaphore_t {};
typedef StaticSemaphore_t* SemaphoreHandle_t;
inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* storage) { return storage; }
inline bool xSemaphoreTake(SemaphoreHandle_t, unsigned) { return true; }
inline bool xSemaphoreGive(SemaphoreHandle_t) { return true; }
