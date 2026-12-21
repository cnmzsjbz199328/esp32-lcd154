#include "services/radio_task.h"

#include <stdio.h>
#include <string.h>

#include "services/backend_config.h"

#if defined(ARDUINO)
#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>

#include "net/http_transport.h"
#endif

namespace companion {
namespace services {

void RadioTask::begin()
{
    if (m_started.load(std::memory_order_acquire) ||
        m_start_failed.load(std::memory_order_acquire)) return;
#if defined(ARDUINO)
    m_mutex = xSemaphoreCreateMutex();
    if (!m_mutex) {
        Serial.println("[companion/radio] mutex creation failed");
        m_start_failed.store(true, std::memory_order_release);
        return;
    }
    TaskHandle_t task = nullptr;
    const BaseType_t created = xTaskCreatePinnedToCore(
        [](void* arg) { static_cast<RadioTask*>(arg)->run_task(); },
        "companion_radio", TASK_STACK_BYTES, this, 1, &task, 0);
    if (created != pdPASS || !task) {
        Serial.println("[companion/radio] task creation failed");
        vSemaphoreDelete(m_mutex);
        m_mutex = nullptr;
        m_start_failed.store(true, std::memory_order_release);
        return;
    }
    m_task = task;
#endif
    m_started.store(true, std::memory_order_release);
}

uint32_t RadioTask::requestResolve(const char* preset_id)
{
    if (!preset_id || preset_id[0] == '\0') return 0;
    if (!m_started.load(std::memory_order_acquire)) begin();
    if (!m_started.load(std::memory_order_acquire)) return 0;
#if defined(ARDUINO)
    if (!m_mutex || xSemaphoreTake(m_mutex, pdMS_TO_TICKS(20)) != pdTRUE) return 0;
#endif
    const size_t length = strlen(preset_id);
    if (length + 1 > sizeof(m_preset_id)) {
#if defined(ARDUINO)
        xSemaphoreGive(m_mutex);
#endif
        return 0;
    }
    memcpy(m_preset_id, preset_id, length + 1);
#if defined(ARDUINO)
    xSemaphoreGive(m_mutex);
#endif
    return m_request_seq.fetch_add(1, std::memory_order_acq_rel) + 1;
}

bool RadioTask::consume(RadioResolveResult& result)
{
    const uint32_t done = m_done_seq.load(std::memory_order_acquire);
    if (done == m_consumed_seq) return false;
#if defined(ARDUINO)
    if (!m_mutex || xSemaphoreTake(m_mutex, pdMS_TO_TICKS(20)) != pdTRUE) return false;
#endif
    result = m_result;
#if defined(ARDUINO)
    xSemaphoreGive(m_mutex);
#endif
    m_consumed_seq = done;
    return true;
}

void RadioTask::run_task()
{
#if defined(ARDUINO)
    for (;;) {
        const uint32_t requested = m_request_seq.load(std::memory_order_acquire);
        if (requested == m_done_seq.load(std::memory_order_acquire)) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        char preset_id[sizeof(m_preset_id)]{};
        if (!m_mutex || xSemaphoreTake(m_mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        memcpy(preset_id, m_preset_id, sizeof(preset_id));
        xSemaphoreGive(m_mutex);

        RadioResolveResult result{};
        result.request_seq = requested;
        memcpy(result.preset_id, preset_id, sizeof(result.preset_id));
        resolve_once(preset_id, result);
        Serial.printf("[companion/radio] stack_hwm=%u/%u\n",
                      static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)),
                      static_cast<unsigned>(TASK_STACK_BYTES));

        if (!m_mutex || xSemaphoreTake(m_mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
            Serial.println("[companion/radio] result publication delayed");
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        m_result = result;
        xSemaphoreGive(m_mutex);
        m_done_seq.store(requested, std::memory_order_release);
    }
#endif
}

void RadioTask::resolve_once(const char* preset_id, RadioResolveResult& result)
{
    result.error = core::RadioError::RESOLVE_FAILED;
    result.stream_url[0] = '\0';
#if defined(ARDUINO)
    if (!preset_id || preset_id[0] == '\0') return;
    if (WiFi.status() != WL_CONNECTED) {
        Serial.printf("[companion/radio] resolve %s aborted: WiFi status=%d\n",
                      preset_id, static_cast<int>(WiFi.status()));
        result.error = core::RadioError::NO_NETWORK;
        return;
    }

    char request_url[net::MAX_URL_LEN]{};
    const int length = snprintf(request_url, sizeof(request_url),
                                "%s/api/radio/resolve?id=%s",
                                backend_base_url(), preset_id);
    if (length <= 0 || static_cast<size_t>(length) >= sizeof(request_url)) return;

    net::HttpTransport transport;  // declared first: outlives `http`
    HTTPClient http;
    if (!transport.begin(http, request_url)) {
        result.error = core::RadioError::SERVER_ERROR;
        return;
    }
    http.setConnectTimeout(3000);
    http.setTimeout(10000);
    const int code = transport.get(http, "companion/radio");
    if (code != HTTP_CODE_OK) {
        Serial.printf("[companion/radio] resolve GET failed (%d)\n", code);
        http.end();
        result.error = code == HTTPC_ERROR_READ_TIMEOUT ? core::RadioError::TIMEOUT : core::RadioError::SERVER_ERROR;
        return;
    }
    const String payload = http.getString();
    http.end();

    net::ResolveResult parsed{};
    if (!net::parse_resolve_response(payload.c_str(), backend_base_url(), parsed)) {
        Serial.printf("[companion/radio] resolve response rejected: %s\n", parsed.error);
        return;
    }
    memcpy(result.stream_url, parsed.url, sizeof(result.stream_url));
    memcpy(result.episode_title, parsed.episode_title, sizeof(result.episode_title));
    result.error = core::RadioError::NONE;
    Serial.printf("[companion/radio] resolved %s -> %s%s\n", preset_id,
                  result.stream_url, parsed.proxied ? " (proxied)" : "");
#else
    (void)preset_id;
#endif
}

}  // namespace services
}  // namespace companion
