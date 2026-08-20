#pragma once

#include <atomic>
#include <stddef.h>
#include <stdint.h>

#include "core/music_track.h"

#if defined(ARDUINO)
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#endif

namespace companion {
namespace services {

class MusicService {
public:
    void begin();
    void requestSearch(const char* query);
    bool consume(core::MusicTrackItem items[core::MUSIC_MAX_RESULTS],
                 size_t& count, core::MusicError& error);
    bool available() const { return m_started.load(std::memory_order_acquire); }

private:
    void run_task();
    void fetch_once(const char* query, core::MusicTrackItem* items,
                    size_t& count, core::MusicError& error);

    std::atomic<bool> m_started{false};
    std::atomic<bool> m_start_failed{false};
    std::atomic<bool> m_busy{false};
    std::atomic<uint32_t> m_request_seq{0};
    std::atomic<uint32_t> m_done_seq{0};
    uint32_t m_consumed_seq{0};
    char m_query[64]{};
    core::MusicTrackItem m_results[core::MUSIC_MAX_RESULTS]{};
    size_t m_result_count{0};
    core::MusicError m_error{core::MusicError::NONE};

#if defined(ARDUINO)
    void* m_task{nullptr};
    SemaphoreHandle_t m_mutex{nullptr};
#endif
};

}  // namespace services
}  // namespace companion
