#include "bsp_mp3.h"

#include <Arduino.h>
#include <SD_MMC.h>
#include <atomic>
#include <esp_heap_caps.h>
#include <string.h>

#include "audio.h"
#include "audio_owner.h"
#include "decoder_shutdown.h"
#include "libhelix/mp3dec.h"
#include "sdcard.h"
#include "spsc_byte_ring.h"

namespace {

constexpr size_t PCM_MAX_SAMPLES = 1152 * 2;
constexpr size_t INPUT_SIZE = 4096;
constexpr size_t REFILL_THRESHOLD = 2048;
constexpr uint32_t STARVE_WAIT_MS = 10;
constexpr uint32_t STARVE_LIMIT = 500;
// Phase 6 step 3: network reads happen on a separate feeder task, off the
// decode/I2S-write task, so a slow read only drains this buffer instead of
// stalling PCM output directly. ~1-2s of audio at typical bitrates.
constexpr size_t RING_BYTES = 32 * 1024;
constexpr uint32_t FEED_IDLE_DELAY_MS = 2;
// The feeder makes a network source's first read(), which opens the stream:
// for an HTTPS station the whole TLS handshake runs on this stack. 4096 B
// overflowed on hardware while verifying an ECDSA P-384 server key exchange
// (core dump, 2026-12-21); 8192 B matches the companion_radio task that does
// the same kind of HTTPS request. The "[mp3] end" line logs the low-water mark.
constexpr uint32_t FEED_STACK_BYTES = 8192;

HMP3Decoder s_decoder = nullptr;
TaskHandle_t s_task = nullptr;
TaskHandle_t s_feed_task = nullptr;
DecoderShutdown s_shutdown;
SpscByteRing s_ring;
uint8_t* s_ring_buf = nullptr;
// Handed over by decode(), read by the feeder. s_feed_idle is written only by
// the feeder. Both sides use seq_cst so the hand-back in decode() is a Dekker
// handshake: decode() clears the source then reads idle; the feeder clears
// idle then reads the source. Either decode() sees the feeder busy and waits,
// or the feeder sees nullptr -- it can never pick up a source decode() has
// already been told it is done with.
std::atomic<Mp3Source*> s_feed_source{nullptr};
std::atomic<bool> s_feed_idle{true};
std::atomic<bool> s_feed_more{true};
std::atomic<bool> s_feed_failed{false};
// Shared across every decode backend -- see audio_owner.h. Do not add a
// module-local AudioArbiter/mutex here; that would let bsp_mp3 and bsp_aac
// each believe they independently own the I2S output.
core::AudioArbiter& s_arbiter = bsp_audio_owner_arbiter();

std::atomic<Mp3State> s_state{Mp3State::IDLE};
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
std::atomic<uint16_t> s_bitrate{0};
std::atomic<uint32_t> s_buffer_bytes{0};
std::atomic<Mp3Failure> s_failure{Mp3Failure::NONE};

char s_requested_path[128]{};
// The latest request; guarded by the audio-owner mutex.
Mp3Source* s_requested_source = nullptr;
core::AudioOwner s_requested_owner{core::AudioOwner::NONE};
// The source task_entry took for decode(): set under the audio-owner mutex
// when it is taken, cleared once decode() has handed it back from the feeder
// and closed it. See bsp_mp3_source_busy().
std::atomic<Mp3Source*> s_active_source{nullptr};

uint8_t s_input[INPUT_SIZE]{};
int16_t s_pcm[PCM_MAX_SAMPLES]{};

class SdFileSource final : public Mp3Source {
public:
    bool open(const char* path)
    {
        m_eof = false;
        if (!bsp_sd_ready() && !bsp_sd_init()) {
            Serial.println("[mp3] SD unavailable");
            return false;
        }
        m_file = SD_MMC.open(path, FILE_READ);
        if (!m_file || m_file.isDirectory()) {
            Serial.printf("[mp3] cannot open %s\n", path);
            close();
            return false;
        }
        Serial.printf("[mp3] playing %s (%u bytes)\n", path,
                      static_cast<unsigned>(m_file.size()));
        return true;
    }

    void close()
    {
        if (m_file) m_file.close();
        m_eof = true;
    }

    size_t read(uint8_t* dst, size_t len) override
    {
        if (!m_file) return 0;
        const int read = m_file.read(dst, len);
        if (read <= 0) {
            m_eof = true;
            return 0;
        }
        return static_cast<size_t>(read);
    }

    bool more() override { return !m_eof; }

private:
    File m_file;
    bool m_eof{true};
};

SdFileSource s_file_source;

void reset_diagnostics()
{
    s_bitrate.store(0, std::memory_order_release);
    s_buffer_bytes.store(0, std::memory_order_release);
    s_failure.store(Mp3Failure::NONE, std::memory_order_release);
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

// Runs forever on its own task. Owns every call into the active Mp3Source
// (the decode task never touches `source` directly once playback starts) so
// a stalled network/SD read only affects how full the ring is, not whether
// PCM keeps flowing to I2S.
void feed_task_entry(void*)
{
    uint8_t scratch[512];
    for (;;) {
        // Busy before looking at the source (see s_feed_source).
        s_feed_idle.store(false, std::memory_order_seq_cst);
        Mp3Source* source = s_feed_source.load(std::memory_order_seq_cst);
        if (!source) {
            s_feed_idle.store(true, std::memory_order_seq_cst);
            s_shutdown.park_if_requested(true);
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }

        const size_t space = s_ring.available_for_write();
        if (space == 0) {
            vTaskDelay(pdMS_TO_TICKS(FEED_IDLE_DELAY_MS));
            continue;
        }
        const size_t want = space < sizeof(scratch) ? space : sizeof(scratch);
        const size_t got = source->read(scratch, want);
        if (got > 0) {
            s_ring.push(scratch, got);
            s_buffer_bytes.store(static_cast<uint32_t>(RING_BYTES - s_ring.available_for_write()), std::memory_order_release);
            continue;
        }
        if (source->more()) {
            vTaskDelay(pdMS_TO_TICKS(FEED_IDLE_DELAY_MS));
            continue;
        }
        s_feed_more.store(false, std::memory_order_release);
        s_feed_failed.store(source->failed(), std::memory_order_release);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

Mp3State decode(Mp3Source* source, core::AudioOwner owner)
{
    reset_diagnostics();
    if (!source || !bsp_audio_ready()) {
        s_failure.store(Mp3Failure::AUDIO, std::memory_order_release);
        return Mp3State::ERROR_AUDIO;
    }

    // Hand the source over to the feeder task before touching the ring --
    // reset() is only safe while the feeder is parked (source == nullptr),
    // which release_owner_if_current()/the tail of the previous decode()
    // call guarantees by the time this one starts.
    s_ring.reset();
    s_feed_more.store(true, std::memory_order_release);
    s_feed_failed.store(false, std::memory_order_release);
    s_feed_source.store(source, std::memory_order_seq_cst);

    s_state.store(Mp3State::PLAYING, std::memory_order_release);
    Mp3State result = Mp3State::PLAYING;
    const uint32_t previous_rate = bsp_audio_sample_rate();
    size_t bytes_left = 0;
    uint8_t* read_ptr = s_input;
    bool amplifier_on = false;
    uint32_t consecutive_failures = 0;
    uint32_t consecutive_starves = 0;

    // Break not just on an explicit stop request but also the moment we
    // lose arbiter ownership (e.g. Radio/Music preempting mid-track) -- see
    // Phase 7 in AAC_MP4_PHASE1B_IMPLEMENTATION_PLAN.md. holds() reads the
    // arbiter's atomic state without the owner mutex, safe for this
    // per-frame hot path.
    while (!s_stop_requested.load(std::memory_order_acquire) && s_arbiter.holds(owner)) {
        if (bytes_left < REFILL_THRESHOLD) {
            if (bytes_left > 0 && read_ptr != s_input) {
                memmove(s_input, read_ptr, bytes_left);
            }
            read_ptr = s_input;
            const size_t read = s_ring.pop(s_input + bytes_left,
                                          INPUT_SIZE - bytes_left);
            s_buffer_bytes.store(static_cast<uint32_t>(s_ring.available_for_read()), std::memory_order_release);
            if (read > 0) {
                bytes_left += read;
                consecutive_starves = 0;
            } else if (s_feed_more.load(std::memory_order_acquire)) {
                if (bytes_left < 128) {
                    s_starves.fetch_add(1, std::memory_order_relaxed);
                    if (++consecutive_starves > STARVE_LIMIT) {
                        Serial.println("[mp3] source starved for 5 seconds");
                        s_failure.store(Mp3Failure::TIMEOUT, std::memory_order_release);
                        result = Mp3State::ERROR_DECODE;
                        break;
                    }
                    vTaskDelay(pdMS_TO_TICKS(STARVE_WAIT_MS));
                    continue;
                }
            } else if (bytes_left < 128) {
                if (s_feed_failed.load(std::memory_order_acquire)) result = Mp3State::ERROR_OPEN;
                break;
            }
        }

        const int sync = MP3FindSyncWord(read_ptr, static_cast<int>(bytes_left));
        if (sync < 0) {
            bytes_left = 0;
            if (++consecutive_failures > 32) {
                Serial.println("[mp3] no MP3 sync word after 32 refills");
                s_failure.store(Mp3Failure::UNSUPPORTED, std::memory_order_release);
                result = Mp3State::ERROR_DECODE;
                break;
            }
            continue;
        }
        read_ptr += sync;
        bytes_left -= static_cast<size_t>(sync);

        int remaining = static_cast<int>(bytes_left);
        const int error = MP3Decode(s_decoder, &read_ptr, &remaining, s_pcm, 0);
        bytes_left = static_cast<size_t>(remaining);
        if (error != ERR_MP3_NONE) {
            if (error == ERR_MP3_INDATA_UNDERFLOW ||
                error == ERR_MP3_MAINDATA_UNDERFLOW) {
                if (!source->more()) break;
                continue;
            }
            s_bad_frames.fetch_add(1, std::memory_order_relaxed);
            if (bytes_left > 0) {
                ++read_ptr;
                --bytes_left;
            }
            if (++consecutive_failures > 64) {
                Serial.printf("[mp3] sustained decode failure (%d)\n", error);
                s_failure.store(Mp3Failure::UNSUPPORTED, std::memory_order_release);
                result = Mp3State::ERROR_DECODE;
                break;
            }
            continue;
        }
        consecutive_failures = 0;

        MP3FrameInfo info{};
        MP3GetLastFrameInfo(s_decoder, &info);
        s_bitrate.store(static_cast<uint16_t>(info.bitrate / 1000), std::memory_order_release);
        if (info.outputSamps <= 0 || info.nChans < 1 || info.nChans > 2 ||
            info.samprate <= 0) {
            continue;
        }
        if (s_rate.load(std::memory_order_acquire) == 0) {
            s_rate.store(static_cast<uint32_t>(info.samprate),
                         std::memory_order_release);
            s_channels.store(static_cast<uint8_t>(info.nChans),
                             std::memory_order_release);
            Serial.printf("[mp3] %d Hz, %d channel(s), %d kbps\n",
                          info.samprate, info.nChans, info.bitrate / 1000);
            if (!bsp_audio_set_sample_rate(static_cast<uint32_t>(info.samprate))) {
                result = Mp3State::ERROR_AUDIO;
                break;
            }
            bsp_audio_amp(true);
            amplifier_on = true;
        }

        const size_t frame_count = static_cast<size_t>(info.outputSamps / info.nChans);
        const size_t written = info.nChans == 2
            ? bsp_audio_write_stereo(s_pcm, frame_count)
            : bsp_audio_write_mono(s_pcm, frame_count);
        if (written != frame_count) {
            Serial.printf("[mp3] I2S short write (%u/%u frames)\n",
                          static_cast<unsigned>(written),
                          static_cast<unsigned>(frame_count));
            result = Mp3State::ERROR_AUDIO;
            break;
        }
        s_frames.fetch_add(static_cast<uint32_t>(frame_count),
                           std::memory_order_relaxed);
    }

    // Take `source` back from the feeder task before returning -- callers
    // (task_entry's SD path, companion_ui.cpp's network path) may close or
    // free it right after decode() returns, and it must not still be
    // touched from the feeder task's thread by then.
    s_feed_source.store(nullptr, std::memory_order_seq_cst);
    while (!s_feed_idle.load(std::memory_order_seq_cst)) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    if (result == Mp3State::ERROR_OPEN) s_failure.store(source->failure(), std::memory_order_release);
    if (result == Mp3State::ERROR_AUDIO) s_failure.store(Mp3Failure::AUDIO, std::memory_order_release);
    s_buffer_bytes.store(0, std::memory_order_release);
    // Now the only task touching `source` -- safe to close it here rather
    // than leaving that to the caller, so a stopped network source's
    // connection actually drops immediately instead of staying open until
    // reused (see Mp3Source::close()'s doc comment in bsp_mp3.h).
    source->close();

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
        Serial.printf("[mp3] failed to restore %u Hz audio clock\n",
                      static_cast<unsigned>(previous_rate));
        result = Mp3State::ERROR_AUDIO;
    }

    if (result == Mp3State::PLAYING) {
        result = s_stop_requested.load(std::memory_order_acquire)
            ? Mp3State::IDLE : Mp3State::DONE;
    }
    Serial.printf("[mp3] end: %u PCM frames, %u bad frames, %u starves, state=%s, feed_hwm=%u/%u\n",
                  static_cast<unsigned>(s_frames.load()),
                  static_cast<unsigned>(s_bad_frames.load()),
                  static_cast<unsigned>(s_starves.load()),
                  bsp_mp3_state_text(result),
                  static_cast<unsigned>(uxTaskGetStackHighWaterMark(s_feed_task)),
                  static_cast<unsigned>(FEED_STACK_BYTES));
    return result;
}

void task_entry(void*)
{
    for (;;) {
        uint32_t requested = s_play_seq.load(std::memory_order_acquire);
        if (requested == s_done_seq.load(std::memory_order_acquire)) {
            s_shutdown.park_if_requested(false);
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }

        char path[sizeof(s_requested_path)]{};
        Mp3Source* source = nullptr;
        core::AudioOwner owner = core::AudioOwner::NONE;
        if (!bsp_audio_owner_mutex() ||
            xSemaphoreTake(bsp_audio_owner_mutex(), pdMS_TO_TICKS(100)) != pdTRUE) {
            Serial.println("[mp3] request mutex timeout");
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        // Bind the sequence and source under the same mutex. A newer request
        // may have arrived since the idle check above.
        requested = s_play_seq.load(std::memory_order_acquire);
        if (requested == s_done_seq.load(std::memory_order_acquire)) {
            xSemaphoreGive(bsp_audio_owner_mutex());
            continue;
        }
        memcpy(path, s_requested_path, sizeof(path));
        source = s_requested_source;
        owner = s_requested_owner;
        s_active_source.store(source, std::memory_order_seq_cst);
        s_stop_requested.store(false, std::memory_order_release);
        xSemaphoreGive(bsp_audio_owner_mutex());

        Mp3State result = Mp3State::IDLE;
        if (s_cancel_seq.load(std::memory_order_acquire) == requested) {
            result = Mp3State::IDLE;
        } else if (source) {
            result = decode(source, owner);
        } else if (s_file_source.open(path)) {
            result = decode(&s_file_source, owner);
        } else {
            result = Mp3State::ERROR_OPEN;
        }
        // decode() returned: the feeder has let go of `source` and it is closed.
        s_active_source.store(nullptr, std::memory_order_seq_cst);

        if (s_play_seq.load(std::memory_order_acquire) == requested) {
            s_state.store(result, std::memory_order_release);
        }
        s_done_seq.store(requested, std::memory_order_release);
        release_owner_if_current(requested, owner);
    }
}

bool request_play(const char* path, Mp3Source* source, core::AudioOwner owner)
{
    if (owner == core::AudioOwner::NONE || (!source && (!path || path[0] == '\0')) ||
        !bsp_mp3_start()) {
        return false;
    }
    const size_t path_length = path ? strlen(path) : 0;
    if (path && path_length + 1 > sizeof(s_requested_path)) return false;
    if (!bsp_audio_owner_mutex() ||
        xSemaphoreTake(bsp_audio_owner_mutex(), pdMS_TO_TICKS(100)) != pdTRUE) {
        return false;
    }
    if (!s_arbiter.acquire(owner)) {
        xSemaphoreGive(bsp_audio_owner_mutex());
        Serial.printf("[mp3] owner %u rejected; current owner=%u\n",
                      static_cast<unsigned>(owner),
                      static_cast<unsigned>(s_owner.load()));
        return false;
    }

    s_stop_requested.store(true, std::memory_order_release);
    s_requested_source = source;
    s_requested_owner = owner;
    s_owner.store(owner, std::memory_order_release);
    s_resume_owner.store(core::AudioOwner::NONE, std::memory_order_release);
    if (path) {
        memcpy(s_requested_path, path, path_length + 1);
    } else {
        s_requested_path[0] = '\0';
    }
    s_state.store(Mp3State::STARTING, std::memory_order_release);
    s_play_seq.fetch_add(1, std::memory_order_acq_rel);
    xSemaphoreGive(bsp_audio_owner_mutex());
    return true;
}

}  // namespace

bool bsp_mp3_start(void)
{
    if (s_task) return !s_shutdown.requested();
    if (!bsp_audio_owner_mutex()) {
        Serial.println("[mp3] shared audio-owner mutex unavailable");
        return false;
    }
    s_decoder = MP3InitDecoder();
    if (!s_decoder) {
        Serial.println("[mp3] MP3InitDecoder failed");
        return false;
    }
    s_ring_buf = static_cast<uint8_t*>(
        heap_caps_malloc(RING_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!s_ring_buf) {
        Serial.println("[mp3] PSRAM ring buffer allocation failed");
        MP3FreeDecoder(s_decoder);
        s_decoder = nullptr;
        return false;
    }
    s_ring.init(s_ring_buf, RING_BYTES);

    // Feeder stays on core 0 with the WiFi/BT stack it blocks against;
    // decode+I2S-write moves to core 1 so WiFi-side scheduling jitter can
    // no longer stall PCM output directly (Phase 6 step 3).
    TaskHandle_t feed_task = nullptr;
    if (xTaskCreatePinnedToCore(feed_task_entry, "mp3_feed", FEED_STACK_BYTES, nullptr, 1,
                                &feed_task, 0) != pdPASS || !feed_task) {
        Serial.println("[mp3] feeder task creation failed");
        heap_caps_free(s_ring_buf);
        s_ring_buf = nullptr;
        MP3FreeDecoder(s_decoder);
        s_decoder = nullptr;
        return false;
    }
    s_feed_task = feed_task;

    TaskHandle_t task = nullptr;
    if (xTaskCreatePinnedToCore(task_entry, "mp3_decode", 8192, nullptr, 2,
                                &task, 1) != pdPASS || !task) {
        Serial.println("[mp3] decoder task creation failed");
        vTaskDelete(feed_task);
        s_feed_task = nullptr;
        heap_caps_free(s_ring_buf);
        s_ring_buf = nullptr;
        MP3FreeDecoder(s_decoder);
        s_decoder = nullptr;
        return false;
    }
    s_task = task;
    return true;
}

bool bsp_mp3_release_idle(void)
{
    if (!s_task) return true;
    if (s_owner.load(std::memory_order_acquire) != core::AudioOwner::NONE ||
        s_play_seq.load(std::memory_order_acquire) != s_done_seq.load(std::memory_order_acquire) ||
        s_feed_source.load(std::memory_order_acquire) != nullptr ||
        !s_feed_idle.load(std::memory_order_acquire)) return false;
    s_shutdown.request();
    if (!s_shutdown.parked(s_task, s_feed_task)) return false;
    vTaskDelete(s_task);
    vTaskDelete(s_feed_task);
    s_task = nullptr;
    s_feed_task = nullptr;
    MP3FreeDecoder(s_decoder);
    s_decoder = nullptr;
    s_ring.init(nullptr, 0);
    heap_caps_free(s_ring_buf);
    s_ring_buf = nullptr;
    s_requested_source = nullptr;
    s_requested_owner = core::AudioOwner::NONE;
    s_resume_owner.store(core::AudioOwner::NONE, std::memory_order_release);
    s_state.store(Mp3State::IDLE, std::memory_order_release);
    s_shutdown.reset();
    Serial.println("[mp3] idle workers released");
    return true;
}

bool bsp_mp3_play(const char* path, core::AudioOwner owner)
{
    return request_play(path, nullptr, owner);
}

bool bsp_mp3_play_source(Mp3Source* source, core::AudioOwner owner)
{
    return request_play(nullptr, source, owner);
}

bool bsp_mp3_stop(core::AudioOwner owner)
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
    const Mp3State state = s_state.load(std::memory_order_acquire);
    if (state != Mp3State::STARTING && state != Mp3State::PLAYING) {
        const core::AudioOwner resume = s_arbiter.release(owner);
        s_owner.store(core::AudioOwner::NONE, std::memory_order_release);
        s_resume_owner.store(resume, std::memory_order_release);
        s_state.store(Mp3State::IDLE, std::memory_order_release);
    }
    xSemaphoreGive(bsp_audio_owner_mutex());
    return true;
}

bool bsp_mp3_source_busy(const Mp3Source* source)
{
    if (!source) return false;
    // A source is referenced only (a) as the latest request while it has not
    // finished (play_seq != done_seq; task_entry may still pick it up), or
    // (b) as the one decode() is running on, until decode() has taken it back
    // from the feeder and closed it. Both are written under this mutex or
    // before done_seq moves, and only request_play() -- i.e. the caller's own
    // thread -- can make `source` the latest request again. So a false answer
    // stays false until that caller requests it, and the caller may reset it.
    // If the mutex is not available, answer busy: never a false "free".
    if (!bsp_audio_owner_mutex() ||
        xSemaphoreTake(bsp_audio_owner_mutex(), pdMS_TO_TICKS(100)) != pdTRUE) {
        return true;
    }
    const bool pending = s_requested_source == source &&
                         s_play_seq.load(std::memory_order_seq_cst) !=
                             s_done_seq.load(std::memory_order_seq_cst);
    const bool decoding = s_active_source.load(std::memory_order_seq_cst) == source;
    xSemaphoreGive(bsp_audio_owner_mutex());
    return pending || decoding;
}

Mp3State bsp_mp3_state(void) { return s_state.load(std::memory_order_acquire); }
core::AudioOwner bsp_mp3_owner(void) { return s_owner.load(std::memory_order_acquire); }

core::AudioOwner bsp_mp3_take_resume_owner(void)
{
    return s_resume_owner.exchange(core::AudioOwner::NONE,
                                   std::memory_order_acq_rel);
}

uint32_t bsp_mp3_frames_decoded(void) { return s_frames.load(std::memory_order_acquire); }
uint16_t bsp_mp3_bitrate_kbps(void) { return s_bitrate.load(std::memory_order_acquire); }
uint8_t bsp_mp3_buffer_percent(void) {
    const uint32_t bytes = s_buffer_bytes.load(std::memory_order_acquire);
    return static_cast<uint8_t>((bytes > RING_BYTES ? RING_BYTES : bytes) * 100U / RING_BYTES);
}
Mp3Failure bsp_mp3_failure(void) { return s_failure.load(std::memory_order_acquire); }
uint32_t bsp_mp3_play_sequence(void) { return s_play_seq.load(std::memory_order_acquire); }
uint32_t bsp_mp3_done_sequence(void) { return s_done_seq.load(std::memory_order_acquire); }
uint32_t bsp_mp3_sample_rate(void) { return s_rate.load(std::memory_order_acquire); }
uint8_t bsp_mp3_channels(void) { return s_channels.load(std::memory_order_acquire); }
uint32_t bsp_mp3_bad_frames(void) { return s_bad_frames.load(std::memory_order_acquire); }
uint32_t bsp_mp3_starves(void) { return s_starves.load(std::memory_order_acquire); }

const char* bsp_mp3_state_text(Mp3State state)
{
    switch (state) {
        case Mp3State::IDLE: return "idle";
        case Mp3State::STARTING: return "starting";
        case Mp3State::PLAYING: return "playing";
        case Mp3State::DONE: return "done";
        case Mp3State::ERROR_OPEN: return "open error";
        case Mp3State::ERROR_DECODE: return "decode error";
        case Mp3State::ERROR_AUDIO: return "audio error";
        default: return "unknown";
    }
}
