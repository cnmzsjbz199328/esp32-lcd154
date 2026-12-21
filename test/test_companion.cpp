#include <unity.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "apps/app_router.h"
#include "apps/net_diag/app_net_diag.h"
#include "apps/reminder/app_reminder.h"
#include "audio/spectrum_analyzer.h"
#include "audio/stream_buffer.h"
#include "core/input_mapping.h"
#include "core/audio_arbiter.h"
#include "core/reminder.h"
#include "core/time_manager.h"
#include "ecosystem_protocol.h"
#include "net/chunked_decoder.h"
#include "net/json_scan.h"
#include "net/http_stream.h"
#include "render/gfx_canvas.h"
#include "services/http_json.h"
#include "../boards/touch_lcd_154/es8311_volume.h"

void test_track_is_fixed_and_wraps_distances();
void test_game_counts_laps_and_freezes_after_finish();
void test_game_offroad_penalty_and_collision_cooldown_are_bounded();
void test_game_offroad_penalty_changes_speed_and_score();
void test_game_collision_triggers_once_during_cooldown();
void test_game_clean_overtake_rewards_once();
void test_game_restart_resets_finish_state_for_second_run();
void test_rankings_sort_evict_and_round_trip();
void test_identical_ranking_does_not_change_table();
void test_ranking_rejects_bad_header_version_and_order();

// lib/starship_core (test/test_starship.cpp) -- 28 native behavior tests
// covering plan section 8 (voyage/determinism, combat/death, XP+skills,
// pools/encounters, rankings/persistence).
void test_starship_countdown_then_flying_then_results_with_no_input();
void test_starship_speed_bounds_never_stop_or_reverse();
void test_starship_accel_finishes_faster_than_cruise_and_decel_slower_with_same_encounter_count();
void test_starship_same_seed_and_inputs_reproduce_identical_outcome();
void test_starship_autofire_kills_known_position_enemy_exactly_once();
void test_starship_same_tick_multi_hit_causes_single_death();
void test_starship_respawn_invuln_blocks_then_rearms_death();
void test_starship_mass_deaths_still_reach_results_with_saturating_counter();
void test_starship_death_does_not_clear_score_distance_sector_or_xp();
void test_starship_xp_threshold_triggers_skill_exactly_at_third_pickup();
void test_starship_rapid_increases_fire_rate_bounded_by_pool_cap();
void test_starship_spiral_phase_varies_and_stays_bounded();
void test_starship_spread_requests_five_and_partial_spawns_with_drop_recorded();
void test_starship_laser_pierces_with_single_hit_per_target_per_tick();
void test_starship_invincible_blocks_death_and_restores_after();
void test_starship_skill_refresh_replace_and_death_cleanup();
void test_starship_restart_leaves_no_leftover_state();
void test_starship_enemy_pool_full_spawn_fails_without_corrupting_active_entities();
void test_starship_offscreen_recycle_allows_slot_reuse();
void test_starship_each_encounter_event_fires_exactly_once_across_sector_boundaries();
void test_starship_formation_clear_bonus_awarded_once_only();
void test_starship_rankings_fewer_deaths_ranks_above_higher_score();
void test_starship_rankings_same_deaths_higher_score_ranks_above();
void test_starship_rankings_elapsed_never_tiebreaks_and_no_duplicate_insert();
void test_starship_rankings_evict_past_ten_and_round_trip();
void test_starship_rankings_round_trip_empty_table();
void test_starship_rankings_reject_corrupted_magic_version_count_reserved_crc_and_length();
void test_starship_encounter_table_is_fixed_and_within_capacity();

namespace {

class RecordingCanvas final : public render::GfxCanvas {
public:
    RecordingCanvas() { setScreenSize(240, 240); }

    void reset() {
        calls = 0;
        outOfBounds = false;
    }

    void fillScreen(uint16_t) override { ++calls; }
    void drawPixel(int16_t x, int16_t y, uint16_t) override { record(x, y, 1, 1); }
    void drawLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint16_t) override {
        recordPoint(x0, y0);
        recordPoint(x1, y1);
    }
    void drawRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t) override {
        record(x, y, w, h);
    }
    void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t) override {
        record(x, y, w, h);
    }
    void drawRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t, uint16_t) override {
        record(x, y, w, h);
    }
    void fillRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t, uint16_t) override {
        record(x, y, w, h);
    }
    void drawCircle(int16_t x, int16_t y, int16_t r, uint16_t) override {
        record(x - r, y - r, static_cast<int16_t>(2 * r + 1), static_cast<int16_t>(2 * r + 1));
    }
    void fillCircle(int16_t x, int16_t y, int16_t r, uint16_t) override {
        record(x - r, y - r, static_cast<int16_t>(2 * r + 1), static_cast<int16_t>(2 * r + 1));
    }
    void drawText(int16_t x, int16_t y, const char* text, uint16_t, uint8_t size) override {
        const int16_t width = static_cast<int16_t>(std::strlen(text) * 6U * size);
        record(x, y, width, static_cast<int16_t>(8 * size));
    }

    int calls{0};
    bool outOfBounds{false};

private:
    void recordPoint(int16_t x, int16_t y) {
        if (x < 0 || y < 0 || x > vp().getWidth() || y > vp().getHeight()) outOfBounds = true;
        ++calls;
    }

    void record(int16_t x, int16_t y, int16_t w, int16_t h) {
        if (w < 0 || h < 0 || x < 0 || y < 0 ||
            static_cast<int32_t>(x) + w > vp().getWidth() ||
            static_cast<int32_t>(y) + h > vp().getHeight()) {
            outOfBounds = true;
        }
        ++calls;
    }
};

void test_time_and_reminder_are_usable() {
    core::TimeManager time;
    time.update(61.0f);
    TEST_ASSERT_EQUAL_UINT8(39, time.getDateTime().minutes);

    core::ReminderManager reminders;
    const uint32_t id = reminders.add(9, 30, "stand up");
    TEST_ASSERT_NOT_EQUAL(0, id);
    TEST_ASSERT_EQUAL_UINT8(1, reminders.count());
    TEST_ASSERT_EQUAL_INT(0, reminders.tick(9, 30, 0));
    TEST_ASSERT_EQUAL_INT(-1, reminders.tick(9, 30, 1));
}

void test_router_rejects_out_of_range_app_ids() {
    apps::AppRouter router;
    const apps::AppID before = router.getActiveAppID();
    router.switchApp(static_cast<apps::AppID>(255));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(before), static_cast<int>(router.getActiveAppID()));
}

void test_all_phase_one_apps_render_on_240_panel() {
    apps::AppRouter router;
    RecordingCanvas canvas;

    for (uint8_t id = 0; id < apps::AppRouter::APP_COUNT; ++id) {
        router.switchApp(static_cast<apps::AppID>(id));
        canvas.reset();
        router.onUpdate(0.016f);
        router.onRender(canvas);
        TEST_ASSERT_TRUE(canvas.calls > 0);
        TEST_ASSERT_FALSE(canvas.outOfBounds);
    }
}

void test_weather_parser_accepts_worker_nested_payload() {
    const char* json =
        "{\"success\":true,\"weather\":{\"city\":\"ADELAIDE\","
        "\"condition\":\"SUNNY\",\"tempC\":22,\"humidity\":51,"
        "\"pm25\":null,\"airQuality\":null}}";
    core::WeatherData weather{};
    TEST_ASSERT_TRUE(companion::services::parse_weather_json(json, weather));
    TEST_ASSERT_TRUE(weather.synced);
    TEST_ASSERT_EQUAL_STRING("ADELAIDE", weather.city);
    TEST_ASSERT_EQUAL_INT8(22, weather.tempC);
    TEST_ASSERT_EQUAL_UINT16(0, weather.pm25);
}

void test_audio_buffer_and_analyzer_are_bounded() {
    uint8_t storage[16]{};
    audio::StreamBuffer buffer;
    buffer.init(storage, sizeof(storage));
    const uint8_t source[] = {1, 2, 3, 4, 5, 6};
    TEST_ASSERT_EQUAL_UINT(6, buffer.write(source, sizeof(source)));
    uint8_t output[6]{};
    TEST_ASSERT_EQUAL_UINT(6, buffer.read(output, sizeof(output)));
    TEST_ASSERT_EQUAL_MEMORY(source, output, sizeof(source));

    audio::SpectrumAnalyzer analyzer;
    analyzer.init(16000);
    int16_t samples[64]{};
    analyzer.process(samples, 64, 0.016f);
    TEST_ASSERT_TRUE(analyzer.ready());
    for (uint8_t i = 0; i < audio::SpectrumAnalyzer::BANDS; ++i) {
        TEST_ASSERT_TRUE(analyzer.band(i) >= 0.0f);
        TEST_ASSERT_TRUE(analyzer.band(i) <= 1.0f);
    }
}

void test_audio_arbiter_rejects_lower_priority_and_reports_tts_resume() {
    core::AudioArbiter arbiter;
    TEST_ASSERT_TRUE(arbiter.acquire(core::AudioOwner::RADIO));
    TEST_ASSERT_FALSE(arbiter.acquire(core::AudioOwner::MUSIC));
    TEST_ASSERT_TRUE(arbiter.holds(core::AudioOwner::RADIO));
    TEST_ASSERT_TRUE(arbiter.acquire(core::AudioOwner::VOICE_TTS));
    TEST_ASSERT_TRUE(arbiter.holds(core::AudioOwner::VOICE_TTS));
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(core::AudioOwner::RADIO),
        static_cast<int>(arbiter.release(core::AudioOwner::VOICE_TTS)));
    TEST_ASSERT_TRUE(arbiter.acquire(core::AudioOwner::RADIO));
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(core::AudioOwner::NONE),
        static_cast<int>(arbiter.release(core::AudioOwner::RADIO)));
}

void test_companion_key_mapping_matches_touch_intents() {
    TEST_ASSERT_EQUAL_INT(static_cast<int>(core::IntentType::SWIPE_DOWN),
                          static_cast<int>(core::intent_type_for_companion_key("down")));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(core::IntentType::SWIPE_UP),
                          static_cast<int>(core::intent_type_for_companion_key("up")));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(core::IntentType::APP_NEXT),
                          static_cast<int>(core::intent_type_for_companion_key("right")));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(core::IntentType::APP_PREV),
                          static_cast<int>(core::intent_type_for_companion_key("left")));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(core::IntentType::TAP),
                          static_cast<int>(core::intent_type_for_companion_key("enter")));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(core::IntentType::LONG_PRESS),
                          static_cast<int>(core::intent_type_for_companion_key("back")));
}

void test_reminder_touch_and_key_actions_are_equivalent() {
    apps::ReminderApp app;
    app.getReminderManagerMutable().add(9, 30, "first");
    app.getReminderManagerMutable().add(10, 0, "second");
    app.onEnter();

    core::Intent tap{};
    tap.type = core::IntentType::TAP;
    app.onIntent(tap);
    TEST_ASSERT_FALSE(app.getReminderManager().at(0).enabled);

    core::Intent down{};
    down.type = core::IntentType::SWIPE_DOWN;
    app.onIntent(down);
    app.onIntent(tap);
    TEST_ASSERT_FALSE(app.getReminderManager().at(1).enabled);
}

void test_reminder_round_trip_is_reboot_safe() {
    core::ReminderManager before;
    TEST_ASSERT_TRUE(before.add(7, 45, "persist me"));
    before.toggle(before.at(0).id);

    uint8_t blob[512]{};
    const size_t length = before.serialize(blob, sizeof(blob));
    TEST_ASSERT_TRUE(length > 0);

    core::ReminderManager after;
    TEST_ASSERT_TRUE(after.deserialize(blob, length));
    TEST_ASSERT_EQUAL_UINT(1, after.count());
    TEST_ASSERT_EQUAL_UINT8(7, after.at(0).hour);
    TEST_ASSERT_EQUAL_UINT8(45, after.at(0).minute);
    TEST_ASSERT_FALSE(after.at(0).enabled);
}

void test_network_rssi_drives_signal_bars() {
    core::NetworkManager network;
    network.onConnected();
    network.setRssi(-47);
    TEST_ASSERT_EQUAL_UINT8(4, network.signalBars());
    network.setRssi(-78);
    TEST_ASSERT_EQUAL_UINT8(1, network.signalBars());
}

void test_companion_ble_state_fixture_stays_within_256_bytes() {
    char payload[ecp::MAX_MESSAGE_BYTES + 1]{};
    const int length = std::snprintf(
        payload, sizeof(payload),
        "{\"v\":%u,\"rid\":%lu,\"ok\":true,\"code\":\"STATE\","
        "\"body\":{\"uptime_ms\":%lu,\"battery\":{\"mv\":%lu,"
        "\"level\":100,\"charging\":false},\"wifi\":{\"connected\":true,"
        "\"rssi\":-127},\"app\":{\"id\":\"radio\",\"state\":\"active\","
        "\"rc\":2}}}",
        static_cast<unsigned>(ecp::PROTOCOL_VERSION),
        static_cast<unsigned long>(0xFFFFFFFFUL),
        static_cast<unsigned long>(0xFFFFFFFFUL),
        static_cast<unsigned long>(0xFFFFFFFFUL));
    TEST_ASSERT_TRUE(length > 0);
    TEST_ASSERT_TRUE(static_cast<size_t>(length) <= ecp::MAX_MESSAGE_BYTES);
    TEST_ASSERT_TRUE(std::strlen(payload) == static_cast<size_t>(length));
}

void test_unverified_diag_is_not_reported_as_pass() {
    apps::NetDiagApp app;
    app.onEnter();
    TEST_ASSERT_EQUAL_INT(static_cast<int>(apps::DiagStatus::SKIPPED),
                          static_cast<int>(app.itemStatus(apps::NetDiagApp::ITEM_VOICE_WS)));
}

void test_music_json_array_scanner_keeps_fields_in_their_track() {
    const char* json =
        "{\"tracks\":["
        "{\"name\":\"First {Mix}\",\"streamUrl\":\"/one\",\"durationSec\":123},"
        "{\"name\":\"Second\",\"artist\":\"Artist\",\"streamUrl\":\"/two\"}]}";
    const char* begin = nullptr;
    const char* end = nullptr;
    TEST_ASSERT_TRUE(net::find_json_array_element(json, "tracks", 0, begin, end));

    char value[32]{};
    TEST_ASSERT_TRUE(net::extract_json_string_in(begin, end, "name", value, sizeof(value)));
    TEST_ASSERT_EQUAL_STRING("First {Mix}", value);
    TEST_ASSERT_FALSE(net::extract_json_string_in(begin, end, "artist", value, sizeof(value)));
    int32_t duration = 0;
    TEST_ASSERT_TRUE(net::extract_json_int_in(begin, end, "durationSec", duration));
    TEST_ASSERT_EQUAL_INT32(123, duration);

    TEST_ASSERT_TRUE(net::find_json_array_element(json, "tracks", 1, begin, end));
    TEST_ASSERT_TRUE(net::extract_json_string_in(begin, end, "artist", value, sizeof(value)));
    TEST_ASSERT_EQUAL_STRING("Artist", value);
    TEST_ASSERT_FALSE(net::find_json_array_element(json, "tracks", 2, begin, end));
}

void test_radio_resolve_parser_joins_relative_urls_and_rejects_overflow() {
    net::ResolveResult result{};
    TEST_ASSERT_TRUE(net::parse_resolve_response(
        "{\"success\":true,\"url\":\"/api/radio/stream?id=bbc\","
        "\"proxied\":true,\"live\":true}",
        "https://worker.example", result));
    TEST_ASSERT_EQUAL_STRING(
        "https://worker.example/api/radio/stream?id=bbc", result.url);
    TEST_ASSERT_TRUE(result.proxied);
    TEST_ASSERT_TRUE(result.live);

    char oversized[net::MAX_URL_LEN + 32]{};
    std::memset(oversized, 'x', sizeof(oversized) - 1);
    char json[net::MAX_URL_LEN + 64]{};
    std::snprintf(json, sizeof(json),
                  "{\"success\":true,\"url\":\"/%s\"}", oversized);
    TEST_ASSERT_FALSE(net::parse_resolve_response(
        json, "https://worker.example", result));
}

void radio_key(apps::RadioApp& app, const char* key)
{
    core::Intent intent{};
    intent.type = core::intent_type_for_companion_key(key);
    app.onIntent(intent);
}

void radio_tap(apps::RadioApp& app, int16_t x, int16_t y)
{
    core::Intent intent{};
    intent.type = core::IntentType::TAP;
    intent.x = x;
    intent.y = y;
    intent.hasPoint = true;
    app.onIntent(intent);
}

void test_radio_browsing_never_changes_the_active_stream_until_confirmed()
{
    apps::RadioApp app;
    app.setBrowseAutoCommit(false);
    app.onEnter();
    TEST_ASSERT_TRUE(app.browsing());
    TEST_ASSERT_EQUAL_INT(static_cast<int>(core::RadioPlaybackState::STOPPED), static_cast<int>(app.getRadioManager().getPlaybackState()));
    radio_key(app, "right");
    TEST_ASSERT_EQUAL_UINT8(1, app.category());
    TEST_ASSERT_EQUAL_UINT8(1, app.cursor());
    app.onUpdate(3);
    TEST_ASSERT_EQUAL_UINT8(0, app.getRadioManager().getActiveIndex());
    radio_key(app, "enter");
    TEST_ASSERT_FALSE(app.browsing());
    TEST_ASSERT_EQUAL_UINT8(1, app.getRadioManager().getActiveIndex());
    app.getRadioManagerMutable().onStreamReady();
    TEST_ASSERT_TRUE(app.onBack());
    radio_key(app, "right");
    TEST_ASSERT_EQUAL_UINT8(2, app.category());
    TEST_ASSERT_EQUAL_UINT8(1, app.getRadioManager().getActiveIndex());
    radio_key(app, "enter");
    TEST_ASSERT_EQUAL_UINT8(4, app.getRadioManager().getActiveIndex());
    radio_key(app, "right");
    TEST_ASSERT_EQUAL_UINT8(5, app.getRadioManager().getActiveIndex());
    radio_key(app, "right");
    TEST_ASSERT_EQUAL_UINT8(4, app.getRadioManager().getActiveIndex());
}

void test_radio_touch_and_key_selection_pause_back_are_equivalent()
{
    apps::RadioApp touch, key;
    touch.setBrowseAutoCommit(false);
    key.setBrowseAutoCommit(false);
    touch.onEnter(); key.onEnter();
    RecordingCanvas canvas;
    touch.onRender(canvas); // installs hit bounds using the actual text metrics
    radio_tap(touch, 132, 12); // MUSIC
    radio_key(key, "right"); radio_key(key, "right");
    radio_tap(touch, 40, 42);
    radio_key(key, "enter");
    TEST_ASSERT_EQUAL_UINT8(4, touch.getRadioManager().getActiveIndex());
    TEST_ASSERT_EQUAL_UINT8(key.getRadioManager().getActiveIndex(), touch.getRadioManager().getActiveIndex());
    touch.getRadioManagerMutable().onStreamReady(); key.getRadioManagerMutable().onStreamReady();
    radio_tap(touch, 120, 180); radio_key(key, "enter");
    TEST_ASSERT_EQUAL_INT(static_cast<int>(core::RadioPlaybackState::PAUSED), static_cast<int>(touch.getRadioManager().getPlaybackState()));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(key.getRadioManager().getPlaybackState()), static_cast<int>(touch.getRadioManager().getPlaybackState()));
    radio_tap(touch, 12, 12);
    TEST_ASSERT_TRUE(key.onBack());
    TEST_ASSERT_TRUE(touch.browsing());
    const uint32_t generation = touch.getRadioManager().connectionSequence();
    radio_tap(touch, 120, 220); // mini player opens the paused stream without reconnecting
    TEST_ASSERT_FALSE(touch.browsing());
    TEST_ASSERT_EQUAL_UINT32(generation, touch.getRadioManager().connectionSequence());
    TEST_ASSERT_TRUE(touch.onBack());
    TEST_ASSERT_FALSE(touch.onBack());
}

void test_radio_button_only_categories_and_single_key_auto_commit()
{
    apps::RadioApp app;
    app.setBrowseAutoCommit(false);
    app.onEnter();
    for (int i = 0; i < 4; ++i) radio_key(app, "down");
    TEST_ASSERT_EQUAL_UINT8(2, app.category());
    radio_key(app, "enter");
    TEST_ASSERT_EQUAL_UINT8(4, app.getRadioManager().getActiveIndex());
    apps::RadioApp legacy;
    legacy.onEnter();
    radio_key(legacy, "down");
    TEST_ASSERT_TRUE(legacy.browsing());
    TEST_ASSERT_EQUAL_UINT8(0, legacy.getRadioManager().getActiveIndex());
    legacy.onUpdate(2.1f);
    TEST_ASSERT_FALSE(legacy.browsing());
    TEST_ASSERT_EQUAL_UINT8(1, legacy.getRadioManager().getActiveIndex());
}

void test_radio_error_layout_retry_and_episode_title_are_bounded()
{
    net::ResolveResult result{};
    TEST_ASSERT_TRUE(net::parse_resolve_response("{\"success\":true,\"url\":\"http://example.org\",\"episodeTitle\":\"News \\\"Today\\\" \\u4e2d\\n\"}", "", result));
    TEST_ASSERT_EQUAL_STRING("News \"Today\"   ", result.episode_title);
    apps::RadioApp app;
    app.setBrowseAutoCommit(false);
    app.onEnter();
    radio_key(app, "enter");
    app.setEpisodeTitle("A long episode title that must wrap over two rows and then safely truncate before the right edge of the display");
    apps::RadioAudioInfo info;
    info.sampleRate = 44100; info.channels = 2; info.bitrateKbps = 128; info.bufferPercent = 62;
    app.setAudioInfo(info);
    auto& manager = app.getRadioManagerMutable();
    manager.onStreamError(core::RadioError::TIMEOUT);
    manager.update(0.25f);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.75f, manager.retryRemainingSeconds());
    TEST_ASSERT_EQUAL_STRING("TIMEOUT", app.statusText());
    RecordingCanvas canvas;
    app.onRender(canvas);
    TEST_ASSERT_FALSE(canvas.outOfBounds);
    manager.onStreamError(core::RadioError::DECODE_FAILED);
    app.onRender(canvas);
    TEST_ASSERT_FALSE(canvas.outOfBounds);
    TEST_ASSERT_EQUAL_STRING("UNSUPPORTED STREAM", app.statusText());
}

// REGISTER 0X32 above 0xBF is digital gain, which clipped loud radio and music.
void test_es8311_volume_never_exceeds_0db_and_round_trips() {
    TEST_ASSERT_EQUAL_UINT8(0x00, es8311_volume::reg_for_percent(0));
    TEST_ASSERT_EQUAL_UINT8(0x00, es8311_volume::reg_for_percent(-5));
    TEST_ASSERT_EQUAL_UINT8(0xBF, es8311_volume::reg_for_percent(100));
    TEST_ASSERT_EQUAL_UINT8(0xBF, es8311_volume::reg_for_percent(250));
    TEST_ASSERT_EQUAL_UINT8(0xBF - 80, es8311_volume::reg_for_percent(1));   // -40 dB
    TEST_ASSERT_EQUAL_UINT8(0xBF - 20, es8311_volume::reg_for_percent(75));  // -10 dB

    uint8_t previous = 0;
    for (int pct = -10; pct <= 110; ++pct) {
        const uint8_t reg = es8311_volume::reg_for_percent(pct);
        TEST_ASSERT_TRUE(reg <= 0xBF);
        TEST_ASSERT_TRUE(reg >= previous);  // louder never maps lower
        previous = reg;
        if (pct >= 1 && pct <= 100) {
            const int back = es8311_volume::percent_for_reg(reg);
            TEST_ASSERT_TRUE(back >= pct - 1 && back <= pct + 1);
        }
    }
    TEST_ASSERT_EQUAL_INT(0, es8311_volume::percent_for_reg(0x00));
    TEST_ASSERT_EQUAL_INT(100, es8311_volume::percent_for_reg(0xFF));
    TEST_ASSERT_EQUAL_INT(1, es8311_volume::percent_for_reg(0x01));
}

// Feeds `framed` to a fresh decoder in two reads split at `cut` and returns
// the payload it hands back. `decoder` is left in its final state.
std::string dechunk_split(net::ChunkedDecoder& decoder, const std::string& framed, size_t cut)
{
    decoder.reset();
    std::string payload;
    const size_t pieces[2][2] = {{0, cut}, {cut, framed.size()}};
    for (const auto& piece : pieces) {
        std::string scratch = framed.substr(piece[0], piece[1] - piece[0]);
        uint8_t* bytes = reinterpret_cast<uint8_t*>(&scratch[0]);
        const size_t n = decoder.decode(bytes, scratch.size());
        payload.append(scratch, 0, n);
    }
    return payload;
}

// FIP and BBC World Service answer HTTP/1.1 with chunked framing; its size
// lines reached the MP3 decoder and crackled 4-5 times a second.
void test_chunked_decoder_strips_framing_at_every_split_point()
{
    std::string payload;
    for (int i = 0; i < 300; ++i) {
        // MP3-like bytes, including sync words and CR/LF inside the payload.
        static const unsigned char kPattern[] = {0xFF, 0xFB, '\r', '\n', '0', ';', 0x00, 0x90};
        payload.push_back(static_cast<char>(kPattern[(i * 7) % sizeof(kPattern)] ^ (i & 0x10)));
    }
    std::string framed = "a\r\n" + payload.substr(0, 10) + "\r\n";
    framed += "1F;name=\"x\"\r\n" + payload.substr(10, 31) + "\r\n";
    framed += "103 \r\n" + payload.substr(41) + "\r\n";  // padding before CRLF
    framed += "0\r\nX-Trailer: 1\r\n\r\nNOT PAYLOAD";

    net::ChunkedDecoder decoder;
    for (size_t cut = 0; cut <= framed.size(); ++cut) {
        const std::string out = dechunk_split(decoder, framed, cut);
        TEST_ASSERT_EQUAL_UINT32(payload.size(), out.size());
        TEST_ASSERT_TRUE(out == payload);
        TEST_ASSERT_TRUE(decoder.done());
        TEST_ASSERT_FALSE(decoder.failed());
    }

    // The shape FIP sends (4096 B chunks), read in MSS-sized pieces.
    std::string fip_payload;
    std::string fip;
    for (int chunk = 0; chunk < 3; ++chunk) {
        const std::string body(4096, static_cast<char>(0xF0 + chunk));
        fip_payload += body;
        fip += "1000\r\n" + body + "\r\n";
    }
    decoder.reset();
    std::string out;
    for (size_t at = 0; at < fip.size(); at += 1436) {
        std::string scratch = fip.substr(at, 1436);
        out.append(scratch, 0, decoder.decode(reinterpret_cast<uint8_t*>(&scratch[0]), scratch.size()));
    }
    TEST_ASSERT_TRUE(out == fip_payload);
    TEST_ASSERT_FALSE(decoder.done());  // a live stream never sends the last chunk
    TEST_ASSERT_FALSE(decoder.failed());

    // Bare LF line ends are tolerated.
    TEST_ASSERT_TRUE(dechunk_split(decoder, "3\nabc\n0\n\n", 4) == "abc");
    TEST_ASSERT_TRUE(decoder.done());
}

void test_chunked_decoder_rejects_malformed_framing()
{
    net::ChunkedDecoder decoder;
    TEST_ASSERT_TRUE(dechunk_split(decoder, "zz\r\nab", 3).empty());
    TEST_ASSERT_TRUE(decoder.failed());
    TEST_ASSERT_TRUE(dechunk_split(decoder, "\r\nabc", 1).empty());  // no size digits
    TEST_ASSERT_TRUE(decoder.failed());
    TEST_ASSERT_TRUE(dechunk_split(decoder, "123456789\r\n", 5).empty());  // over 32 bits
    TEST_ASSERT_TRUE(decoder.failed());

    // The payload before the fault is kept; nothing after it is passed on.
    TEST_ASSERT_TRUE(dechunk_split(decoder, "3\r\nabcX\r\n2\r\nde\r\n", 7) == "abc");
    TEST_ASSERT_TRUE(decoder.failed());
    uint8_t more[] = {'2', '\r', '\n', 'd', 'e'};
    TEST_ASSERT_EQUAL_UINT32(0, decoder.decode(more, sizeof(more)));
    TEST_ASSERT_FALSE(decoder.done());
}

} // namespace

void setUp() {}
void tearDown() {}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_time_and_reminder_are_usable);
    RUN_TEST(test_router_rejects_out_of_range_app_ids);
    RUN_TEST(test_all_phase_one_apps_render_on_240_panel);
    RUN_TEST(test_weather_parser_accepts_worker_nested_payload);
    RUN_TEST(test_audio_buffer_and_analyzer_are_bounded);
    RUN_TEST(test_es8311_volume_never_exceeds_0db_and_round_trips);
    RUN_TEST(test_chunked_decoder_strips_framing_at_every_split_point);
    RUN_TEST(test_chunked_decoder_rejects_malformed_framing);
    RUN_TEST(test_audio_arbiter_rejects_lower_priority_and_reports_tts_resume);
    RUN_TEST(test_companion_key_mapping_matches_touch_intents);
    RUN_TEST(test_reminder_touch_and_key_actions_are_equivalent);
    RUN_TEST(test_reminder_round_trip_is_reboot_safe);
    RUN_TEST(test_network_rssi_drives_signal_bars);
    RUN_TEST(test_companion_ble_state_fixture_stays_within_256_bytes);
    RUN_TEST(test_unverified_diag_is_not_reported_as_pass);
    RUN_TEST(test_music_json_array_scanner_keeps_fields_in_their_track);
    RUN_TEST(test_radio_resolve_parser_joins_relative_urls_and_rejects_overflow);
    RUN_TEST(test_radio_browsing_never_changes_the_active_stream_until_confirmed);
    RUN_TEST(test_radio_touch_and_key_selection_pause_back_are_equivalent);
    RUN_TEST(test_radio_button_only_categories_and_single_key_auto_commit);
    RUN_TEST(test_radio_error_layout_retry_and_episode_title_are_bounded);
    RUN_TEST(test_track_is_fixed_and_wraps_distances);
    RUN_TEST(test_game_counts_laps_and_freezes_after_finish);
    RUN_TEST(test_game_offroad_penalty_and_collision_cooldown_are_bounded);
    RUN_TEST(test_game_offroad_penalty_changes_speed_and_score);
    RUN_TEST(test_game_collision_triggers_once_during_cooldown);
    RUN_TEST(test_game_clean_overtake_rewards_once);
    RUN_TEST(test_game_restart_resets_finish_state_for_second_run);
    RUN_TEST(test_rankings_sort_evict_and_round_trip);
    RUN_TEST(test_identical_ranking_does_not_change_table);
    RUN_TEST(test_ranking_rejects_bad_header_version_and_order);
    RUN_TEST(test_starship_countdown_then_flying_then_results_with_no_input);
    RUN_TEST(test_starship_speed_bounds_never_stop_or_reverse);
    RUN_TEST(test_starship_accel_finishes_faster_than_cruise_and_decel_slower_with_same_encounter_count);
    RUN_TEST(test_starship_same_seed_and_inputs_reproduce_identical_outcome);
    RUN_TEST(test_starship_autofire_kills_known_position_enemy_exactly_once);
    RUN_TEST(test_starship_same_tick_multi_hit_causes_single_death);
    RUN_TEST(test_starship_respawn_invuln_blocks_then_rearms_death);
    RUN_TEST(test_starship_mass_deaths_still_reach_results_with_saturating_counter);
    RUN_TEST(test_starship_death_does_not_clear_score_distance_sector_or_xp);
    RUN_TEST(test_starship_xp_threshold_triggers_skill_exactly_at_third_pickup);
    RUN_TEST(test_starship_rapid_increases_fire_rate_bounded_by_pool_cap);
    RUN_TEST(test_starship_spiral_phase_varies_and_stays_bounded);
    RUN_TEST(test_starship_spread_requests_five_and_partial_spawns_with_drop_recorded);
    RUN_TEST(test_starship_laser_pierces_with_single_hit_per_target_per_tick);
    RUN_TEST(test_starship_invincible_blocks_death_and_restores_after);
    RUN_TEST(test_starship_skill_refresh_replace_and_death_cleanup);
    RUN_TEST(test_starship_restart_leaves_no_leftover_state);
    RUN_TEST(test_starship_enemy_pool_full_spawn_fails_without_corrupting_active_entities);
    RUN_TEST(test_starship_offscreen_recycle_allows_slot_reuse);
    RUN_TEST(test_starship_each_encounter_event_fires_exactly_once_across_sector_boundaries);
    RUN_TEST(test_starship_formation_clear_bonus_awarded_once_only);
    RUN_TEST(test_starship_rankings_fewer_deaths_ranks_above_higher_score);
    RUN_TEST(test_starship_rankings_same_deaths_higher_score_ranks_above);
    RUN_TEST(test_starship_rankings_elapsed_never_tiebreaks_and_no_duplicate_insert);
    RUN_TEST(test_starship_rankings_evict_past_ten_and_round_trip);
    RUN_TEST(test_starship_rankings_round_trip_empty_table);
    RUN_TEST(test_starship_rankings_reject_corrupted_magic_version_count_reserved_crc_and_length);
    RUN_TEST(test_starship_encounter_table_is_fixed_and_within_capacity);
    return UNITY_END();
}
