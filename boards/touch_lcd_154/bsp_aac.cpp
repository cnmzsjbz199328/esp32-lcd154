#include "bsp_aac.h"
#include "decoder_shutdown.h"

#include <Arduino.h>
#include <WiFi.h>
#include <atomic>
#include <esp_heap_caps.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "audio_owner.h"
#include "libhelix_aac/aacdec.h"
#include "net/http_stream_client.h"
#include "spsc_byte_ring.h"

namespace {

void *mp4_psram_malloc(size_t size)
{
    if (size == 0) size = 1;
    void *ptr = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!ptr) ptr = malloc(size);
    return ptr;
}

void *mp4_psram_calloc(size_t count, size_t size)
{
    const size_t bytes = count * size;
    void *ptr = mp4_psram_malloc(bytes);
    if (ptr) memset(ptr, 0, bytes);
    return ptr;
}

void *mp4_psram_realloc(void *ptr, size_t size)
{
    if (size == 0) size = 1;
    void *next = heap_caps_realloc(ptr, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!next) next = realloc(ptr, size);
    return next;
}

void mp4_psram_free(void *ptr)
{
    free(ptr);
}

}  // namespace

#define malloc mp4_psram_malloc
#define calloc mp4_psram_calloc
#define realloc mp4_psram_realloc
#define free mp4_psram_free
#define MINIMP4_IMPLEMENTATION
#include "minimp4/minimp4.h"
#undef MINIMP4_IMPLEMENTATION
#undef malloc
#undef calloc
#undef realloc
#undef free

namespace {

// ---------------------------------------------------------------------------
// Shared MP4 box-scan / demux helpers -- used by both the production decode
// path below and the Phase 2 log-only probe further down.
// ---------------------------------------------------------------------------

constexpr size_t STAGING_BYTES = 64 * 1024;
// Phase 6 step 1: read-ahead ring buffer for the post-staging frame stream.
// ~1.6s of encoded audio at the 320kbps streams this backend targets, filled
// several frames ahead of what the decoder consumes so a single network
// round-trip serves many small AAC frames instead of one tiny read per
// frame (the root cause of choppy playback -- see Phase 6 in
// AAC_MP4_PHASE1B_IMPLEMENTATION_PLAN.md).
constexpr size_t RING_BYTES = 64 * 1024;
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

bool scan_top_boxes(const StagedFile &file, BoxInfo &info, bool verbose)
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
        if (verbose) {
            Serial.printf("[aac/mp4] box %s offset=%u size=%u\n",
                          type, static_cast<unsigned>(offset), static_cast<unsigned>(size));
        }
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

const char *const kMusicTestUrls[] = {
    "https://esp32-cyber-backend.tj15982183241.workers.dev/api/music/stream?url=https%3A%2F%2Faac.saavncdn.com%2F304%2Fbd2e676b4cd638edbef7cfe62a9111e8_320.mp4",
    "https://esp32-cyber-backend.tj15982183241.workers.dev/api/music/stream?url=https%3A%2F%2Faac.saavncdn.com%2F309%2Fac095f1f1d5247f3b37ee9c721e021ce_320.mp4",
};
constexpr uint32_t WIFI_WAIT_MS = 20000;

// ---------------------------------------------------------------------------
// Production AAC decode task -- mirrors bsp_mp3.cpp's task/arbiter/atomics
// shape, but frame boundaries come from minimp4's sample table instead of
// ADTS sync-word scanning (see AAC_MP4_PHASE1B_IMPLEMENTATION_PLAN.md Phase 3).
// ---------------------------------------------------------------------------

constexpr size_t FRAME_BUF_BYTES = 2048;  // observed max ~1392B; headroom kept
constexpr size_t PCM_MAX_SAMPLES = AAC_MAX_NCHANS * AAC_MAX_NSAMPS;

HAACDecoder s_decoder = nullptr;
TaskHandle_t s_task = nullptr;
DecoderShutdown s_shutdown;
// Shared across every decode backend -- see audio_owner.h. Do not add a
// module-local AudioArbiter/mutex here; that would let bsp_aac and bsp_mp3
// each believe they independently own the I2S output.
core::AudioArbiter& s_arbiter = bsp_audio_owner_arbiter();

std::atomic<AacState> s_state{AacState::IDLE};
std::atomic<core::AudioOwner> s_owner{core::AudioOwner::NONE};
std::atomic<core::AudioOwner> s_resume_owner{core::AudioOwner::NONE};
std::atomic<bool> s_stop_requested{false};
std::atomic<uint32_t> s_play_seq{0};
std::atomic<uint32_t> s_done_seq{0};
std::atomic<uint32_t> s_cancel_seq{0};
std::atomic<uint32_t> s_frames{0};
std::atomic<uint32_t> s_rate{0};
std::atomic<uint8_t> s_channels{0};
std::atomic<uint32_t> s_bad_frames{0};
std::atomic<uint32_t> s_starves{0};

// Phase 6 step 3: network reads for the active Mp4FrameSource run on this
// separate task, off the decode/I2S-write task (see Mp4FrameSource::feed_step()
// / consume() above).
TaskHandle_t s_feed_task = nullptr;
class Mp4FrameSource;
std::atomic<Mp4FrameSource *> s_feed_target{nullptr};
std::atomic<bool> s_feed_idle{true};

char s_requested_url[256]{};
core::AudioOwner s_requested_owner{core::AudioOwner::NONE};

uint8_t s_frame_buf[FRAME_BUF_BYTES]{};
int16_t s_pcm[PCM_MAX_SAMPLES]{};

// Wraps the forward-only HTTP byte source: the first STAGING_BYTES are
// staged into PSRAM up front (moov always fits per Phase 2's real-hardware
// measurement, ~43-44KB against a 64KB budget); every frame after that is
// pulled on demand, skipping forward over any bytes minimp4's sample table
// doesn't reference (there is no rewind -- see the parent plan's forward-
// only-source constraint).
class Mp4FrameSource {
public:
    bool open(const char *url)
    {
        m_failed = false;
        if (m_stream.open(url) != net::HttpResult::OK) {
            Serial.printf("[aac] open failed result=%u\n",
                          static_cast<unsigned>(m_stream.lastResult()));
            m_failed = true;
            return false;
        }
        m_content_length = m_stream.contentLength();
        m_staged = static_cast<uint8_t *>(
            heap_caps_malloc(STAGING_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!m_staged) {
            Serial.println("[aac] PSRAM staging allocation failed");
            m_stream.close();
            m_failed = true;
            return false;
        }
        if (!read_exact(m_staged, STAGING_BYTES)) {
            Serial.println("[aac] failed to stage moov region");
            close();
            m_failed = true;
            return false;
        }
        m_staged_bytes = STAGING_BYTES;
        m_ring_buf = static_cast<uint8_t *>(
            heap_caps_malloc(RING_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!m_ring_buf) {
            Serial.println("[aac] PSRAM ring buffer allocation failed");
            close();
            m_failed = true;
            return false;
        }
        m_ring.init(m_ring_buf, RING_BYTES);
        m_ring_base = STAGING_BYTES;
        m_more.store(true, std::memory_order_relaxed);
        return true;
    }

    void close()
    {
        if (m_staged) {
            heap_caps_free(m_staged);
            m_staged = nullptr;
        }
        if (m_ring_buf) {
            heap_caps_free(m_ring_buf);
            m_ring_buf = nullptr;
        }
        m_stream.close();
    }

    uint32_t content_length() const { return m_content_length; }
    uint8_t *staged_data() const { return m_staged; }
    size_t staged_bytes() const { return m_staged_bytes; }
    bool failed() const { return m_failed.load(std::memory_order_acquire); }

    // Fetches exactly `frame_bytes` starting at absolute file `offset`. A
    // frame may straddle the staged/network boundary (its first bytes came
    // in with the initial STAGING_BYTES stage, its tail didn't) -- that is
    // the common case for whichever frame first crosses byte STAGING_BYTES,
    // not an edge case, so both halves are served explicitly below.
    //
    // Everything past the staged region comes out of `m_ring`, which a
    // separate feeder task (feed_step() below) keeps filled from the
    // network -- this task (the decode task) never blocks on the network
    // itself past this point, only on the ring having enough bytes buffered
    // (Phase 6 step 3: decouples network stalls from I2S feed timing).
    bool read_frame(uint64_t offset, unsigned frame_bytes, uint8_t *dst, size_t dst_cap)
    {
        if (frame_bytes == 0 || frame_bytes > dst_cap) return false;

        size_t staged_len = 0;
        if (offset < m_staged_bytes) {
            const uint64_t available = m_staged_bytes - offset;
            staged_len = available < frame_bytes ? static_cast<size_t>(available) : frame_bytes;
            memcpy(dst, m_staged + offset, staged_len);
        }
        const unsigned remaining_len = frame_bytes - static_cast<unsigned>(staged_len);
        if (remaining_len == 0) return true;
        if (remaining_len > RING_BYTES) {
            Serial.printf("[aac] frame remainder %u exceeds ring capacity %u\n",
                          remaining_len, static_cast<unsigned>(RING_BYTES));
            m_failed.store(true, std::memory_order_release);
            return false;
        }

        const uint64_t remaining_start = offset + staged_len;
        if (remaining_start < m_ring_base) {
            Serial.printf("[aac] frame offset %llu behind ring position %llu (no rewind)\n",
                          static_cast<unsigned long long>(remaining_start),
                          static_cast<unsigned long long>(m_ring_base));
            m_failed.store(true, std::memory_order_release);
            return false;
        }

        // Drop any bytes the sample table skips over (padding between
        // frames), then fetch the frame's own bytes -- both are just a
        // consume of N bytes from the ring, discarding in the skip case.
        const uint64_t skip = remaining_start - m_ring_base;
        if (skip > 0) {
            if (!consume(skip, nullptr)) return false;
            m_ring_base += skip;
        }
        if (!consume(remaining_len, dst + staged_len)) return false;
        m_ring_base += remaining_len;
        return true;
    }

    // Producer side: called only from the feeder task. Pushes one bounded
    // chunk into the ring, or idles briefly if the ring is full or the
    // network has nothing ready yet.
    void feed_step()
    {
        if (m_failed.load(std::memory_order_acquire) ||
            !m_more.load(std::memory_order_acquire)) {
            vTaskDelay(pdMS_TO_TICKS(10));
            return;
        }
        const size_t space = m_ring.available_for_write();
        if (space == 0) {
            vTaskDelay(pdMS_TO_TICKS(2));
            return;
        }
        uint8_t scratch[1024];
        const size_t want = space < sizeof(scratch) ? space : sizeof(scratch);
        const size_t got = m_stream.read(scratch, want);
        if (got > 0) {
            m_ring.push(scratch, got);
            return;
        }
        if (m_stream.lastResult() == net::HttpResult::ENDED ||
            m_stream.lastResult() == net::HttpResult::READ_FAILED) {
            m_more.store(false, std::memory_order_release);
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }

private:
    bool read_exact(uint8_t *dst, size_t len)
    {
        size_t done = 0;
        const uint32_t started = millis();
        while (done < len) {
            if (millis() - started > READ_TIMEOUT_MS) return false;
            const size_t got = m_stream.read(dst + done, len - done);
            if (got > 0) {
                done += got;
                continue;
            }
            if (m_stream.lastResult() == net::HttpResult::ENDED ||
                m_stream.lastResult() == net::HttpResult::READ_FAILED) {
                return false;
            }
            vTaskDelay(pdMS_TO_TICKS(READ_IDLE_DELAY_MS));
        }
        return true;
    }

    // Consumer side: blocks (with a starve timeout) until `n` bytes have
    // been popped from the ring. `dst` may be null to discard (skip) them.
    bool consume(size_t n, uint8_t *dst)
    {
        size_t done = 0;
        uint32_t started = millis();
        while (done < n) {
            const size_t got = m_ring.pop(dst ? dst + done : nullptr, n - done);
            if (got > 0) {
                done += got;
                started = millis();
                continue;
            }
            if (m_failed.load(std::memory_order_acquire)) return false;
            if (!m_more.load(std::memory_order_acquire) &&
                m_ring.available_for_read() == 0) {
                m_failed.store(true, std::memory_order_release);
                return false;
            }
            if (millis() - started > READ_TIMEOUT_MS) {
                m_failed.store(true, std::memory_order_release);
                return false;
            }
            vTaskDelay(pdMS_TO_TICKS(READ_IDLE_DELAY_MS));
        }
        return true;
    }

    net::HttpStreamClient m_stream;
    uint8_t *m_staged{nullptr};
    size_t m_staged_bytes{0};
    SpscByteRing m_ring;
    uint8_t *m_ring_buf{nullptr};
    uint64_t m_ring_base{0};
    uint32_t m_content_length{0};
    std::atomic<bool> m_more{true};
    std::atomic<bool> m_failed{false};
};

// Runs forever on its own task, off the decode task, so a stalled network
// read only affects ring fill level, never I2S output timing directly.
void feed_task_entry(void *)
{
    for (;;) {
        Mp4FrameSource *target = s_feed_target.load(std::memory_order_acquire);
        if (!target) {
            s_shutdown.park_if_requested(true);
            s_feed_idle.store(true, std::memory_order_release);
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        s_feed_idle.store(false, std::memory_order_release);
        target->feed_step();
    }
}

void reset_diagnostics()
{
    s_frames.store(0, std::memory_order_release);
    s_rate.store(0, std::memory_order_release);
    s_channels.store(0, std::memory_order_release);
    s_bad_frames.store(0, std::memory_order_release);
    s_starves.store(0, std::memory_order_release);
}

void release_owner_if_current(uint32_t sequence, core::AudioOwner owner)
{
    if (s_play_seq.load(std::memory_order_acquire) != sequence) return;
    if (!bsp_audio_owner_mutex() || xSemaphoreTake(bsp_audio_owner_mutex(), portMAX_DELAY) != pdTRUE) return;
    if (s_play_seq.load(std::memory_order_acquire) == sequence &&
        s_arbiter.holds(owner)) {
        const core::AudioOwner resume = s_arbiter.release(owner);
        s_owner.store(core::AudioOwner::NONE, std::memory_order_release);
        s_resume_owner.store(resume, std::memory_order_release);
    }
    xSemaphoreGive(bsp_audio_owner_mutex());
}

AacState decode(const char *url, core::AudioOwner owner)
{
    reset_diagnostics();
    if (!url || !bsp_audio_ready()) {
        return AacState::ERROR_AUDIO;
    }

    s_state.store(AacState::PLAYING, std::memory_order_release);
    AacState result = AacState::PLAYING;
    const uint32_t previous_rate = bsp_audio_sample_rate();
    bool amplifier_on = false;

    Mp4FrameSource source;
    if (!source.open(url)) {
        return AacState::ERROR_OPEN;
    }

    StagedFile file{};
    file.data = source.staged_data();
    file.bytes = source.staged_bytes();
    file.content_length = source.content_length();

    BoxInfo boxes{};
    if (!scan_top_boxes(file, boxes, false) ||
        boxes.moov_size == 0 || boxes.moov_size > file.bytes) {
        Serial.println("[aac] top-level box scan failed or moov exceeds staging");
        source.close();
        return AacState::ERROR_DECODE;
    }

    MP4D_demux_t mp4{};
    if (!MP4D_open(&mp4, staged_read_callback, &file, file.content_length)) {
        Serial.println("[aac] MP4D_open failed");
        source.close();
        return AacState::ERROR_DECODE;
    }

    const int audio_track = find_audio_track(mp4);
    if (audio_track < 0) {
        Serial.printf("[aac] no audio track among %u tracks\n", mp4.track_count);
        MP4D_close(&mp4);
        source.close();
        return AacState::ERROR_DECODE;
    }

    const MP4D_track_t &track = mp4.track[audio_track];
    if (track.object_type_indication != 0x40 || track.dsi_bytes == 0) {
        Serial.printf("[aac] unsupported object_type=0x%02x dsi_bytes=%u\n",
                      track.object_type_indication, track.dsi_bytes);
        MP4D_close(&mp4);
        source.close();
        return AacState::ERROR_DECODE;
    }
    const unsigned audio_object_type = track.dsi[0] >> 3;
    if (audio_object_type != 2) {
        // Only AAC-LC (MPEG-4 audioObjectType 2) was verified in Phase 2 against
        // real JioSaavn streams; report rather than guess how to init other profiles.
        Serial.printf("[aac] unsupported MPEG-4 audioObjectType=%u (only AAC-LC=2 handled)\n",
                      audio_object_type);
        MP4D_close(&mp4);
        source.close();
        return AacState::ERROR_DECODE;
    }

    const uint32_t rate = track.SampleDescription.audio.samplerate_hz;
    const uint8_t channels = static_cast<uint8_t>(track.SampleDescription.audio.channelcount);
    if (rate == 0 || channels == 0 || channels > AAC_MAX_NCHANS) {
        Serial.printf("[aac] implausible rate=%u channels=%u\n", rate, channels);
        MP4D_close(&mp4);
        source.close();
        return AacState::ERROR_DECODE;
    }

    AACFrameInfo raw_info{};
    raw_info.nChans = channels;
    raw_info.sampRateCore = static_cast<int>(rate);
    raw_info.profile = AAC_PROFILE_LC;
    if (AACSetRawBlockParams(s_decoder, 0, &raw_info) != ERR_AAC_NONE) {
        Serial.println("[aac] AACSetRawBlockParams failed");
        MP4D_close(&mp4);
        source.close();
        return AacState::ERROR_DECODE;
    }

    if (!bsp_audio_set_sample_rate(rate)) {
        MP4D_close(&mp4);
        source.close();
        return AacState::ERROR_AUDIO;
    }
    s_rate.store(rate, std::memory_order_release);
    s_channels.store(channels, std::memory_order_release);
    Serial.printf("[aac] %u Hz, %u channel(s), %u samples\n", rate, channels, track.sample_count);
    bsp_audio_amp(true);
    amplifier_on = true;

    // Hand the source over to the feeder task for the frame loop below --
    // only it calls into net::HttpStreamClient from here until it's taken
    // back further down, avoiding two tasks touching the stream at once.
    s_feed_target.store(&source, std::memory_order_release);

    uint32_t consecutive_bad = 0;
    for (unsigned i = 0; i < track.sample_count; ++i) {
        // Break not just on an explicit stop request but also the moment we
        // lose arbiter ownership (e.g. Radio preempting mid-track) -- see
        // Phase 7 in AAC_MP4_PHASE1B_IMPLEMENTATION_PLAN.md. holds() reads
        // the arbiter's atomic state without the owner mutex, safe for this
        // per-frame hot path.
        if (s_stop_requested.load(std::memory_order_acquire) || !s_arbiter.holds(owner)) break;

        unsigned frame_bytes = 0;
        unsigned timestamp = 0;
        unsigned duration = 0;
        const MP4D_file_offset_t offset =
            MP4D_frame_offset(&mp4, static_cast<unsigned>(audio_track), i,
                              &frame_bytes, &timestamp, &duration);
        if (frame_bytes == 0) continue;
        if (frame_bytes > sizeof(s_frame_buf)) {
            Serial.printf("[aac] frame %u too large (%u bytes > %u buffer)\n", i,
                          frame_bytes, static_cast<unsigned>(sizeof(s_frame_buf)));
            result = AacState::ERROR_DECODE;
            break;
        }
        if (!source.read_frame(static_cast<uint64_t>(offset), frame_bytes, s_frame_buf,
                               sizeof(s_frame_buf))) {
            Serial.printf("[aac] frame %u fetch failed at offset %llu\n", i,
                          static_cast<unsigned long long>(offset));
            s_starves.fetch_add(1, std::memory_order_relaxed);
            result = AacState::ERROR_DECODE;
            break;
        }

        unsigned char *read_ptr = s_frame_buf;
        int bytes_left = static_cast<int>(frame_bytes);
        const int error = AACDecode(s_decoder, &read_ptr, &bytes_left, s_pcm);
        if (error != ERR_AAC_NONE) {
            s_bad_frames.fetch_add(1, std::memory_order_relaxed);
            if (++consecutive_bad > 64) {
                Serial.printf("[aac] sustained decode failure (%d)\n", error);
                result = AacState::ERROR_DECODE;
                break;
            }
            continue;
        }
        consecutive_bad = 0;

        AACFrameInfo info{};
        AACGetLastFrameInfo(s_decoder, &info);
        if (info.outputSamps <= 0 || info.nChans < 1 || info.nChans > AAC_MAX_NCHANS) {
            continue;
        }

        const size_t frame_count = static_cast<size_t>(info.outputSamps / info.nChans);
        const size_t written = info.nChans == 2
            ? bsp_audio_write_stereo(s_pcm, frame_count)
            : bsp_audio_write_mono(s_pcm, frame_count);
        if (written != frame_count) {
            Serial.printf("[aac] I2S short write (%u/%u frames)\n",
                          static_cast<unsigned>(written), static_cast<unsigned>(frame_count));
            result = AacState::ERROR_AUDIO;
            break;
        }
        s_frames.fetch_add(static_cast<uint32_t>(frame_count), std::memory_order_relaxed);
    }

    // Take the source back from the feeder task before source.close() runs
    // below -- it must not still be touching net::HttpStreamClient once
    // this function frees it.
    s_feed_target.store(nullptr, std::memory_order_release);
    while (!s_feed_idle.load(std::memory_order_acquire)) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    // Phase 7: if we've been preempted (arbiter no longer holds `owner`),
    // the new owner may already be configuring the I2S hardware for itself
    // -- restoring the amp/sample-rate here would race and stomp on that.
    // Only touch hardware state if still the current owner.
    bool still_owns = false;
    if (bsp_audio_owner_mutex() &&
        xSemaphoreTake(bsp_audio_owner_mutex(), portMAX_DELAY) == pdTRUE) {
        still_owns = s_arbiter.holds(owner);
        xSemaphoreGive(bsp_audio_owner_mutex());
    }

    if (amplifier_on) {
        memset(s_pcm, 0, 512 * sizeof(int16_t));
        bsp_audio_write_mono(s_pcm, 512);
        if (still_owns) {
            bsp_audio_amp(false);
        }
    }
    if (still_owns && previous_rate > 0 && bsp_audio_sample_rate() != previous_rate &&
        !bsp_audio_set_sample_rate(previous_rate)) {
        Serial.printf("[aac] failed to restore %u Hz audio clock\n",
                      static_cast<unsigned>(previous_rate));
        result = AacState::ERROR_AUDIO;
    }

    MP4D_close(&mp4);
    source.close();

    if (result == AacState::PLAYING) {
        result = s_stop_requested.load(std::memory_order_acquire)
            ? AacState::IDLE : AacState::DONE;
    }
    Serial.printf("[aac] end: %u PCM frames, %u bad frames, %u starves, state=%s, stack_hwm=%u\n",
                  static_cast<unsigned>(s_frames.load()),
                  static_cast<unsigned>(s_bad_frames.load()),
                  static_cast<unsigned>(s_starves.load()),
                  bsp_aac_state_text(result),
                  static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
    return result;
}

void task_entry(void *)
{
    for (;;) {
        const uint32_t requested = s_play_seq.load(std::memory_order_acquire);
        if (requested == s_done_seq.load(std::memory_order_acquire)) {
            s_shutdown.park_if_requested(false);
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }

        char url[sizeof(s_requested_url)]{};
        core::AudioOwner owner = core::AudioOwner::NONE;
        if (!bsp_audio_owner_mutex() ||
            xSemaphoreTake(bsp_audio_owner_mutex(), pdMS_TO_TICKS(100)) != pdTRUE) {
            Serial.println("[aac] request mutex timeout");
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        memcpy(url, s_requested_url, sizeof(url));
        owner = s_requested_owner;
        s_stop_requested.store(false, std::memory_order_release);
        xSemaphoreGive(bsp_audio_owner_mutex());

        AacState result = AacState::IDLE;
        if (s_cancel_seq.load(std::memory_order_acquire) == requested) {
            result = AacState::IDLE;
        } else if (url[0] != '\0') {
            result = decode(url, owner);
        } else {
            result = AacState::ERROR_OPEN;
        }

        s_done_seq.store(requested, std::memory_order_release);
        release_owner_if_current(requested, owner);
        if (s_play_seq.load(std::memory_order_acquire) == requested) {
            s_state.store(result, std::memory_order_release);
        }
    }
}

bool request_play(const char *url, core::AudioOwner owner)
{
    if (owner == core::AudioOwner::NONE || !url || url[0] == '\0' || !bsp_aac_start()) {
        return false;
    }
    const size_t url_length = strlen(url);
    if (url_length + 1 > sizeof(s_requested_url)) {
        Serial.println("[aac] URL too long for request buffer");
        return false;
    }
    if (!bsp_audio_owner_mutex() ||
        xSemaphoreTake(bsp_audio_owner_mutex(), pdMS_TO_TICKS(100)) != pdTRUE) {
        return false;
    }
    if (!s_arbiter.acquire(owner)) {
        xSemaphoreGive(bsp_audio_owner_mutex());
        Serial.printf("[aac] owner %u rejected; current owner=%u\n",
                      static_cast<unsigned>(owner),
                      static_cast<unsigned>(s_owner.load()));
        return false;
    }

    s_stop_requested.store(true, std::memory_order_release);
    memcpy(s_requested_url, url, url_length + 1);
    s_requested_owner = owner;
    s_owner.store(owner, std::memory_order_release);
    s_resume_owner.store(core::AudioOwner::NONE, std::memory_order_release);
    s_state.store(AacState::STARTING, std::memory_order_release);
    s_play_seq.fetch_add(1, std::memory_order_acq_rel);
    xSemaphoreGive(bsp_audio_owner_mutex());
    return true;
}

}  // namespace

bool bsp_aac_start(void)
{
    if (s_task) return !s_shutdown.requested();
    if (!bsp_audio_owner_mutex()) {
        Serial.println("[aac] shared audio-owner mutex unavailable");
        return false;
    }
    s_decoder = AACInitDecoder();
    if (!s_decoder) {
        Serial.println("[aac] AACInitDecoder failed");
        return false;
    }
    // Feeder stays on core 0 with the WiFi/BT stack it blocks against;
    // decode+I2S-write moves to core 1 so WiFi-side scheduling jitter can
    // no longer stall PCM output directly (Phase 6 step 3).
    TaskHandle_t feed_task = nullptr;
    if (xTaskCreatePinnedToCore(feed_task_entry, "aac_feed", 4096, nullptr, 1,
                                &feed_task, 0) != pdPASS || !feed_task) {
        Serial.println("[aac] feeder task creation failed");
        AACFreeDecoder(s_decoder);
        s_decoder = nullptr;
        return false;
    }
    s_feed_task = feed_task;

    TaskHandle_t task = nullptr;
    // Deeper AAC call stack than MP3's 8192B (parent plan's Phase 1A note);
    // confirm the real high-water mark via the per-track log line above.
    if (xTaskCreatePinnedToCore(task_entry, "aac_decode", 16384, nullptr, 2,
                                &task, 1) != pdPASS || !task) {
        Serial.println("[aac] decoder task creation failed");
        vTaskDelete(feed_task);
        s_feed_task = nullptr;
        AACFreeDecoder(s_decoder);
        s_decoder = nullptr;
        return false;
    }
    s_task = task;
    return true;
}

bool bsp_aac_release_idle(void)
{
    if (!s_task) return true;
    if (s_owner.load(std::memory_order_acquire) != core::AudioOwner::NONE ||
        s_play_seq.load(std::memory_order_acquire) != s_done_seq.load(std::memory_order_acquire) ||
        s_feed_target.load(std::memory_order_acquire) != nullptr ||
        !s_feed_idle.load(std::memory_order_acquire)) return false;
    s_shutdown.request();
    if (!s_shutdown.parked(s_task, s_feed_task)) return false;
    vTaskDelete(s_task);
    vTaskDelete(s_feed_task);
    s_task = nullptr;
    s_feed_task = nullptr;
    AACFreeDecoder(s_decoder);
    s_decoder = nullptr;
    s_requested_url[0] = '\0';
    s_requested_owner = core::AudioOwner::NONE;
    s_resume_owner.store(core::AudioOwner::NONE, std::memory_order_release);
    s_state.store(AacState::IDLE, std::memory_order_release);
    s_shutdown.reset();
    Serial.println("[aac] idle workers released");
    return true;
}

bool bsp_aac_play_url(const char *url, core::AudioOwner owner)
{
    return request_play(url, owner);
}

bool bsp_aac_stop(core::AudioOwner owner)
{
    if (!bsp_audio_owner_mutex() ||
        xSemaphoreTake(bsp_audio_owner_mutex(), pdMS_TO_TICKS(100)) != pdTRUE) {
        return false;
    }
    if (!s_arbiter.holds(owner)) {
        xSemaphoreGive(bsp_audio_owner_mutex());
        return false;
    }
    s_stop_requested.store(true, std::memory_order_release);
    s_cancel_seq.store(s_play_seq.load(std::memory_order_acquire),
                       std::memory_order_release);
    const AacState state = s_state.load(std::memory_order_acquire);
    if (state != AacState::STARTING && state != AacState::PLAYING) {
        const core::AudioOwner resume = s_arbiter.release(owner);
        s_owner.store(core::AudioOwner::NONE, std::memory_order_release);
        s_resume_owner.store(resume, std::memory_order_release);
        s_state.store(AacState::IDLE, std::memory_order_release);
    }
    xSemaphoreGive(bsp_audio_owner_mutex());
    return true;
}

AacState bsp_aac_state(void) { return s_state.load(std::memory_order_acquire); }
core::AudioOwner bsp_aac_owner(void) { return s_owner.load(std::memory_order_acquire); }

core::AudioOwner bsp_aac_take_resume_owner(void)
{
    return s_resume_owner.exchange(core::AudioOwner::NONE, std::memory_order_acq_rel);
}

uint32_t bsp_aac_frames_decoded(void) { return s_frames.load(std::memory_order_acquire); }
uint32_t bsp_aac_sample_rate(void) { return s_rate.load(std::memory_order_acquire); }
uint8_t bsp_aac_channels(void) { return s_channels.load(std::memory_order_acquire); }
uint32_t bsp_aac_bad_frames(void) { return s_bad_frames.load(std::memory_order_acquire); }
uint32_t bsp_aac_starves(void) { return s_starves.load(std::memory_order_acquire); }

const char *bsp_aac_state_text(AacState state)
{
    switch (state) {
        case AacState::IDLE: return "idle";
        case AacState::STARTING: return "starting";
        case AacState::PLAYING: return "playing";
        case AacState::DONE: return "done";
        case AacState::ERROR_OPEN: return "open error";
        case AacState::ERROR_DECODE: return "decode error";
        case AacState::ERROR_AUDIO: return "audio error";
        default: return "unknown";
    }
}

// ---------------------------------------------------------------------------
// Phase 2 -- log-only MP4 demux probe against real JioSaavn streams. Proven
// on hardware (commit 3a18325); kept for reference/regression, off by default.
// ---------------------------------------------------------------------------
#if defined(BSP_AAC_MP4_PHASE2_PROBE) && BSP_AAC_MP4_PHASE2_PROBE

namespace {

TaskHandle_t s_probe_task = nullptr;
bool s_probe_started = false;
bool s_probe_finished = false;
char s_report[4096]{};
size_t s_report_len = 0;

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
    if (!scan_top_boxes(file, boxes, true)) {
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
    for (unsigned i = 0; i < sizeof(kMusicTestUrls) / sizeof(kMusicTestUrls[0]); ++i) {
        probe_url(kMusicTestUrls[i], i + 1);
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

// ---------------------------------------------------------------------------
// Phase 3 -- temporary hardware test driver. Plays two real Music streams
// end-to-end through the production bsp_aac_play_url() path above so the
// decode task can be verified on hardware before companion_ui.cpp wires it
// in (Phase 4). Gated behind BSP_AAC_MP4_PHASE3_TEST; not on by default.
// ---------------------------------------------------------------------------
#if defined(BSP_AAC_MP4_PHASE3_TEST) && BSP_AAC_MP4_PHASE3_TEST

namespace {

TaskHandle_t s_phase3_task = nullptr;
bool s_phase3_started = false;
bool s_phase3_finished = false;

void phase3_task(void *)
{
    Serial.println("[aac phase3] test task started");
    for (unsigned i = 0; i < sizeof(kMusicTestUrls) / sizeof(kMusicTestUrls[0]); ++i) {
        Serial.printf("[aac phase3] stream %u: requesting play\n", i + 1);
        if (!bsp_aac_play_url(kMusicTestUrls[i], core::AudioOwner::MUSIC)) {
            Serial.printf("[aac phase3] stream %u: play request rejected\n", i + 1);
            continue;
        }
        // Wait for STARTING/PLAYING to leave a terminal state.
        uint32_t waited_ms = 0;
        for (;;) {
            const AacState state = bsp_aac_state();
            if (state != AacState::STARTING && state != AacState::PLAYING) {
                Serial.printf("[aac phase3] stream %u: finished state=%s frames=%u rate=%u "
                              "channels=%u bad=%u starves=%u\n",
                              i + 1, bsp_aac_state_text(state), bsp_aac_frames_decoded(),
                              bsp_aac_sample_rate(), bsp_aac_channels(), bsp_aac_bad_frames(),
                              bsp_aac_starves());
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(500));
            waited_ms += 500;
            if (waited_ms % 5000 == 0) {
                Serial.printf("[aac phase3] stream %u: still playing, frames=%u so far\n",
                              i + 1, bsp_aac_frames_decoded());
            }
        }
        bsp_aac_stop(core::AudioOwner::MUSIC);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    Serial.println("[aac phase3] test task finished");
    s_phase3_finished = true;
    vTaskDelete(nullptr);
}

}  // namespace

void bsp_aac_phase3_test_step(void)
{
    if (s_phase3_started || s_phase3_finished) return;
    static const uint32_t started = millis();
    if (WiFi.status() != WL_CONNECTED) {
        static bool reported_wait = false;
        static bool reported_fail = false;
        if (!reported_wait) {
            Serial.println("[aac phase3] waiting for WiFi before test");
            reported_wait = true;
        }
        if (!reported_fail && millis() - started > WIFI_WAIT_MS) {
            Serial.printf("[aac phase3] WiFi not connected after %u ms; test not run\n",
                          static_cast<unsigned>(WIFI_WAIT_MS));
            reported_fail = true;
            s_phase3_finished = true;
        }
        return;
    }

    if (!bsp_aac_start()) {
        Serial.println("[aac phase3] bsp_aac_start failed");
        s_phase3_finished = true;
        return;
    }
    if (xTaskCreatePinnedToCore(phase3_task, "aac_phase3_test", 4096, nullptr, 1,
                                &s_phase3_task, 0) != pdPASS || !s_phase3_task) {
        Serial.println("[aac phase3] test task creation failed");
        s_phase3_finished = true;
        return;
    }
    s_phase3_started = true;
}

#else

void bsp_aac_phase3_test_step(void) {}

#endif
