#ifndef CORE_RADIO_PRESET_H
#define CORE_RADIO_PRESET_H

#include <cstdint>
#include <cmath>
#include "core/constants.h"
#include "core/retry_policy.h"

namespace core {

enum class RadioCategory : uint8_t {
    LIVE_NEWS = 0,
    PODCAST_NEWS,
    MUSIC_STREAM
};

enum class RadioView : uint8_t {
    NOW_PLAYING = 0,
    STATION_LIST
};

enum class RadioPlaybackState : uint8_t {
    STOPPED = 0,
    CONNECTING,
    PLAYING,
    PAUSED,
    ERROR_STATE
};

// Why a connection attempt failed. Kept coarse: the UI has one short line to say
// it in, and the device cannot do anything different about most of them.
enum class RadioError : uint8_t {
    NONE = 0,
    RESOLVE_FAILED,   // the Worker could not turn the preset into a playable URL
    CONNECT_FAILED,   // socket/HTTP failure reaching the stream
    DECODE_FAILED,    // stream reached us but is not decodable audio
    STREAM_ENDED,     // a podcast episode ran to its end
    NO_DECODER,       // URL resolved, but no MP3 decoder is built in yet
    NO_NETWORK,
    SERVER_ERROR,
    STATION_OFFLINE,
    TIMEOUT,
    AUDIO_FAILED
};

inline const char* radioErrorText(RadioError e) {
    switch (e) {
        case RadioError::RESOLVE_FAILED:
        case RadioError::SERVER_ERROR:   return "SERVER ERROR";
        case RadioError::CONNECT_FAILED:
        case RadioError::STATION_OFFLINE: return "STATION OFFLINE";
        case RadioError::NO_NETWORK:     return "NO WIFI";
        case RadioError::TIMEOUT:        return "TIMEOUT";
        case RadioError::AUDIO_FAILED:   return "AUDIO ERROR";
        case RadioError::DECODE_FAILED:  return "UNSUPPORTED STREAM";
        case RadioError::STREAM_ENDED:   return "EPISODE ENDED";
        case RadioError::NO_DECODER:     return "NO DECODER";
        case RadioError::NONE:
        default:                         return "";
    }
}

struct RadioPreset {
    const char* id;
    const char* name;
    const char* categoryName;
    const char* url;
    uint16_t bitrateKbps;
    RadioCategory category;
};

// Preset catalog (Stored in ROM/Flash, no heap)
static constexpr RadioPreset RADIO_PRESETS[] = {
    {
        "bbc_world_live",
        "BBC World Service",
        "LIVE NEWS 24/7",
        "http://stream.live.vc.bbcmedia.co.uk/bbc_world_service",
        128,
        RadioCategory::LIVE_NEWS
    },
    {
        "bbc_global_podcast",
        "BBC Global News",
        "NEWS PODCAST",
        "https://podcasts.files.bbci.co.uk/p02nq0gn.rss",
        128,
        RadioCategory::PODCAST_NEWS
    },
    {
        "npr_news_now",
        "NPR News Now",
        "HOURLY FLASH",
        "https://feeds.npr.org/500005/podcast.xml",
        128,
        RadioCategory::PODCAST_NEWS
    },
    {
        "nhk_world_news",
        "NHK World English",
        "WORLD NEWS",
        "https://www.nhk.or.jp/rj/podcast/rss/english.xml",
        128,
        RadioCategory::PODCAST_NEWS
    },
    {
        "radio_paradise",
        "Radio Paradise",
        "MUSIC MP3",
        "http://stream.radioparadise.com/mp3-128",
        128,
        RadioCategory::MUSIC_STREAM
    },
    {
        "fip_france",
        "FIP Radio France",
        "MUSIC & CULTURE",
        "http://icecast.radiofrance.fr/fip-midfi.mp3",
        128,
        RadioCategory::MUSIC_STREAM
    }
};

constexpr uint8_t RADIO_PRESET_COUNT = sizeof(RADIO_PRESETS) / sizeof(RadioPreset);
constexpr uint8_t SPECTRUM_BANDS = 8;

// Station-list layout in the shared 240x240 design space.
//
// SIMULATOR ONLY. apps/radio/app_radio.cpp no longer reads these: a fixed row
// pitch in design units is exactly what overlapped text on the 128x128 panel,
// because glyphs stay 6x8 px while these shrink with the scale. The firmware
// derives its rows from Viewport::charH() instead. They stay here because
// simulator/simulator.js draws its own 240x240-only copy of this screen and
// still matches these numbers; delete both together or neither.
constexpr float RADIO_HEADER_H      = 28.0f;
constexpr float RADIO_LIST_TOP      = 30.0f;
constexpr float RADIO_ROW_H         = 30.0f;
constexpr float RADIO_LIST_FOOTER_Y = 212.0f;

class RadioManager {
public:
    RadioManager() {
        resetSpectrum();
    }

    uint8_t getPresetCount() const { return RADIO_PRESET_COUNT; }
    uint8_t getActiveIndex() const { return m_activeIndex; }

    const RadioPreset& getActivePreset() const {
        return RADIO_PRESETS[m_activeIndex];
    }

    RadioPlaybackState getPlaybackState() const { return m_state; }
    uint8_t getVolume() const { return m_volume; }

    void nextPreset() {
        m_activeIndex = (m_activeIndex + 1) % RADIO_PRESET_COUNT;
        beginConnect();
    }

    void prevPreset() {
        m_activeIndex = (m_activeIndex + RADIO_PRESET_COUNT - 1) % RADIO_PRESET_COUNT;
        beginConnect();
    }

    // Commit a station chosen from the list: start connecting and go back to
    // now-playing.
    void selectPreset(uint8_t index) {
        if (index < RADIO_PRESET_COUNT) {
            m_activeIndex = index;
            m_view = RadioView::NOW_PLAYING;
            beginConnect();
        }
    }

    RadioView getView() const { return m_view; }
    void setView(RadioView view) { m_view = view; }
    void toggleView() {
        m_view = (m_view == RadioView::NOW_PLAYING) ? RadioView::STATION_LIST
                                                    : RadioView::NOW_PLAYING;
    }

    // Move the selection by +/-1. In the list view this only moves the
    // highlight; in now-playing it also (re)starts playback.
    void stepPreset(int8_t delta) {
        int16_t next = (int16_t)m_activeIndex + delta;
        while (next < 0) next += RADIO_PRESET_COUNT;
        m_activeIndex = (uint8_t)(next % RADIO_PRESET_COUNT);
        if (m_view != RadioView::STATION_LIST) {
            beginConnect();
        }
    }

    void togglePlayPause() {
        if (m_state == RadioPlaybackState::PLAYING || m_state == RadioPlaybackState::CONNECTING) {
            m_state = RadioPlaybackState::PAUSED;
            m_stateTime = 0.0f;
        } else {
            // Resuming from PAUSED/STOPPED, or retrying after ERROR_STATE, all mean
            // the same thing: open the stream again.
            beginConnect();
        }
    }

    // --- Connection lifecycle -------------------------------------------------
    // Driven by the audio layer; the UI only ever reads the result. Kept in core so
    // it stays host-testable with no network or hardware attached.

    void beginConnect() {
        ++m_connectionSequence;
        m_state = RadioPlaybackState::CONNECTING;
        m_lastError = RadioError::NONE;
        m_stateTime = 0.0f;
    }

    // First decoded audio has reached the output.
    void onStreamReady() {
        m_state = RadioPlaybackState::PLAYING;
        m_stateTime = 0.0f;
        m_retry.reset();
    }

    void onStreamError(RadioError reason) {
        m_state = RadioPlaybackState::ERROR_STATE;
        m_lastError = reason;
        m_stateTime = 0.0f;
        m_retry.recordFailure();
    }

    void stop() {
        m_state = RadioPlaybackState::STOPPED;
        m_lastError = RadioError::NONE;
        m_stateTime = 0.0f;
        m_retry.reset();
    }

    RadioError getLastError() const { return m_lastError; }
    uint8_t    getRetryCount() const { return m_retry.attempts(); }
    float      getStateTime() const { return m_stateTime; }

    // Capped exponential backoff, so a station that is down does not turn into a
    // reconnect loop hammering the origin.
    float retryDelaySeconds() const { return m_retry.delaySeconds(); }
    float retryRemainingSeconds() const { return m_retry.remainingSeconds(); }
    uint32_t connectionSequence() const { return m_connectionSequence; }

    // True once an errored stream has waited out its backoff. The caller owns the
    // decision to actually reconnect.
    bool shouldRetry() const {
        return m_state == RadioPlaybackState::ERROR_STATE && m_retry.ready();
    }

    // A connect that never completes must not spin forever showing CONNECTING.
    bool connectTimedOut() const {
        return m_state == RadioPlaybackState::CONNECTING && m_stateTime >= CONNECT_TIMEOUT_S;
    }

    void setVolume(uint8_t vol) {
        if (vol > 100) vol = 100;
        m_volume = vol;
    }

    float getSpectrumBand(uint8_t bandIndex) const {
        if (bandIndex < SPECTRUM_BANDS) {
            return m_spectrum[bandIndex];
        }
        return 0.0f;
    }

    void update(float deltaTime) {
        m_animTime += deltaTime;
        if (m_animTime > 10000.0f) m_animTime = 0.0f; // Prevent float overflow

        m_stateTime += deltaTime;
        if (m_stateTime > 100000.0f) m_stateTime = 100000.0f; // saturate, do not wrap
        if (m_state == RadioPlaybackState::ERROR_STATE) m_retry.tick(deltaTime);

        // A stalled connect becomes a real error so the UI stops lying about it.
        // Deliberately CONNECT_FAILED and not NO_DECODER: a connect that never
        // completes means the network failed, and labelling that "no decoder"
        // would hide the one fact worth showing. NO_DECODER is reported by the
        // resolve path, which is the only place that knows the URL was good.
        if (connectTimedOut()) {
            onStreamError(RadioError::TIMEOUT);
        }

        if (m_state == RadioPlaybackState::PLAYING) {
            for (uint8_t i = 0; i < SPECTRUM_BANDS; ++i) {
                // Compute procedural 8-band audio spectrum bars using sine harmonics
                float phase = m_animTime * (3.0f + i * 1.5f) + (float)i * 0.7f;
                float target = 0.35f + 0.55f * sinf(phase) * sinf(phase * 0.5f);

                // Low-pass filter smoothing for liquid-smooth bar movement
                m_spectrum[i] += (target - m_spectrum[i]) * 10.0f * deltaTime;
                if (m_spectrum[i] < 0.05f) m_spectrum[i] = 0.05f;
                if (m_spectrum[i] > 1.0f)  m_spectrum[i] = 1.0f;
            }
        } else {
            // Decay spectrum bars to 0 when paused or stopped
            for (uint8_t i = 0; i < SPECTRUM_BANDS; ++i) {
                m_spectrum[i] -= m_spectrum[i] * 6.0f * deltaTime;
                if (m_spectrum[i] < 0.01f) m_spectrum[i] = 0.0f;
            }
        }
    }

private:
    void resetSpectrum() {
        for (uint8_t i = 0; i < SPECTRUM_BANDS; ++i) {
            m_spectrum[i] = 0.0f;
        }
    }

    static constexpr float CONNECT_TIMEOUT_S = 15.0f;

    uint8_t            m_activeIndex{0};
    uint32_t           m_connectionSequence{0};
    RadioView          m_view{RadioView::NOW_PLAYING};
    // Nothing is connected until the app asks for it, so the honest initial state
    // is STOPPED â€” RadioApp::onEnter() kicks off the first connect.
    RadioPlaybackState m_state{RadioPlaybackState::STOPPED};
    RadioError         m_lastError{RadioError::NONE};
    RetryPolicy        m_retry{1.0f, 30.0f};
    uint8_t            m_volume{75};
    float              m_animTime{0.0f};
    float              m_stateTime{0.0f};
    float              m_spectrum[SPECTRUM_BANDS]{0.0f};
};

} // namespace core

#endif // CORE_RADIO_PRESET_H
