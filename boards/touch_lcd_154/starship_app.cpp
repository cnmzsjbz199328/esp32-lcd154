#include "starship_app.h"

#include <Arduino.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "imu.h"
#include "nvs_settings.h"
#include "starship_audio.h"
#include "starship_game.h"
#include "starship_rankings.h"
#include "starship_renderer.h"

namespace {

// ---- local/remote input fusion constants -------------------------------
// Mirrors racer_app.cpp's proven values exactly (plan section 4.2: "reuse
// Racer's proven remote-axis sign convention, don't re-derive it"). The
// steering axis (ax/local, mirrored for remote) maps 1:1 to Racer's
// steering; the throttle axis (ay) reuses Racer's pitch axis unchanged --
// same board, same mounting, same empirically-verified signs.
constexpr uint32_t kRemoteTimeoutMs = 300;
constexpr uint32_t kLocalSampleTimeoutMs = 350;
constexpr uint32_t kRenderIntervalMs = 33;
constexpr float kLocalFilterAlpha = 0.25f;
constexpr float kAccelDeadzoneG = 0.04f;
constexpr float kLocalSteeringSign = 1.0f;
constexpr float kLocalThrottleSign = 1.0f;
/* Cardputer IMU mounting is mirrored relative to this target board -- see
 * racer_app.cpp's identical comment. Kept local to the remote boundary; not
 * a statement about the QMI8658 axis mapping and must not alter semantic
 * BLE left/right keys. */
constexpr float kRemoteSteeringSign = -1.0f;
constexpr float kLocalSteeringScale = 1.45f;
constexpr float kLocalThrottleScale = 1.15f;
constexpr uint32_t kKeyPulseMs = 120;

struct RemoteImu {
    bool valid;
    uint32_t seq;
    int16_t ax;
    int16_t ay;
    int16_t az;
    int16_t gx;
    int16_t gy;
    int16_t gz;
    uint32_t received_ms;
};

starship::StarshipGame s_game;
starship::StarshipRankings s_rankings;
StarshipRenderer s_renderer;
RemoteImu s_remote = {};

bool s_active = false;
bool s_exit_requested = false;
bool s_remote_was_active = false;
bool s_remote_left_held = false;
bool s_remote_right_held = false;
bool s_remote_accel_held = false;
bool s_remote_decel_held = false;
int8_t s_pulse_steering = 0;
uint32_t s_pulse_until_ms = 0;
uint32_t s_last_render_ms = 0;
uint32_t s_last_local_sample_ms = 0;
uint32_t s_last_imu_failure_log_ms = 0;
uint32_t s_last_remote_activity_ms = 0;
float s_local_steering = 0.0f;
float s_local_throttle = 0.0f;

// ---- fixed-tick accumulator (plan section 5.3) --------------------------
uint32_t s_accumulator_ms = 0;
uint32_t s_last_step_ms = 0;
bool s_catchup_overflow_logged = false;

// ---- event-counter edge detection (core exposes monotonic counters; the
// app compares them tick-to-tick instead of the core depending on a
// callback/Serial/board enum -- plan section 5.4). ------------------------
uint32_t s_last_kills_total = 0;
uint16_t s_last_deaths = 0;
uint32_t s_last_skill_activations = 0;
uint32_t s_last_sector_transitions = 0;
uint32_t s_last_enemy_pool_drops = 0;
uint32_t s_last_player_bullet_pool_drops = 0;
uint32_t s_last_enemy_bullet_pool_drops = 0;
uint32_t s_last_pickup_pool_drops = 0;
uint32_t s_last_particle_pool_drops = 0;
uint8_t s_last_player_bullet_active_count = 0;
uint8_t s_last_xp_progress = 0;
bool s_finish_processed = false;
uint8_t s_current_rank = 0;
uint32_t s_seed = 1;

float clamp_value(float value, float low, float high)
{
    return std::max(low, std::min(value, high));
}

float apply_deadzone(float value, float deadzone, float range)
{
    const float magnitude = std::fabs(value);
    if (magnitude <= deadzone) return 0.0f;
    return std::copysign(clamp_value((magnitude - deadzone) / range, 0.0f, 1.0f), value);
}

const char* state_name(starship::StarshipState state)
{
    switch (state) {
        case starship::StarshipState::Ready: return "ready";
        case starship::StarshipState::Countdown: return "countdown";
        case starship::StarshipState::Flying: return "flying";
        case starship::StarshipState::Results: return "results";
    }
    return "ready";
}

const char* skill_name(starship::SkillType skill)
{
    switch (skill) {
        case starship::SkillType::None: return "none";
        case starship::SkillType::Rapid: return "rapid";
        case starship::SkillType::Spiral: return "spiral";
        case starship::SkillType::Spread: return "spread";
        case starship::SkillType::Laser: return "laser";
        case starship::SkillType::Invincible: return "invincible";
    }
    return "none";
}

bool remote_fresh(uint32_t now_ms)
{
    return s_remote.valid && now_ms - s_remote.received_ms <= kRemoteTimeoutMs;
}

// Page exit / BLE disconnect / input timeout must all uniformly clear held
// keys, IMU state and direction/speed pulses (plan section 7) -- a single
// function is the one place that guarantees that.
void clear_remote_input()
{
    s_remote.valid = false;
    s_remote_left_held = false;
    s_remote_right_held = false;
    s_remote_accel_held = false;
    s_remote_decel_held = false;
    s_pulse_steering = 0;
    s_pulse_until_ms = 0;
    s_last_remote_activity_ms = 0;
}

bool remote_input_active(uint32_t now_ms)
{
    const bool pulse_active = static_cast<int32_t>(s_pulse_until_ms - now_ms) > 0;
    return s_remote.valid || s_remote_left_held || s_remote_right_held ||
           s_remote_accel_held || s_remote_decel_held || pulse_active;
}

void expire_remote_input(uint32_t now_ms)
{
    if (remote_input_active(now_ms) &&
        now_ms - s_last_remote_activity_ms > kRemoteTimeoutMs) {
        clear_remote_input();
    }
}

void load_rankings()
{
    s_rankings.clear();
    uint8_t blob[starship::kRankingBlobSize] = {};
    size_t length = 0;
    if (!ecp::settings::get_starship_ranking_blob(blob, sizeof(blob), length)) return;
    if (!s_rankings.decode(blob, length)) {
        Serial.println("[starship] ranking load invalid: crc/header");
        s_rankings.clear();
    }
}

void save_rankings_if_needed(const starship::StarshipRunResult& result)
{
    uint8_t rank = 0;
    if (!s_rankings.insert(result, rank)) {
        for (uint8_t i = 0; i < s_rankings.size(); ++i) {
            const starship::StarshipRunResult& entry = s_rankings.at(i);
            if (entry.score == result.score && entry.deaths == result.deaths) {
                s_current_rank = static_cast<uint8_t>(i + 1);
                break;
            }
        }
        Serial.printf("[starship] finish score=%lu deaths=%u rank=%u\n",
                      static_cast<unsigned long>(result.score),
                      static_cast<unsigned>(result.deaths),
                      static_cast<unsigned>(s_current_rank));
        return;
    }
    s_current_rank = rank;
    uint8_t blob[starship::kRankingBlobSize] = {};
    const size_t length = s_rankings.encode(blob, sizeof(blob));
    if (length > 0 && !ecp::settings::set_starship_ranking_blob(blob, length)) {
        Serial.println("[starship] ranking save failed");
    }
    Serial.printf("[starship] finish score=%lu deaths=%u rank=%u\n",
                  static_cast<unsigned long>(result.score),
                  static_cast<unsigned>(result.deaths),
                  static_cast<unsigned>(rank));
}

starship::StarshipControlInput build_input(uint32_t now_ms)
{
    starship::StarshipControlInput input;
    const bool remote = remote_fresh(now_ms);
    if (remote != s_remote_was_active) {
        Serial.printf("[starship] remote imu %s\n", remote ? "active" : "stale");
        s_remote_was_active = remote;
    }

    if (remote) {
        input.steering = clamp_value(kRemoteSteeringSign *
                                     static_cast<float>(s_remote.ax) / 1000.0f,
                                     -1.0f, 1.0f);
        input.throttle = clamp_value(static_cast<float>(s_remote.ay) / 1000.0f, -1.0f, 1.0f);
    } else {
        bsp_imu_raw_t raw{};
        bool read_ok = bsp_imu_ready() && bsp_imu_read(&raw);
        if (read_ok) {
            s_last_local_sample_ms = now_ms;
            const float steering = apply_deadzone(
                kLocalSteeringSign * static_cast<float>(raw.ax) / 4096.0f,
                kAccelDeadzoneG, 0.60f) * kLocalSteeringScale;
            const float throttle = apply_deadzone(
                kLocalThrottleSign * static_cast<float>(raw.ay) / 4096.0f,
                kAccelDeadzoneG, 0.60f) * kLocalThrottleScale;
            s_local_steering += kLocalFilterAlpha *
                                (clamp_value(steering, -1.0f, 1.0f) - s_local_steering);
            s_local_throttle += kLocalFilterAlpha *
                                (clamp_value(throttle, -1.0f, 1.0f) - s_local_throttle);
        } else if (now_ms - s_last_local_sample_ms > kLocalSampleTimeoutMs) {
            s_local_steering = 0.0f;
            s_local_throttle = 0.0f;
            if (now_ms - s_last_imu_failure_log_ms >= 1000) {
                s_last_imu_failure_log_ms = now_ms;
                Serial.println("[starship] local imu stale; input centered");
            }
        }
        input.steering = s_local_steering;
        input.throttle = s_local_throttle;
    }
    if (static_cast<int32_t>(s_pulse_until_ms - now_ms) > 0) {
        input.steering += static_cast<float>(s_pulse_steering);
    }
    input.steering = clamp_value(input.steering, -1.0f, 1.0f);
    input.left_held = s_remote_left_held;
    input.right_held = s_remote_right_held;
    input.accelerate_held = s_remote_accel_held;
    input.decelerate_held = s_remote_decel_held;
    return input;
}

void handle_confirm()
{
    const starship::StarshipState old_state = s_game.state();
    s_game.confirm();
    if (s_game.state() == starship::StarshipState::Countdown) {
        if (old_state == starship::StarshipState::Ready ||
            old_state == starship::StarshipState::Results) {
            s_finish_processed = false;
            s_current_rank = 0;
            s_last_kills_total = 0;
            s_last_deaths = 0;
            s_last_skill_activations = 0;
            s_last_sector_transitions = 0;
            s_last_enemy_pool_drops = 0;
            s_last_player_bullet_pool_drops = 0;
            s_last_enemy_bullet_pool_drops = 0;
            s_last_pickup_pool_drops = 0;
            s_last_particle_pool_drops = 0;
            s_last_player_bullet_active_count = 0;
            s_last_xp_progress = 0;
            starship_audio_end();
            starship_audio_begin();
        }
        starship_audio_event(StarshipAudioEvent::Start);
        Serial.printf("[starship] countdown/start seed=%lu\n",
                      static_cast<unsigned long>(s_seed));
    }
}

void log_pool_drop(const char* type, uint32_t& last, uint32_t current)
{
    if (current == last) return;
    last = current;
    Serial.printf("[starship] pool drop type=%s count=%lu\n", type,
                  static_cast<unsigned long>(current));
}

// Compares the core's monotonic event counters against the values captured
// after the previous real simulation tick and bridges the deltas to logging
// and non-blocking audio. Called once per real tick from the accumulator
// loop so multi-tick catch-up doesn't hide events.
void process_events()
{
    const uint32_t kills = s_game.kills_total();
    if (kills != s_last_kills_total) {
        s_last_kills_total = kills;
        starship_audio_event(StarshipAudioEvent::EnemyDestroyed);
    }

    const uint16_t deaths = s_game.deaths();
    if (deaths != s_last_deaths) {
        s_last_deaths = deaths;
        starship_audio_event(StarshipAudioEvent::PlayerDestroyed);
        Serial.printf("[starship] destroyed deaths=%u score=%lu\n",
                      static_cast<unsigned>(deaths),
                      static_cast<unsigned long>(s_game.score()));
    }

    const uint8_t xp = s_game.xp_progress();
    if (xp != s_last_xp_progress) {
        s_last_xp_progress = xp;
        starship_audio_event(StarshipAudioEvent::XpCollected);
    }

    const uint32_t skills = s_game.skill_activations();
    if (skills != s_last_skill_activations) {
        s_last_skill_activations = skills;
        starship_audio_skill_activated(s_game.active_skill());
        Serial.printf("[starship] skill %s activated\n", skill_name(s_game.active_skill()));
    }

    const uint32_t sectors = s_game.sector_transitions();
    if (sectors != s_last_sector_transitions) {
        s_last_sector_transitions = sectors;
        starship_audio_event(StarshipAudioEvent::SectorClear);
        Serial.printf("[starship] sector %u score=%lu\n",
                      static_cast<unsigned>(s_game.current_sector_index()),
                      static_cast<unsigned long>(s_game.score()));
    }

    const uint8_t bullets_active = s_game.player_bullet_active_count();
    if (bullets_active > s_last_player_bullet_active_count) {
        starship_audio_event(StarshipAudioEvent::PlayerShot);
    }
    s_last_player_bullet_active_count = bullets_active;

    log_pool_drop("enemy", s_last_enemy_pool_drops, s_game.enemy_pool_drops());
    log_pool_drop("player_bullet", s_last_player_bullet_pool_drops, s_game.player_bullet_pool_drops());
    log_pool_drop("enemy_bullet", s_last_enemy_bullet_pool_drops, s_game.enemy_bullet_pool_drops());
    log_pool_drop("pickup", s_last_pickup_pool_drops, s_game.pickup_pool_drops());
    log_pool_drop("particle", s_last_particle_pool_drops, s_game.particle_pool_drops());
}

// Fixed 20/16ms simulation tick with an app-owned accumulator (plan section
// 5.3): catches up at most starship::kMaxCatchupTicksPerStep ticks per call
// and discards any remainder rather than spiraling into a long blocking
// catch-up loop that would starve BLE/watchdog. Overflow logs exactly once
// per overflow burst, not every frame.
void tick_game(uint32_t now_ms)
{
    if (s_last_step_ms == 0) s_last_step_ms = now_ms;
    uint32_t dt = now_ms - s_last_step_ms;
    s_last_step_ms = now_ms;
    // Guard against an unreasonable single dt (e.g. first frame after a long
    // stall) turning into a huge accumulator; the loop below already caps
    // catch-up, this just avoids accumulating an unbounded backlog.
    if (dt > starship::kTickMs * starship::kMaxCatchupTicksPerStep * 4) {
        dt = starship::kTickMs * starship::kMaxCatchupTicksPerStep;
    }
    s_accumulator_ms += dt;

    uint32_t ticks_run = 0;
    bool overflowed = false;
    while (s_accumulator_ms >= starship::kTickMs) {
        if (ticks_run >= starship::kMaxCatchupTicksPerStep) {
            overflowed = true;
            s_accumulator_ms = 0;
            break;
        }
        const starship::StarshipControlInput input = build_input(now_ms);
        s_game.update_tick(input);
        process_events();
        s_accumulator_ms -= starship::kTickMs;
        ++ticks_run;
    }

    if (overflowed) {
        if (!s_catchup_overflow_logged) {
            s_catchup_overflow_logged = true;
            Serial.println("[starship] tick accumulator overflow; discarding catch-up ticks");
        }
    } else {
        s_catchup_overflow_logged = false;
    }
}

}  // namespace

void starship_app_begin(uint32_t now_ms)
{
    s_active = true;
    s_exit_requested = false;
    s_last_render_ms = 0;
    s_last_local_sample_ms = now_ms;
    s_last_imu_failure_log_ms = now_ms;
    s_local_steering = 0.0f;
    s_local_throttle = 0.0f;
    s_accumulator_ms = 0;
    s_last_step_ms = now_ms;
    s_catchup_overflow_logged = false;
    s_finish_processed = false;
    s_current_rank = 0;
    s_last_kills_total = 0;
    s_last_deaths = 0;
    s_last_skill_activations = 0;
    s_last_sector_transitions = 0;
    s_last_enemy_pool_drops = 0;
    s_last_player_bullet_pool_drops = 0;
    s_last_enemy_bullet_pool_drops = 0;
    s_last_pickup_pool_drops = 0;
    s_last_particle_pool_drops = 0;
    s_last_player_bullet_active_count = 0;
    s_last_xp_progress = 0;
    clear_remote_input();
    s_remote_was_active = false;
    load_rankings();
    s_seed = now_ms;
    s_game.reset(s_seed);  // StarshipGame::reset() coerces seed 0 -> 1 internally
    starship_audio_begin();
    s_renderer.begin();
    s_renderer.render_results(s_game, s_rankings, 0);
    Serial.println("[starship] enter/local imu ready");
}

void starship_app_step(uint32_t now_ms)
{
    if (!s_active) return;
    expire_remote_input(now_ms);
    const starship::StarshipState old_state = s_game.state();
    if (old_state == starship::StarshipState::Flying ||
        old_state == starship::StarshipState::Countdown) {
        tick_game(now_ms);
    } else if (old_state == starship::StarshipState::Ready) {
        // Keep the local IMU sampled once per frame even before launch so
        // the first flying frame does not inherit a stale tilt.
        (void)build_input(now_ms);
    }

    if (s_game.state() == starship::StarshipState::Results && !s_finish_processed) {
        s_finish_processed = true;
        starship_audio_event(StarshipAudioEvent::Finish);
        save_rankings_if_needed(s_game.result());
    }
    starship_audio_step();

    const bool state_changed = old_state != s_game.state();
    if (state_changed || s_last_render_ms == 0 || now_ms - s_last_render_ms >= kRenderIntervalMs) {
        s_last_render_ms = now_ms;
        if (s_game.state() == starship::StarshipState::Results) {
            s_renderer.render_results(s_game, s_rankings, s_current_rank);
        } else {
            s_renderer.render(s_game, remote_fresh(now_ms));
        }
    }
}

void starship_app_end(void)
{
    if (!s_active) return;
    clear_remote_input();
    s_remote_was_active = false;
    starship_audio_end();
    s_renderer.end();
    s_active = false;
    s_exit_requested = false;
    Serial.println("[starship] exit");
}

void starship_app_handle_key(const char* key, const char* event)
{
    if (!s_active || !key) return;
    const char* actual_event = event ? event : "press";
    const bool is_down = std::strcmp(actual_event, "down") == 0;
    const bool is_up = std::strcmp(actual_event, "up") == 0;
    const bool is_press = std::strcmp(actual_event, "press") == 0 ||
                          std::strcmp(actual_event, "repeat") == 0 || is_down;
    const bool is_left = std::strcmp(key, "left") == 0;
    const bool is_right = std::strcmp(key, "right") == 0;
    const bool is_up_key = std::strcmp(key, "up") == 0;
    const bool is_down_key = std::strcmp(key, "down") == 0;

    if ((is_left || is_right) && s_game.state() == starship::StarshipState::Flying) {
        s_last_remote_activity_ms = millis();
        if (is_down) {
            if (is_left) s_remote_left_held = true;
            if (is_right) s_remote_right_held = true;
        } else if (is_up) {
            if (is_left) s_remote_left_held = false;
            if (is_right) s_remote_right_held = false;
        } else if (is_press) {
            s_pulse_steering = is_left ? -1 : 1;
            s_pulse_until_ms = millis() + kKeyPulseMs;
        }
        return;
    }

    if ((is_up_key || is_down_key) && s_game.state() == starship::StarshipState::Flying) {
        s_last_remote_activity_ms = millis();
        if (is_down) {
            if (is_up_key) s_remote_accel_held = true;
            if (is_down_key) s_remote_decel_held = true;
        } else if (is_up) {
            if (is_up_key) s_remote_accel_held = false;
            if (is_down_key) s_remote_decel_held = false;
        }
        return;
    }

    if (std::strcmp(key, "back") == 0 && is_press) {
        clear_remote_input();
        s_exit_requested = true;
        return;
    }
    if ((std::strcmp(key, "enter") == 0 || std::strcmp(key, "space") == 0) && is_press) {
        handle_confirm();
        return;
    }
}

void starship_app_handle_touch(uint16_t x, uint16_t y, bool pressed)
{
    if (!s_active || !pressed) return;
    if ((x >= 205 && y <= 35) || (x <= 35 && y <= 35)) {
        starship_app_handle_key("back", "press");
    } else if ((s_game.state() == starship::StarshipState::Ready ||
                s_game.state() == starship::StarshipState::Results) &&
               y >= 70 && y <= 190) {
        starship_app_handle_key("enter", "press");
    }
}

void starship_app_handle_remote_imu(uint32_t seq, int16_t ax_mg, int16_t ay_mg,
                                    int16_t az_mg, int16_t gx_dps, int16_t gy_dps,
                                    int16_t gz_dps, uint32_t received_ms)
{
    if (!s_active) return;
    if (s_remote.valid && static_cast<int32_t>(seq - s_remote.seq) < 0) return;
    s_remote.valid = true;
    s_remote.seq = seq;
    s_remote.ax = ax_mg;
    s_remote.ay = ay_mg;
    s_remote.az = az_mg;
    s_remote.gx = gx_dps;
    s_remote.gy = gy_dps;
    s_remote.gz = gz_dps;
    s_remote.received_ms = received_ms;
    s_last_remote_activity_ms = received_ms;
}

void starship_app_handle_remote_disconnect(void)
{
    clear_remote_input();
    s_remote_was_active = false;
}

bool starship_app_exit_requested(void)
{
    return s_exit_requested;
}

const char* starship_app_state_name(void)
{
    return state_name(s_game.state());
}
