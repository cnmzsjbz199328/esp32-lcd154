#pragma once

#include <atomic>
#include <stdint.h>

#if defined(ARDUINO)
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#endif

namespace companion {
namespace services {

enum class DiagOutcome : uint8_t { TESTING = 0, OK, FAILED, SKIPPED };

struct DiagResult {
    uint8_t item{0};
    DiagOutcome outcome{DiagOutcome::FAILED};
    char detail[64]{};
};

// Runs a bounded diagnostic sweep away from the render loop. Results are
// consumed one row at a time by the platform coordinator.
class DiagService {
public:
    void begin();
    void request(bool wifi_connected);
    bool consume(DiagResult& result);
    bool running() const { return m_running.load(std::memory_order_acquire); }
    bool available() const { return m_started.load(std::memory_order_acquire); }

private:
    void run_task();
    void run_sweep(bool wifi_connected);

    std::atomic<bool> m_started{false};
    std::atomic<bool> m_start_failed{false};
    std::atomic<bool> m_running{false};
    std::atomic<uint32_t> m_request_seq{0};
    std::atomic<uint32_t> m_done_seq{0};
    uint32_t m_consumed_seq{0};
    std::atomic<bool> m_wifi_connected{false};
    DiagResult m_results[4]{};
    uint8_t m_result_count{0};
    uint8_t m_result_index{0};

#if defined(ARDUINO)
    void* m_task{nullptr};
    SemaphoreHandle_t m_result_mutex{nullptr};
#endif
};

}  // namespace services
}  // namespace companion
