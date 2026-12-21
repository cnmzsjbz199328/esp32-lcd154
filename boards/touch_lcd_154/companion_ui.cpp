#include "companion_ui.h"

#include <Arduino.h>
#include <string.h>
#include <WiFi.h>

#include "apps/app_router.h"
#include "audio.h"
#include "bsp_aac.h"
#include "bsp_mp3.h"
#include "bsp.h"
#include "companion_canvas.h"
#include "core/input_mapping.h"
#include "display.h"
#include "http_mp3_source.h"
#include "net/http_stream.h"
#include "nvs_settings.h"
#include "home_status.h"
#include "services/backend_config.h"
#include "services/diag_service.h"
#include "services/music_service.h"
#include "services/radio_task.h"

namespace {

class CompanionUi final {
public:
    CompanionUi() : m_canvas(lcd) {}

    void enter(apps::AppID app) {
        if (!m_started) {
            m_canvas.begin();
            load_reminders_once();
            // Services and decoders start on their first actual request.
            // Visiting a companion page must not reserve every worker stack.
            m_started = true;
        }
        m_router.getRadioApp().setBrowseAutoCommit(false);
        m_router.switchApp(app);
        m_radio_generation = 0;
        m_radio_play_seq = 0;
        m_radio_trace = 0xFFFFFFFFU;
        m_last_radio_state = core::RadioPlaybackState::STOPPED;
        m_radio_request_seq = 0;
        m_radio_request_preset[0] = '\0';
        m_radio_connect_pending = false;
        m_radio_last_switch_ms = millis() - SWITCH_DEBOUNCE_MS;  // first connect is immediate
        m_last_update_ms = millis();
        m_last_render_ms = 0;
        m_exit_requested = false;
        m_dirty = true;
        render();
    }

    void step() {
        if (!m_started) return;

        const uint32_t now = millis();
        float delta = static_cast<float>(now - m_last_update_ms) / 1000.0f;
        m_last_update_ms = now;
        if (delta < 0.0f) delta = 0.0f;
        if (delta > 0.25f) delta = 0.25f;

        m_router.setLinkState(home_status_link_state(), home_status_signal_bars());
        m_router.onUpdate(delta);
        update_radio();
        update_music();
        update_diagnostics(WiFi.status() == WL_CONNECTED);
        check_reminders();
        flush_reminders_if_due(now);

        // Animated apps get a bounded 30 FPS refresh while this page is open.
        // No companion rendering occurs while the legacy launcher owns the LCD.
        if (m_dirty || now - m_last_render_ms >= 33) render();
    }

    void render() {
        if (!m_started) return;
        m_router.onRender(m_canvas);
        m_canvas.present();
        m_last_render_ms = millis();
        m_dirty = false;
    }

    void handleIntent(const core::Intent& intent) {
        if (!m_started) return;

        if (intent.type == core::IntentType::LONG_PRESS) {
            if (m_router.getActiveAppID() == apps::AppID::RADIO && m_router.getRadioApp().onBack()) {
                m_dirty = true;
                return;
            }
            m_exit_requested = true;
            return;
        }
        m_router.onIntent(intent);
        m_dirty = true;
    }

    bool exitRequested() const { return m_exit_requested; }

    void end() {
        // Two decode backends can each hold the shared owner slot now (see
        // audio_owner.h) -- stopping only bsp_mp3 here left an AAC-backed
        // Music track running forever after a long-press exit, since
        // nothing else ever observes the teardown once companion_ui_step()
        // stops being called (see bsp_interactive_test_step()).
        const core::AudioOwner mp3_owner = bsp_mp3_owner();
        if (mp3_owner != core::AudioOwner::NONE) {
            bsp_mp3_stop(mp3_owner);
        }
        const core::AudioOwner aac_owner = bsp_aac_owner();
        if (aac_owner != core::AudioOwner::NONE) {
            bsp_aac_stop(aac_owner);
        }
        m_exit_requested = false;
        m_started = false;
    }

    const char* activeAppName() const {
        switch (m_router.getActiveAppID()) {
            case apps::AppID::SCIENCE_LAB: return "science";
            case apps::AppID::REMINDER: return "reminder";
            case apps::AppID::RADIO: return "radio";
            case apps::AppID::MUSIC: return "music";
            case apps::AppID::NET_DIAG: return "netdiag";
            default: return "companion";
        }
    }

    uint8_t radioCategory() const { return m_router.getRadioApp().category(); }

    bool musicAwaitingQuery() const {
        return m_router.getMusicApp().getState() == core::MusicState::IDLE_LISTENING;
    }

    void setMusicQueryDraft(const char* query) {
        m_router.getMusicApp().setQueryDraft(query);
        m_dirty = true;
    }

    void searchMusic(const char* query) {
        if (!query || query[0] == '\0') return;
        m_router.getMusicApp().beginSearch(query);
        m_music.requestSearch(query);
        if (!m_music.available()) {
            m_router.getMusicApp().setSearchFailed(core::MusicError::SEARCH_FAILED);
        }
        m_dirty = true;
    }

private:
    void update_radio() {
        auto& app = m_router.getRadioApp();
        auto& manager = app.getRadioManagerMutable();
        const bool active = m_router.getActiveAppID() == apps::AppID::RADIO;
        if (!active) return;
        const uint32_t now = millis();
        if (manager.shouldRetry()) manager.beginConnect();
        auto state = manager.getPlaybackState();

        // A generation identifies one connect attempt, even for the same station.
        // Invalidate old resolve/decoder results before observing their state.
        if (state == core::RadioPlaybackState::CONNECTING &&
            manager.connectionSequence() != m_radio_generation) {
            m_radio_generation = manager.connectionSequence();
            m_radio_request_seq = 0;
            m_radio_play_seq = 0;
            app.setAudioInfo(apps::RadioAudioInfo{});
            app.setEpisodeTitle("");
            if (bsp_mp3_owner() == core::AudioOwner::RADIO) bsp_mp3_stop(core::AudioOwner::RADIO);
            strncpy(m_radio_request_preset, manager.getActivePreset().id, sizeof(m_radio_request_preset) - 1);
            m_radio_request_preset[sizeof(m_radio_request_preset) - 1] = 0;
            m_radio_resolve_due_ms = now - m_radio_last_switch_ms >= SWITCH_DEBOUNCE_MS
                ? now : now + SWITCH_DEBOUNCE_MS;
            m_radio_last_switch_ms = now;
            m_radio_connect_pending = true;
        }
        if (state == core::RadioPlaybackState::CONNECTING && WiFi.status() != WL_CONNECTED) {
            manager.onStreamError(core::RadioError::NO_NETWORK);
            state = manager.getPlaybackState();
        }
        if (m_radio_connect_pending) {
            if (state != core::RadioPlaybackState::CONNECTING) m_radio_connect_pending = false;
            else if (static_cast<int32_t>(now - m_radio_resolve_due_ms) >= 0) {
                m_radio_connect_pending = false;
                m_radio_request_seq = m_radio.requestResolve(m_radio_request_preset);
                Serial.printf("[companion/radio] request %s seq=%u\n", m_radio_request_preset,
                              static_cast<unsigned>(m_radio_request_seq));
                if (!m_radio_request_seq) manager.onStreamError(core::RadioError::SERVER_ERROR);
            }
        }
        companion::services::RadioResolveResult result{};
        while (m_radio.consume(result)) {
            if (!m_radio_request_seq || result.request_seq != m_radio_request_seq ||
                strcmp(result.preset_id, manager.getActivePreset().id) != 0 ||
                manager.getPlaybackState() != core::RadioPlaybackState::CONNECTING) continue;
            if (result.error != core::RadioError::NONE) manager.onStreamError(result.error);
            else {
                app.setEpisodeTitle(result.episode_title);
                HttpMp3Source* source = free_source(m_radio_sources);
                if (!source) manager.onStreamError(core::RadioError::CONNECT_FAILED);
                else {
                    source->reset(result.stream_url);
                    if (bsp_mp3_play_source(source, core::AudioOwner::RADIO)) {
                        m_radio_play_seq = bsp_mp3_play_sequence();
                    } else manager.onStreamError(core::RadioError::CONNECT_FAILED);
                }
            }
        }
        state = manager.getPlaybackState();
        if (m_radio_play_seq && bsp_mp3_play_sequence() == m_radio_play_seq &&
            (state == core::RadioPlaybackState::CONNECTING || state == core::RadioPlaybackState::PLAYING)) {
            const auto mp3 = bsp_mp3_state();
            apps::RadioAudioInfo info;
            if (mp3 != Mp3State::STARTING) {
                info.sampleRate = bsp_mp3_sample_rate();
                info.bitrateKbps = bsp_mp3_bitrate_kbps();
                info.channels = bsp_mp3_channels();
                info.bufferPercent = bsp_mp3_buffer_percent();
                info.starves = bsp_mp3_starves();
            }
            app.setAudioInfo(info);
            // PLAYING in the worker includes its initial buffering interval.
            // Only actual PCM proves the station is playing.
            if (mp3 == Mp3State::PLAYING && bsp_mp3_frames_decoded() > 0 && state == core::RadioPlaybackState::CONNECTING) {
                manager.onStreamReady();
            }
            // Ownership is already NONE after a terminal state; use request IDs.
            if (bsp_mp3_done_sequence() == m_radio_play_seq) {
                if (mp3 == Mp3State::ERROR_OPEN || mp3 == Mp3State::ERROR_DECODE || mp3 == Mp3State::ERROR_AUDIO) {
                    core::RadioError error = core::RadioError::CONNECT_FAILED;
                    switch (bsp_mp3_failure()) {
                        case Mp3Failure::NO_NETWORK: error = core::RadioError::NO_NETWORK; break;
                        case Mp3Failure::OFFLINE: error = core::RadioError::STATION_OFFLINE; break;
                        case Mp3Failure::TIMEOUT: error = core::RadioError::TIMEOUT; break;
                        case Mp3Failure::UNSUPPORTED: error = core::RadioError::DECODE_FAILED; break;
                        case Mp3Failure::AUDIO: error = core::RadioError::AUDIO_FAILED; break;
                        default: break;
                    }
                    manager.onStreamError(error);
                    m_radio_play_seq = 0;
                } else if (mp3 == Mp3State::DONE) {
                    manager.onStreamError(core::RadioError::STREAM_ENDED);
                    m_radio_play_seq = 0;
                }
            }
        }
        state = manager.getPlaybackState();
        if (state != core::RadioPlaybackState::CONNECTING && state != core::RadioPlaybackState::PLAYING) {
            app.clearBuffer();
            if (bsp_mp3_owner() == core::AudioOwner::RADIO) bsp_mp3_stop(core::AudioOwner::RADIO);
            m_radio_connect_pending = false;
            m_radio_play_seq = 0;
        }
        const uint32_t trace = static_cast<uint32_t>(app.browsing()) |
            (static_cast<uint32_t>(app.category()) << 1) | (static_cast<uint32_t>(app.cursor()) << 3) |
            (static_cast<uint32_t>(state) << 7) | (static_cast<uint32_t>(manager.getLastError()) << 10);
        if (trace != m_radio_trace) {
            m_radio_trace = trace;
            Serial.printf("[radio/ui] page=%u cat=%u sel=%u state=%u err=%u station=%u\n",
                app.browsing() ? 0U : 1U, app.category(), app.cursor(),
                static_cast<unsigned>(state), static_cast<unsigned>(manager.getLastError()), manager.getActiveIndex());
            m_dirty = true;
        }
    }

    // A source no decode task can still touch (bsp_mp3_source_busy()). Only
    // this UI thread passes these slots to bsp_mp3_play_source(), so a free
    // slot stays free until it is played. bsp_mp3 holds at most two sources
    // (the one decoding and the latest request), so one of three is always
    // free and a slow HTTPS open can no longer have its slot reset under it.
    template <size_t N>
    static HttpMp3Source* free_source(HttpMp3Source (&slots)[N]) {
        for (HttpMp3Source& slot : slots) {
            if (!bsp_mp3_source_busy(&slot)) return &slot;
        }
        return nullptr;
    }

    void update_music() {
        core::MusicTrackItem items[core::MUSIC_MAX_RESULTS]{};
        size_t count = 0;
        core::MusicError error = core::MusicError::NONE;
        if (m_music.consume(items, count, error)) {
            if (error == core::MusicError::NONE && count > 0) {
                m_router.getMusicApp().setSearchResults(items, count);
            } else {
                m_router.getMusicApp().setSearchFailed(
                    error == core::MusicError::NONE ? core::MusicError::NO_RESULTS : error);
            }
            m_dirty = true;
        }

        auto& app = m_router.getMusicApp();
        const core::MusicState state = app.getState();

        if (bsp_mp3_owner() == core::AudioOwner::MUSIC) {
            const Mp3State mp3_state = bsp_mp3_state();
            if (mp3_state == Mp3State::PLAYING) {
                // Real playback position, polled every frame; the progress bar
                // only ever moves because the decoder actually produced PCM.
                // Gated on the app's own state (not just the decoder's) so a
                // pause that hasn't reached the still-PLAYING decoder yet
                // doesn't get reported as progress -- onPlaybackProgress()
                // would otherwise flip a fresh PAUSED back to PLAYING.
                if (state == core::MusicState::PLAYING) {
                    const uint32_t rate = bsp_mp3_sample_rate();
                    if (rate > 0) {
                        const uint16_t current_sec =
                            static_cast<uint16_t>(bsp_mp3_frames_decoded() / rate);
                        app.onPlaybackProgress(current_sec, 0);
                    }
                }
            } else if (mp3_state != m_last_music_mp3_state) {
                if (mp3_state == Mp3State::DONE) {
                    app.onPlaybackEnded();
                } else if (mp3_state == Mp3State::ERROR_OPEN ||
                           mp3_state == Mp3State::ERROR_DECODE ||
                           mp3_state == Mp3State::ERROR_AUDIO) {
                    app.onPlaybackError(core::MusicError::STREAM_FAILED);
                }
                m_dirty = true;
            }
            m_last_music_mp3_state = mp3_state;
        }

        if (bsp_aac_owner() == core::AudioOwner::MUSIC) {
            // Mirrors the bsp_mp3_owner() block above -- same progress/error
            // reporting shape, just against the AAC decode backend. Music
            // owns exactly one of the two backends at a time (the router
            // picks one based on Content-Type), never both.
            const AacState aac_state = bsp_aac_state();
            if (aac_state == AacState::PLAYING) {
                if (state == core::MusicState::PLAYING) {
                    const uint32_t rate = bsp_aac_sample_rate();
                    if (rate > 0) {
                        const uint16_t current_sec =
                            static_cast<uint16_t>(bsp_aac_frames_decoded() / rate);
                        app.onPlaybackProgress(current_sec, 0);
                    }
                }
            } else if (aac_state != m_last_music_aac_state) {
                if (aac_state == AacState::DONE) {
                    app.onPlaybackEnded();
                } else if (aac_state == AacState::ERROR_OPEN ||
                           aac_state == AacState::ERROR_DECODE ||
                           aac_state == AacState::ERROR_AUDIO) {
                    app.onPlaybackError(core::MusicError::STREAM_FAILED);
                }
                m_dirty = true;
            }
            m_last_music_aac_state = aac_state;
        }

        // selectTrack()/resume both land the app in PLAYING optimistically;
        // any transition into it (a newly chosen track, or PAUSED -> PLAYING
        // from the confirm key) is this device's cue to actually start the
        // decoder on that track's stream. A track never truly "resumes" mid
        // stream -- there is nowhere buffered to resume from -- so this
        // restarts it from the top, the same simplification radio makes for
        // a paused live station.
        //
        // Which decoder backend plays it (MP3 or AAC) isn't hardcoded here --
        // route_music_url() picks based on the resolved URL's text (see
        // http_mp3_source.h); don't assume Music always means AAC going
        // forward even though today's JioSaavn results always are.
        if (state == core::MusicState::PLAYING && m_last_music_state != state) {
            const core::MusicTrackItem& track = app.getResult(app.getSelectedIndex());
            char stream_url[net::MAX_URL_LEN]{};
            const bool joined = net::join_backend_url(
                companion::services::backend_base_url(), track.streamUrl,
                stream_url, sizeof(stream_url));
            if (!joined ||
                !route_music_url(stream_url, core::AudioOwner::MUSIC, free_source(m_music_sources))) {
                app.onPlaybackError(core::MusicError::STREAM_FAILED);
                m_dirty = true;
            }
        }
        if (state != core::MusicState::PLAYING && m_last_music_state != state) {
            if (bsp_mp3_owner() == core::AudioOwner::MUSIC) {
                bsp_mp3_stop(core::AudioOwner::MUSIC);
            }
            if (bsp_aac_owner() == core::AudioOwner::MUSIC) {
                bsp_aac_stop(core::AudioOwner::MUSIC);
            }
        }
        m_last_music_state = state;
    }

    void update_diagnostics(bool wifi_connected) {
        auto& app = m_router.getNetDiagApp();
        if (app.consumeRunRequest() && !app.isRunning()) {
            for (uint8_t i = 0; i < apps::NetDiagApp::NET_ITEM_COUNT; ++i) {
                app.setItemTesting(i);
            }
            app.setItemResult(apps::NetDiagApp::ITEM_AUDIO,
                              bsp_audio_ready() ? apps::DiagStatus::OK : apps::DiagStatus::FAILED,
                              bsp_audio_ready() ? "Codec ready" : "Codec unavailable");
            app.setRunning(true);
            m_diag.request(wifi_connected);
            if (!m_diag.available()) {
                for (uint8_t i = 0; i < apps::NetDiagApp::NET_ITEM_COUNT; ++i) {
                    app.setItemResult(i, apps::DiagStatus::FAILED, "Diag task unavailable");
                }
                app.setRunning(false);
            }
        }

        companion::services::DiagResult result{};
        while (m_diag.consume(result)) {
            const apps::DiagStatus status =
                result.outcome == companion::services::DiagOutcome::OK
                    ? apps::DiagStatus::OK
                    : result.outcome == companion::services::DiagOutcome::TESTING
                          ? apps::DiagStatus::TESTING
                          : result.outcome == companion::services::DiagOutcome::SKIPPED
                                ? apps::DiagStatus::SKIPPED : apps::DiagStatus::FAILED;
            app.setItemResult(result.item, status, result.detail);
            if (result.item + 1 >= apps::NetDiagApp::NET_ITEM_COUNT) {
                app.setRunning(false);
            }
        }
    }

    void load_reminders_once() {
        if (m_reminders_loaded) return;
        uint8_t blob[512]{};
        size_t length = 0;
        if (ecp::settings::get_reminder_blob(blob, sizeof(blob), length) &&
            !m_router.getReminderApp().getReminderManagerMutable().deserialize(blob, length)) {
            Serial.println("[companion/reminder] ignored invalid v1 NVS blob");
        }
        m_router.getReminderApp().getReminderManagerMutable().clearDirty();
        m_reminders_loaded = true;
    }

    void check_reminders() {
        const auto& clock = home_status_time();
        const auto& dt = clock.getDateTime();
        auto& reminders = m_router.getReminderApp();
        reminders.setClock(dt.hours, dt.minutes, dt.seconds);
        if (!m_clock_was_synced && !clock.isSynced()) return;

        const uint32_t minute_key = (static_cast<uint32_t>(dt.year) * 366U +
                                     static_cast<uint32_t>(dt.month) * 31U + dt.day) *
                                    1440U + dt.hours * 60U + dt.minutes;
        if (minute_key == m_last_reminder_minute) return;
        m_last_reminder_minute = minute_key;
        m_clock_was_synced = true;
        if (reminders.checkAlarmTrigger() >= 0 && bsp_audio_ready()) {
            bsp_audio_tone(880, 120, 30);
        }
    }

    void flush_reminders_if_due(uint32_t now) {
        auto& manager = m_router.getReminderApp().getReminderManagerMutable();
        if (!manager.isDirty()) {
            m_reminder_save_due = 0;
            return;
        }
        if (m_reminder_save_due == 0) m_reminder_save_due = now + 1000;
        if (static_cast<int32_t>(now - m_reminder_save_due) < 0) return;

        uint8_t blob[512]{};
        const size_t length = manager.serialize(blob, sizeof(blob));
        if (length > 0 && ecp::settings::set_reminder_blob(blob, length)) {
            manager.clearDirty();
            Serial.printf("[companion/reminder] persisted v1 blob (%u bytes)\n",
                          static_cast<unsigned>(length));
        } else {
            Serial.println("[companion/reminder] NVS write failed; will retry");
        }
        m_reminder_save_due = 0;
    }

    apps::AppRouter m_router;
    TouchLcdCompanionCanvas m_canvas;
    companion::services::DiagService m_diag;
    companion::services::MusicService m_music;
    companion::services::RadioTask m_radio;
    core::RadioPlaybackState m_last_radio_state{core::RadioPlaybackState::STOPPED};
    Mp3State m_last_radio_mp3_state{Mp3State::IDLE};
    // Several instances, never one reused in place: a station/track switch
    // keeps the previous owner (RADIO/MUSIC never releases the arbiter
    // between same-owner switches), so the decode+feed tasks may still be
    // mid-read() -- or mid-TLS-handshake for seconds -- on an earlier
    // HttpMp3Source when the UI task starts the next one. Resetting a source
    // they still use raced net::HttpStreamClient teardown against that read
    // (a real-hardware reset). Two slots alternated per switch still allowed
    // it: two quick switches during one slow HTTPS open came back to the slot
    // being opened. Now a slot is reset only if bsp_mp3_source_busy() says no
    // task can touch it, and three slots guarantee one such slot exists.
    static constexpr uint8_t SOURCE_SLOTS = 3;
    // A station switch within this long of the previous one waits for quiet.
    static constexpr uint32_t SWITCH_DEBOUNCE_MS = 600;
    HttpMp3Source m_radio_sources[SOURCE_SLOTS];
    uint32_t m_radio_request_seq{0};
    uint32_t m_radio_generation{0};
    uint32_t m_radio_play_seq{0};
    uint32_t m_radio_trace{0xFFFFFFFFU};
    char m_radio_request_preset[32]{};
    bool m_radio_connect_pending{false};
    uint32_t m_radio_resolve_due_ms{0};
    uint32_t m_radio_last_switch_ms{0};
    core::MusicState m_last_music_state{core::MusicState::IDLE_LISTENING};
    Mp3State m_last_music_mp3_state{Mp3State::IDLE};
    AacState m_last_music_aac_state{AacState::IDLE};
    HttpMp3Source m_music_sources[SOURCE_SLOTS];  // see m_radio_sources
    uint32_t m_last_update_ms{0};
    uint32_t m_last_render_ms{0};
    bool m_started{false};
    bool m_dirty{false};
    bool m_exit_requested{false};
    bool m_reminders_loaded{false};
    bool m_clock_was_synced{false};
    uint32_t m_last_reminder_minute{0xFFFFFFFFU};
    uint32_t m_reminder_save_due{0};
};

CompanionUi s_companion_ui;

core::Intent intent_for_key(const char* key) {
    core::Intent intent{};
    intent.timestamp = millis();
    intent.type = core::intent_type_for_companion_key(key);
    return intent;
}

} // namespace

void companion_ui_enter(apps::AppID app) { s_companion_ui.enter(app); }
void companion_ui_step() { s_companion_ui.step(); }
void companion_ui_render() { s_companion_ui.render(); }
void companion_ui_handle_intent(const core::Intent& intent) { s_companion_ui.handleIntent(intent); }
bool companion_ui_exit_requested() { return s_companion_ui.exitRequested(); }
void companion_ui_end() { s_companion_ui.end(); }
const char* companion_ui_active_app_name() { return s_companion_ui.activeAppName(); }
uint8_t companion_ui_radio_category() { return s_companion_ui.radioCategory(); }
bool companion_ui_music_awaiting_query() { return s_companion_ui.musicAwaitingQuery(); }
void companion_ui_music_set_query_draft(const char* query) {
    s_companion_ui.setMusicQueryDraft(query);
}
void companion_ui_music_search(const char* query) { s_companion_ui.searchMusic(query); }

void companion_ui_handle_key(const char* key, int16_t x, int16_t y) {
    auto intent = intent_for_key(key);
    if (x >= 0 && y >= 0) { intent.x = x; intent.y = y; intent.hasPoint = true; }
    s_companion_ui.handleIntent(intent);
}
