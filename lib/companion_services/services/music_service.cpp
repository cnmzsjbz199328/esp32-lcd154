#include "services/music_service.h"

#include <stdio.h>
#include <string.h>

#include "net/json_scan.h"
#include "services/backend_config.h"
#include "services/http_json.h"

#if defined(ARDUINO)
#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>

#include "net/http_transport.h"
#endif

namespace companion {
namespace services {

namespace {

// One HTTPS search to the Worker, verified handshake included, runs on this
// stack; its low-water mark is logged after every search.
constexpr uint32_t TASK_STACK_BYTES = 8192;

#if defined(ARDUINO)
void log_stack()
{
    Serial.printf("[companion/music] stack_hwm=%u/%u\n",
                  static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)),
                  static_cast<unsigned>(TASK_STACK_BYTES));
}
#endif

bool url_encode_query(const char* input, char* output, size_t capacity)
{
    if (!input || !output || capacity == 0) return false;
    static const char hex[] = "0123456789ABCDEF";
    size_t used = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(input); *p; ++p) {
        const bool unreserved = (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
                                (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' ||
                                *p == '.' || *p == '~';
        const size_t needed = unreserved ? 1 : 3;
        if (used + needed + 1 > capacity) return false;
        if (unreserved) output[used++] = static_cast<char>(*p);
        else {
            output[used++] = '%';
            output[used++] = hex[*p >> 4];
            output[used++] = hex[*p & 0x0F];
        }
    }
    output[used] = '\0';
    return used > 0;
}

}  // namespace

void MusicService::begin()
{
    if (m_started.load(std::memory_order_acquire) ||
        m_start_failed.load(std::memory_order_acquire)) return;
#if defined(ARDUINO)
    m_mutex = xSemaphoreCreateMutex();
    if (!m_mutex) {
        Serial.println("[companion/music] mutex creation failed");
        m_start_failed.store(true, std::memory_order_release);
        return;
    }
    TaskHandle_t task = nullptr;
    const BaseType_t created = xTaskCreatePinnedToCore(
        [](void* arg) { static_cast<MusicService*>(arg)->run_task(); },
        "companion_music", TASK_STACK_BYTES, this, 1, &task, 0);
    if (created != pdPASS || !task) {
        Serial.println("[companion/music] task creation failed");
        vSemaphoreDelete(m_mutex);
        m_mutex = nullptr;
        m_start_failed.store(true, std::memory_order_release);
        return;
    }
    m_task = task;
#endif
    m_started.store(true, std::memory_order_release);
}

void MusicService::requestSearch(const char* query)
{
    if (!query || query[0] == '\0') return;
    if (!m_started.load(std::memory_order_acquire)) begin();
    if (!m_started.load(std::memory_order_acquire)) return;
#if defined(ARDUINO)
    if (!m_mutex || xSemaphoreTake(m_mutex, pdMS_TO_TICKS(20)) != pdTRUE) return;
#endif
    core::copyFixed(m_query, sizeof(m_query), query);
#if defined(ARDUINO)
    xSemaphoreGive(m_mutex);
#endif
    m_request_seq.fetch_add(1, std::memory_order_acq_rel);
}

bool MusicService::consume(core::MusicTrackItem items[core::MUSIC_MAX_RESULTS],
                           size_t& count, core::MusicError& error)
{
    const uint32_t done = m_done_seq.load(std::memory_order_acquire);
    if (done == m_consumed_seq) return false;
#if defined(ARDUINO)
    if (!m_mutex || xSemaphoreTake(m_mutex, pdMS_TO_TICKS(20)) != pdTRUE) return false;
#endif
    count = m_result_count;
    error = m_error;
    for (size_t i = 0; i < count; ++i) items[i] = m_results[i];
#if defined(ARDUINO)
    xSemaphoreGive(m_mutex);
#endif
    m_consumed_seq = done;
    return true;
}

void MusicService::run_task()
{
#if defined(ARDUINO)
    for (;;) {
        const uint32_t requested = m_request_seq.load(std::memory_order_acquire);
        if (requested == m_done_seq.load(std::memory_order_acquire)) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        char query[sizeof(m_query)]{};
        if (m_mutex && xSemaphoreTake(m_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
            core::copyFixed(query, sizeof(query), m_query);
            xSemaphoreGive(m_mutex);
        }
        m_busy.store(true, std::memory_order_release);
        core::MusicTrackItem results[core::MUSIC_MAX_RESULTS]{};
        size_t count = 0;
        core::MusicError error = core::MusicError::NONE;
        fetch_once(query, results, count, error);
        if (m_mutex && xSemaphoreTake(m_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
            m_result_count = count;
            m_error = error;
            for (size_t i = 0; i < count; ++i) m_results[i] = results[i];
            xSemaphoreGive(m_mutex);
            m_done_seq.store(requested, std::memory_order_release);
        }
        m_busy.store(false, std::memory_order_release);
    }
#endif
}

void MusicService::fetch_once(const char* query, core::MusicTrackItem* items,
                              size_t& count, core::MusicError& error)
{
    count = 0;
    error = core::MusicError::SEARCH_FAILED;
#if defined(ARDUINO)
    if (!query || query[0] == '\0' || WiFi.status() != WL_CONNECTED) return;
    char encoded[sizeof(m_query) * 3]{};
    char url[320]{};
    if (!url_encode_query(query, encoded, sizeof(encoded))) return;
    const int n = snprintf(url, sizeof(url), "%s/api/music/search?q=%s",
                           backend_base_url(), encoded);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(url)) return;

    net::HttpTransport transport;  // declared first: outlives `http`
    HTTPClient http;
    if (!transport.begin(http, url)) return;
    http.setConnectTimeout(3000);
    http.setTimeout(10000);
    const int code = transport.get(http, "companion/music");
    if (code != HTTP_CODE_OK) {
        Serial.printf("[companion/music] GET failed (%d)\n", code);
        http.end();
        log_stack();
        return;
    }
    const String payload = http.getString();
    http.end();
    log_stack();
    bool success = false;
    if (!detail::json_bool(payload.c_str(), "success", success) || !success) {
        error = core::MusicError::NO_RESULTS;
        return;
    }
    for (size_t i = 0; i < core::MUSIC_MAX_RESULTS; ++i) {
        const char* begin = nullptr;
        const char* end = nullptr;
        if (!net::find_json_array_element(payload.c_str(), "tracks", i, begin, end)) break;
        core::MusicTrackItem item{};
        net::extract_json_string_in(begin, end, "name", item.title, sizeof(item.title));
        net::extract_json_string_in(begin, end, "artist", item.artist, sizeof(item.artist));
        net::extract_json_string_in(begin, end, "streamUrl", item.streamUrl, sizeof(item.streamUrl));
        int32_t duration = 0;
        if (net::extract_json_int_in(begin, end, "durationSec", duration) && duration > 0) {
            item.durationSec = static_cast<uint16_t>(duration > 65535 ? 65535 : duration);
        }
        if (item.streamUrl[0] != '\0') items[count++] = item;
    }
    error = count > 0 ? core::MusicError::NONE : core::MusicError::NO_RESULTS;
#else
    (void)query;
    (void)items;
#endif
}

}  // namespace services
}  // namespace companion
