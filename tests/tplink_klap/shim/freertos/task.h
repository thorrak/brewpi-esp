#pragma once

#include "FreeRTOS.h"

using TaskHandle_t = std::thread *;

inline BaseType_t xTaskCreate(void (*entry)(void *), const char *, uint32_t, void *argument, int, TaskHandle_t *handle) {
    std::thread *thread = new std::thread(entry, argument);
    thread->detach();
    if (handle) *handle = thread;
    return pdPASS;
}

inline void vTaskDelete(TaskHandle_t) {}

void vTaskDelay(TickType_t ticks);  // Defined by the tests that need it
