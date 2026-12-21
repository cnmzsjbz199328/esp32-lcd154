// gemini::os on this board: FreeRTOS (ESP-IDF 4.4 via Arduino-ESP32 2.0.17).
// See lib/gemini_core/gemini/os_port.h; tests/gemini/os_std.cpp is the PC twin.
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <new>

#include "gemini/os_port.h"

namespace gemini {
namespace os {

namespace {

// Queue contents live in PSRAM: the internal RAM is kept for TLS, which needs
// about 45 KB of it while connecting.
struct QueueImpl {
    StaticQueue_t control;
    uint8_t* storage;
    QueueHandle_t handle;
};

struct TaskImpl {
    TaskHandle_t handle;
    void (*entry)(void*);
    void* arg;
    std::atomic<bool> done;
};

void taskMain(void* param)
{
    auto* task = static_cast<TaskImpl*>(param);
    task->entry(task->arg);
    task->done = true;
    // Deleted by join(), not by itself: a task that deletes itself keeps its
    // stack until the idle task runs, and that memory is wanted back at once.
    for (;;) vTaskSuspend(nullptr);
}

}  // namespace

uint32_t nowMs()
{
    return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

void sleepMs(uint32_t ms)
{
    vTaskDelay(ms ? pdMS_TO_TICKS(ms) : 1);
}

void randomBytes(void* out, std::size_t length)
{
    esp_fill_random(out, length);
}

void logLine(const char* format, ...)
{
    char line[160];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    Serial.println(line);
}

Queue::Queue(unsigned length, std::size_t item_size)
{
    auto* queue = new (std::nothrow) QueueImpl{};
    if (!queue) return;
    queue->storage = static_cast<uint8_t*>(heap_caps_malloc(length * item_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!queue->storage) {
        delete queue;
        return;
    }
    queue->handle = xQueueCreateStatic(length, item_size, queue->storage, &queue->control);
    if (!queue->handle) {
        heap_caps_free(queue->storage);
        delete queue;
        return;
    }
    _impl = queue;
}

Queue::~Queue()
{
    auto* queue = static_cast<QueueImpl*>(_impl);
    if (!queue) return;
    vQueueDelete(queue->handle);
    heap_caps_free(queue->storage);
    delete queue;
}

bool Queue::send(const void* item, uint32_t wait_ms)
{
    auto* queue = static_cast<QueueImpl*>(_impl);
    return queue && xQueueSend(queue->handle, item, pdMS_TO_TICKS(wait_ms)) == pdTRUE;
}

bool Queue::receive(void* item, uint32_t wait_ms)
{
    auto* queue = static_cast<QueueImpl*>(_impl);
    return queue && xQueueReceive(queue->handle, item, pdMS_TO_TICKS(wait_ms)) == pdTRUE;
}

void Queue::reset()
{
    auto* queue = static_cast<QueueImpl*>(_impl);
    if (queue) xQueueReset(queue->handle);
}

unsigned Queue::waiting() const
{
    auto* queue = static_cast<QueueImpl*>(_impl);
    return queue ? static_cast<unsigned>(uxQueueMessagesWaiting(queue->handle)) : 0;
}

Task::~Task()
{
    join();
}

bool Task::start(const char* name, uint32_t stack_bytes, int priority, void (*entry)(void*), void* arg)
{
    if (_impl) return false;
    auto* task = new (std::nothrow) TaskImpl{};
    if (!task) return false;
    task->entry = entry;
    task->arg   = arg;
    task->done  = false;
    // Core 0: the Arduino loop (UI, audio arbitration) runs on core 1.
    if (xTaskCreatePinnedToCore(taskMain, name, stack_bytes, task, priority, &task->handle, 0) != pdPASS) {
        delete task;
        return false;
    }
    _impl = task;
    return true;
}

void Task::join()
{
    auto* task = static_cast<TaskImpl*>(_impl);
    if (!task) return;
    while (!task->done || eTaskGetState(task->handle) != eSuspended) vTaskDelay(1);
    vTaskDelete(task->handle);
    delete task;
    _impl = nullptr;
}

}  // namespace os
}  // namespace gemini
