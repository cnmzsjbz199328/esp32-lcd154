#include "bsp_aac.h"

#if defined(BSP_AAC_MP4_PHASE2_PROBE) && BSP_AAC_MP4_PHASE2_PROBE

#include <Arduino.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <stdlib.h>
#include <string.h>

#include "net/http_stream_client.h"

namespace {

void *mp4_probe_malloc(size_t size)
{
    if (size == 0) size = 1;
    void *ptr = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!ptr) ptr = malloc(size);
    return ptr;
}

void *mp4_probe_calloc(size_t count, size_t size)
{
    const size_t bytes = count * size;
    void *ptr = mp4_probe_malloc(bytes);
    if (ptr) memset(ptr, 0, bytes);
    return ptr;
}

void *mp4_probe_realloc(void *ptr, size_t size)
{
    if (size == 0) size = 1;
    void *next = heap_caps_realloc(ptr, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!next) next = realloc(ptr, size);
    return next;
}

void mp4_probe_free(void *ptr)
{
    free(ptr);
}

}  // namespace

#define malloc mp4_probe_malloc
#define calloc mp4_probe_calloc
#define realloc mp4_probe_realloc
#define free mp4_probe_free
#define MINIMP4_IMPLEMENTATION
#include "minimp4/minimp4.h"
#undef MINIMP4_IMPLEMENTATION
#undef malloc
#undef calloc
#undef realloc
#undef free

namespace {

constexpr size_t STAGING_BYTES = 64 * 1024;
constexpr uint32_t WIFI_WAIT_MS = 20000;
constexpr uint32_t READ_TIMEOUT_MS = 15000;
constexpr uint32_t READ_IDLE_DELAY_MS = 5;
constexpr uint32_t HANDLER_SOUN = 0x736f756e;

struct StagedFile {
    uint8_t *data{nullptr};
    size_t bytes{0};
    uint32_t content_length{0};
};

struct BoxInfo {
    uint64_t moov_offset{0};
    uint64_t moov_size{0};
    uint64_t mdat_offset{0};
    uint64_t mdat_size{0};
};

TaskHandle_t s_probe_task = nullptr;
bool s_probe_started = false;
bool s_probe_finished = false;
char s_report[4096]{};
size_t s_report_len = 0;

const char *const kProbeUrls[] = {
    "https://esp32-cyber-backend.tj15982183241.workers.dev/api/music/stream?url=https%3A%2F%2Faac.saavncdn.com%2F304%2Fbd2e676b4cd638edbef7cfe62a9111e8_320.mp4",
    "https://esp32-cyber-backend.tj15982183241.workers.dev/api/music/stream?url=https%3A%2F%2Faac.saavncdn.com%2F309%2Fac095f1f1d5247f3b37ee9c721e021ce_320.mp4",
};

void probe_flush()
{
    Serial.flush();
    vTaskDelay(pdMS_TO_TICKS(10));
}

void reportf(const char *fmt, ...)
{
    if (s_report_len >= sizeof(s_report)) return;
    va_list args;
    va_start(args, fmt);
    const int written = vsnprintf(s_report + s_report_len,
                                  sizeof(s_report) - s_report_len, fmt, args);
    va_end(args);
    if (written <= 0) return;
    const size_t available = sizeof(s_report) - s_report_len;
    s_report_len += static_cast<size_t>(written) < available
        ? static_cast<size_t>(written) : available;
}

uint32_t read_be32(const uint8_t *p)
{
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

uint64_t read_be64(const uint8_t *p)
{
    return (static_cast<uint64_t>(read_be32(p)) << 32) | read_be32(p + 4);
}

bool read_exact(net::HttpStreamClient &stream, uint8_t *dst, size_t len)
{
    size_t done = 0;
    const uint32_t started = millis();
    while (done < len && millis() - started < READ_TIMEOUT_MS) {
        const size_t got = stream.read(dst + done, len - done);
        if (got > 0) {
            done += got;
            continue;
        }
        if (stream.lastResult() == net::HttpResult::ENDED ||
            stream.lastResult() == net::HttpResult::READ_FAILED) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(READ_IDLE_DELAY_MS));
    }
    return done == len;
}

bool scan_top_boxes(const StagedFile &file, BoxInfo &info)
{
    size_t offset = 0;
    while (offset + 8 <= file.bytes) {
        uint64_t size = read_be32(file.data + offset);
        const char type[5] = {
            static_cast<char>(file.data[offset + 4]),
            static_cast<char>(file.data[offset + 5]),
            static_cast<char>(file.data[offset + 6]),
            static_cast<char>(file.data[offset + 7]),
            '\0',
        };
        uint64_t header = 8;
        if (size == 1) {
            if (offset + 16 > file.bytes) return false;
            size = read_be64(file.data + offset + 8);
            header = 16;
        } else if (size == 0) {
            size = file.content_length > offset ? file.content_length - offset : file.bytes - offset;
        }
        if (size < header) return false;
        reportf("[aac/mp4 probe] box %s offset=%u size=%u\n",
                type, static_cast<unsigned>(offset), static_cast<unsigned>(size));
        if (strcmp(type, "moov") == 0) {
            info.moov_offset = offset;
            info.moov_size = size;
        } else if (strcmp(type, "mdat") == 0) {
            info.mdat_offset = offset;
            info.mdat_size = size;
            return true;
        }
        if (size > file.bytes - offset) break;
        offset += static_cast<size_t>(size);
    }
    return info.moov_size > 0;
}

int staged_read_callback(int64_t offset, void *buffer, size_t size, void *token)
{
    const StagedFile *file = static_cast<const StagedFile *>(token);
    if (!file || offset < 0) return 1;
    const uint64_t start = static_cast<uint64_t>(offset);
    if (start + size > file->bytes) return 1;
    memcpy(buffer, file->data + start, size);
    return 0;
}

int find_audio_track(const MP4D_demux_t &mp4)
{
    for (unsigned i = 0; i < mp4.track_count; ++i) {
        const MP4D_track_t &track = mp4.track[i];
        if (track.handler_type == HANDLER_SOUN ||
            track.SampleDescription.audio.samplerate_hz > 0) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

size_t estimate_table_bytes(const MP4D_track_t &track)
{
    size_t bytes = 0;
    bytes += static_cast<size_t>(track.sample_count) * sizeof(unsigned);
    bytes += static_cast<size_t>(track.sample_to_chunk_count) * sizeof(MP4D_sample_to_chunk_t);
    bytes += static_cast<size_t>(track.chunk_count) * sizeof(MP4D_file_offset_t);
    bytes += static_cast<size_t>(track.timestamp_count) * sizeof(unsigned) * 2;
    bytes += track.dsi_bytes;
    return bytes;
}

void probe_url(const char *url, unsigned index)
{
    reportf("[aac/mp4 probe] stream %u open\n", index);

    net::HttpStreamClient stream;
    const uint32_t psram_before = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    if (stream.open(url) != net::HttpResult::OK) {
        reportf("[aac/mp4 probe] open failed result=%u\n",
                static_cast<unsigned>(stream.lastResult()));
        return;
    }

    StagedFile file{};
    file.content_length = stream.contentLength();
    file.data = static_cast<uint8_t *>(heap_caps_malloc(STAGING_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!file.data) {
        reportf("[aac/mp4 probe] PSRAM staging allocation failed\n");
        stream.close();
        return;
    }

    reportf("[aac/mp4 probe] content-type=%s length=%u staging=%u\n",
            stream.contentType(), static_cast<unsigned>(file.content_length),
            static_cast<unsigned>(STAGING_BYTES));
    const bool staged = read_exact(stream, file.data, STAGING_BYTES);
    stream.close();
    if (!staged) {
        reportf("[aac/mp4 probe] failed to stage %u bytes\n",
                static_cast<unsigned>(STAGING_BYTES));
        heap_caps_free(file.data);
        return;
    }
    file.bytes = STAGING_BYTES;

    BoxInfo boxes{};
    if (!scan_top_boxes(file, boxes)) {
        reportf("[aac/mp4 probe] top-level box scan failed\n");
        heap_caps_free(file.data);
        return;
    }
    if (boxes.moov_size == 0 || boxes.moov_size > STAGING_BYTES) {
        reportf("[aac/mp4 probe] moov does not fit staging: %u\n",
                static_cast<unsigned>(boxes.moov_size));
        heap_caps_free(file.data);
        return;
    }

    MP4D_demux_t mp4{};
    const uint32_t psram_before_open = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    if (!MP4D_open(&mp4, staged_read_callback, &file, file.content_length)) {
        reportf("[aac/mp4 probe] MP4D_open failed\n");
        heap_caps_free(file.data);
        return;
    }
    const uint32_t psram_after_open = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);

    const int audio_track = find_audio_track(mp4);
    if (audio_track < 0) {
        reportf("[aac/mp4 probe] no audio track among %u tracks\n", mp4.track_count);
        MP4D_close(&mp4);
        heap_caps_free(file.data);
        return;
    }

    const MP4D_track_t &track = mp4.track[audio_track];
    reportf("[aac/mp4 probe] audio track=%d object=0x%02x rate=%u channels=%u samples=%u dsi=%u\n",
            audio_track,
            static_cast<unsigned>(track.object_type_indication),
            static_cast<unsigned>(track.SampleDescription.audio.samplerate_hz),
            static_cast<unsigned>(track.SampleDescription.audio.channelcount),
            static_cast<unsigned>(track.sample_count),
            static_cast<unsigned>(track.dsi_bytes));
    reportf("[aac/mp4 probe] ASC:");
    for (unsigned i = 0; i < track.dsi_bytes && i < 16; ++i) {
        reportf(" %02x", track.dsi[i]);
    }
    reportf("\n");

    uint64_t previous_offset = 0;
    bool monotonic = true;
    bool in_mdat = true;
    const unsigned limit = track.sample_count < 5 ? track.sample_count : 5;
    char frame_line[256]{};
    size_t frame_line_len = 0;
    for (unsigned i = 0; i < limit; ++i) {
        unsigned frame_bytes = 0;
        unsigned timestamp = 0;
        unsigned duration = 0;
        const MP4D_file_offset_t offset =
            MP4D_frame_offset(&mp4, static_cast<unsigned>(audio_track), i,
                              &frame_bytes, &timestamp, &duration);
        if (i > 0 && static_cast<uint64_t>(offset) <= previous_offset) monotonic = false;
        previous_offset = static_cast<uint64_t>(offset);
        const uint64_t mdat_payload_start = boxes.mdat_offset + 8;
        const uint64_t mdat_end = boxes.mdat_offset + boxes.mdat_size;
        if (offset < mdat_payload_start || static_cast<uint64_t>(offset) + frame_bytes > mdat_end) {
            in_mdat = false;
        }
        const int written = snprintf(frame_line + frame_line_len,
                                     sizeof(frame_line) - frame_line_len,
                                     "%s%u:%u/%u/%u/%u",
                                     i == 0 ? "" : " ",
                                     i,
                                     static_cast<unsigned>(offset),
                                     frame_bytes,
                                     timestamp,
                                     duration);
        if (written > 0 && static_cast<size_t>(written) < sizeof(frame_line) - frame_line_len) {
            frame_line_len += static_cast<size_t>(written);
        }
    }
    reportf("[aac/mp4 probe] frames offset/size/ts/dur %s\n", frame_line);

    const size_t table_bytes = estimate_table_bytes(track);
    reportf("[aac/mp4 probe] checks monotonic=%s in_mdat=%s table_est=%u psram_stage=%u psram_delta_open=%d psram_delta_total=%d\n",
            monotonic ? "yes" : "no",
            in_mdat ? "yes" : "no",
            static_cast<unsigned>(table_bytes),
            static_cast<unsigned>(STAGING_BYTES),
            static_cast<int>(psram_before_open) - static_cast<int>(psram_after_open),
            static_cast<int>(psram_before) - static_cast<int>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));

    MP4D_close(&mp4);
    heap_caps_free(file.data);
    reportf("[aac/mp4 probe] stream %u done psram_free=%u\n",
            index, static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
}

void probe_task(void *)
{
    s_report_len = 0;
    reportf("[aac/mp4 probe] Phase 2 probe task started\n");
    for (unsigned i = 0; i < sizeof(kProbeUrls) / sizeof(kProbeUrls[0]); ++i) {
        probe_url(kProbeUrls[i], i + 1);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    reportf("[aac/mp4 probe] Phase 2 probe task finished\n");
    Serial.write(reinterpret_cast<const uint8_t *>(s_report), s_report_len);
    Serial.flush();
    s_probe_finished = true;
    vTaskDelete(nullptr);
}

}  // namespace

void bsp_aac_phase2_probe_step(void)
{
    if (s_probe_started || s_probe_finished) return;
    static const uint32_t started = millis();
    if (WiFi.status() != WL_CONNECTED) {
        static bool reported_wait = false;
        static bool reported_fail = false;
        if (!reported_wait) {
            Serial.println("[aac/mp4 probe] waiting for WiFi before Phase 2 probe");
            reported_wait = true;
        }
        if (!reported_fail && millis() - started > WIFI_WAIT_MS) {
            Serial.printf("[aac/mp4 probe] WiFi not connected after %u ms; probe not run\n",
                          static_cast<unsigned>(WIFI_WAIT_MS));
            reported_fail = true;
            s_probe_finished = true;
        }
        return;
    }

    if (xTaskCreatePinnedToCore(probe_task, "aac_mp4_probe", 8192, nullptr, 1,
                                &s_probe_task, 0) != pdPASS || !s_probe_task) {
        Serial.println("[aac/mp4 probe] task creation failed");
        s_probe_finished = true;
        return;
    }
    s_probe_started = true;
}

#else

void bsp_aac_phase2_probe_step(void) {}

#endif
