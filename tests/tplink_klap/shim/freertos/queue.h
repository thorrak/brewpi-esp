#pragma once

#include "FreeRTOS.h"

struct NativeQueue {
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<std::vector<uint8_t>> items;
    size_t capacity;
    size_t item_size;
};
using QueueHandle_t = NativeQueue *;

inline QueueHandle_t xQueueCreate(size_t capacity, size_t item_size) {
    NativeQueue *queue = new NativeQueue();
    queue->capacity = capacity;
    queue->item_size = item_size;
    return queue;
}

inline BaseType_t xQueueSend(QueueHandle_t queue, const void *item, TickType_t) {
    std::lock_guard<std::mutex> lock(queue->mutex);
    if (queue->items.size() >= queue->capacity) return pdFALSE;
    const uint8_t *bytes = static_cast<const uint8_t *>(item);
    queue->items.emplace_back(bytes, bytes + queue->item_size);
    queue->ready.notify_one();
    return pdTRUE;
}

inline BaseType_t xQueueReceive(QueueHandle_t queue, void *item, TickType_t wait_ms) {
    std::unique_lock<std::mutex> lock(queue->mutex);
    if (!queue->ready.wait_for(lock, std::chrono::milliseconds(wait_ms), [queue] { return !queue->items.empty(); }))
        return pdFALSE;
    memcpy(item, queue->items.front().data(), queue->item_size);
    queue->items.pop_front();
    return pdTRUE;
}
