#pragma once

#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

// The UI requests shutdown only when playback is idle. Each worker parks at
// its idle loop, outside source/decoder calls and locks, before it is deleted.
// Keeping the task alive until then avoids freeing a stack still in use.
class DecoderShutdown
{
public:
    void request() { m_requested.store(true, std::memory_order_release); }
    bool requested() const { return m_requested.load(std::memory_order_acquire); }

    void park_if_requested(bool feeder)
    {
        if (!requested()) return;
        (feeder ? m_feed_parked : m_decode_parked).store(true, std::memory_order_release);
        for (;;) vTaskSuspend(nullptr);
    }

    bool parked(TaskHandle_t decoder, TaskHandle_t feeder) const
    {
        return m_decode_parked.load(std::memory_order_acquire) &&
               m_feed_parked.load(std::memory_order_acquire) &&
               eTaskGetState(decoder) == eSuspended && eTaskGetState(feeder) == eSuspended;
    }

    void reset()
    {
        m_decode_parked.store(false, std::memory_order_release);
        m_feed_parked.store(false, std::memory_order_release);
        m_requested.store(false, std::memory_order_release);
    }

private:
    std::atomic<bool> m_requested{false};
    std::atomic<bool> m_decode_parked{false};
    std::atomic<bool> m_feed_parked{false};
};
