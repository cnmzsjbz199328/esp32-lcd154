#pragma once

#include <atomic>
#include <stdint.h>

#include "core/radio_preset.h"
#include "net/http_stream.h"

#if defined(ARDUINO)
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#endif

namespace companion {
namespace services {

struct RadioResolveResult {
    uint32_t request_seq{0};
    core::RadioError error{core::RadioError::RESOLVE_FAILED};
    char preset_id[32]{};
    char stream_url[net::MAX_URL_LEN]{};
    char episode_title[96]{};
};

// Resolves radio presets away from the UI loop. Streaming is deliberately not
// part of this phase; the resolved URL is handed to the platform coordinator
// and will become the input to the shared decoder task in the playback phase.
class RadioTask {
public:
    void begin();
    uint32_t requestResolve(const char* preset_id);
    bool consume(RadioResolveResult& result);
    bool available() const { return m_started.load(std::memory_order_acquire); }

private:
    // Holds one HTTPS resolve to the Worker, handshake included. 6144 B
    // tripped the stack canary on hardware (Phase A). Low-water mark is logged
    // as "[companion/radio] stack_hwm=" after every resolve.
    static constexpr uint32_t TASK_STACK_BYTES = 8192;

    void run_task();
    void resolve_once(const char* preset_id, RadioResolveResult& result);

    std::atomic<bool> m_started{false};
    std::atomic<bool> m_start_failed{false};
    std::atomic<uint32_t> m_request_seq{0};
    std::atomic<uint32_t> m_done_seq{0};
    uint32_t m_consumed_seq{0};
    char m_preset_id[32]{};
    RadioResolveResult m_result{};

#if defined(ARDUINO)
    void* m_task{nullptr};
    SemaphoreHandle_t m_mutex{nullptr};
#endif
};

}  // namespace services
}  // namespace companion
