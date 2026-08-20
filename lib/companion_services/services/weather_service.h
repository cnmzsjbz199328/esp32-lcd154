#pragma once

#include <atomic>
#include <stdint.h>

#include "core/weather_data.h"

#if defined(ARDUINO)
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#endif

namespace companion {
namespace services {

// WeatherService owns the network wait on a worker task. The UI only calls
// update()/consume(), so DNS/TLS/HTTP cannot occupy the render loop.
class WeatherService {
public:
    WeatherService() = default;

    void begin();
    void update(bool wifi_connected);
    bool consume(core::WeatherData& out);
    bool busy() const { return m_busy.load(std::memory_order_acquire); }
    bool available() const { return m_started.load(std::memory_order_acquire); }

private:
    void request_if_due(bool wifi_connected);
    void run_task();
    bool fetch_once(const char* city, core::WeatherData& out);

    std::atomic<bool> m_busy{false};
    std::atomic<bool> m_started{false};
    std::atomic<bool> m_start_failed{false};
    std::atomic<uint32_t> m_request_seq{0};
    std::atomic<uint32_t> m_done_seq{0};
    uint32_t m_consumed_seq{0};
    uint32_t m_last_request_ms{0};
    char m_city[24]{"Adelaide"};
    bool m_publish{false};
    core::WeatherData m_result{};

#if defined(ARDUINO)
    void* m_task{nullptr};
    SemaphoreHandle_t m_result_mutex{nullptr};
#endif
};

}  // namespace services
}  // namespace companion
