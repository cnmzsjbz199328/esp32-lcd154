#include "racer_app.h"

#include <Arduino.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "imu.h"
#include "nvs_settings.h"
#include "racer_audio.h"
#include "racer_game.h"
#include "racer_rankings.h"
#include "racer_renderer.h"

namespace {

constexpr uint32_t kRemoteTimeoutMs = 300;
constexpr uint32_t kLocalSampleTimeoutMs = 350;
constexpr uint32_t kRenderIntervalMs = 33;
constexpr float kLocalFilterAlpha = 0.25f;
constexpr float kAccelDeadzoneG = 0.04f;
constexpr float kGyroDeadzoneDps = 4.0f;
constexpr float kLocalSteeringSign = 1.0f;
constexpr float kLocalPitchSign = 1.0f;
/* Cardputer IMU mounting is mirrored relative to this target board. Keep
 * this conversion local to the remote boundary; it is not a statement about
 * the QMI8658 axis mapping and must not alter semantic BLE left/right keys. */
constexpr float kRemoteSteeringSign = -1.0f;
constexpr float kLocalSteeringScale = 1.45f;
constexpr float kLocalPitchScale = 1.15f;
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

racer::RacerGame s_game;
racer::RacerRankings s_rankings;
RacerRenderer s_renderer;
RemoteImu s_remote = {};
bool s_active = false;
bool s_exit_requested = false;
bool s_remote_was_active = false;
bool s_remote_left_held = false;
bool s_remote_right_held = false;
int8_t s_pulse_steering = 0;
uint32_t s_pulse_until_ms = 0;
bool s_show_hud = true;
uint32_t s_last_render_ms = 0;
uint32_t s_last_local_sample_ms = 0;
uint32_t s_last_imu_failure_log_ms = 0;
uint32_t s_last_remote_activity_ms = 0;
float s_local_steering = 0.0f;
float s_local_pitch = 0.0f;
float s_local_yaw = 0.0f;
uint8_t s_logged_laps = 0;
uint16_t s_logged_collisions = 0;
uint16_t s_logged_overtakes = 0;
bool s_finish_processed = false;
uint8_t s_current_rank = 0;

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

const char* state_name(racer::RacerState state)
{
    switch (state) {
        case racer::RacerState::Ready: return "ready";
        case racer::RacerState::Countdown: return "countdown";
        case racer::RacerState::Racing: return "racing";
        case racer::RacerState::Finished: return "finished";
        case racer::RacerState::Rankings: return "rankings";
    }
    return "ready";
}

bool remote_fresh(uint32_t now_ms)
{
    return s_remote.valid && now_ms - s_remote.received_ms <= kRemoteTimeoutMs;
}

void clear_remote_input()
{
    s_remote.valid = false;
    s_remote_left_held = false;
    s_remote_right_held = false;
    s_pulse_steering = 0;
    s_pulse_until_ms = 0;
    s_last_remote_activity_ms = 0;
}

bool remote_input_active(uint32_t now_ms)
{
    const bool pulse_active = static_cast<int32_t>(s_pulse_until_ms - now_ms) > 0;
    return s_remote.valid || s_remote_left_held || s_remote_right_held || pulse_active;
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
    uint8_t blob[racer::kRankingBlobSize] = {};
    size_t length = 0;
    if (!ecp::settings::get_racer_ranking_blob(blob, sizeof(blob), length)) return;
    if (!s_rankings.decode(blob, length)) {
        Serial.println("[racer] ranking load invalid: crc/header");
    }
}

void save_rankings_if_needed(const racer::RacerRunResult& result)
{
    uint8_t rank = 0;
    if (!s_rankings.insert(result, rank)) {
        /* Identical runs are deliberately not duplicated, but the existing
         * row still represents this run and should be highlighted. */
        for (uint8_t i = 0; i < s_rankings.size(); ++i) {
            const racer::RacerRunResult& entry = s_rankings.at(i);
            if (entry.score == result.score && entry.total_time_ms == result.total_time_ms &&
                entry.best_lap_ms == result.best_lap_ms && entry.collisions == result.collisions &&
                entry.mode == result.mode) {
                s_current_rank = static_cast<uint8_t>(i + 1);
                break;
            }
        }
        return;
    }
    s_current_rank = rank;
    uint8_t blob[racer::kRankingBlobSize] = {};
    const size_t length = s_rankings.encode(blob, sizeof(blob));
    if (length > 0 && !ecp::settings::set_racer_ranking_blob(blob, length)) {
        Serial.println("[racer] ranking save failed");
    }
    Serial.printf("[racer] finish score=%lu rank=%u\n",
                  static_cast<unsigned long>(result.score), static_cast<unsigned>(rank));
}

racer::RacerControlInput build_input(uint32_t now_ms)
{
    racer::RacerControlInput input;
    const bool remote = remote_fresh(now_ms);
    if (remote != s_remote_was_active) {
        Serial.printf("[racer] remote imu %s\n", remote ? "active" : "stale");
        s_remote_was_active = remote;
    }

    if (remote) {
        input.steering = clamp_value(kRemoteSteeringSign *
                                     static_cast<float>(s_remote.ax) / 1000.0f,
                                     -1.0f, 1.0f);
        input.pitch = clamp_value(static_cast<float>(s_remote.ay) / 1000.0f, -1.0f, 1.0f);
        input.yaw_rate_dps = static_cast<float>(s_remote.gz);
    } else {
        bsp_imu_raw_t raw{};
        bool read_ok = bsp_imu_ready() && bsp_imu_read(&raw);
        if (read_ok) {
            s_last_local_sample_ms = now_ms;
            const float steering = apply_deadzone(
                kLocalSteeringSign * static_cast<float>(raw.ax) / 4096.0f,
                kAccelDeadzoneG, 0.60f) * kLocalSteeringScale;
            const float pitch = apply_deadzone(
                kLocalPitchSign * static_cast<float>(raw.ay) / 4096.0f,
                kAccelDeadzoneG, 0.60f) * kLocalPitchScale;
            const float yaw = apply_deadzone(static_cast<float>(raw.gz) / 64.0f,
                                             kGyroDeadzoneDps, 35.0f);
            s_local_steering += kLocalFilterAlpha *
                                (clamp_value(steering, -1.0f, 1.0f) - s_local_steering);
            s_local_pitch += kLocalFilterAlpha *
                             (clamp_value(pitch, -1.0f, 1.0f) - s_local_pitch);
            s_local_yaw += kLocalFilterAlpha *
                           (clamp_value(yaw * 100.0f, -100.0f, 100.0f) - s_local_yaw);
        } else if (now_ms - s_last_local_sample_ms > kLocalSampleTimeoutMs) {
            s_local_steering = 0.0f;
            s_local_pitch = 0.0f;
            s_local_yaw = 0.0f;
            if (now_ms - s_last_imu_failure_log_ms >= 1000) {
                s_last_imu_failure_log_ms = now_ms;
                Serial.println("[racer] local imu stale; input centered");
            }
        }
        input.steering = s_local_steering;
        input.pitch = s_local_pitch;
        input.yaw_rate_dps = s_local_yaw;
    }
    if (static_cast<int32_t>(s_pulse_until_ms - now_ms) > 0) {
        input.steering += static_cast<float>(s_pulse_steering);
    }
    input.steering = clamp_value(input.steering, -1.0f, 1.0f);
    input.left_held = s_remote_left_held;
    input.right_held = s_remote_right_held;
    return input;
}

void handle_confirm(uint32_t now_ms)
{
    const racer::RacerState old_state = s_game.state();
    s_game.confirm(now_ms);
    if (s_game.state() == racer::RacerState::Countdown) {
        if (old_state == racer::RacerState::Finished ||
            old_state == racer::RacerState::Rankings) {
            s_logged_laps = 0;
            s_logged_collisions = 0;
            s_logged_overtakes = 0;
            s_finish_processed = false;
            s_current_rank = 0;
            racer_audio_begin();
        }
        racer_audio_event(RacerAudioEvent::Start);
        Serial.println("[racer] countdown/start");
    }
}

}  // namespace

void racer_app_begin(uint32_t now_ms)
{
    s_active = true;
    s_exit_requested = false;
    s_show_hud = true;
    s_last_render_ms = 0;
    s_last_local_sample_ms = now_ms;
    s_last_imu_failure_log_ms = now_ms;
    s_local_steering = 0.0f;
    s_local_pitch = 0.0f;
    s_local_yaw = 0.0f;
    s_logged_laps = 0;
    s_logged_collisions = 0;
    s_logged_overtakes = 0;
    s_finish_processed = false;
    s_current_rank = 0;
    clear_remote_input();
    s_remote_was_active = false;
    load_rankings();
    s_game.reset(now_ms);
    racer_audio_begin();
    s_renderer.begin();
    s_renderer.render_results(s_game, s_rankings, 0);
    Serial.println("[racer] enter/local imu ready");
}

void racer_app_step(uint32_t now_ms)
{
    if (!s_active) return;
    expire_remote_input(now_ms);
    const racer::RacerState old_state = s_game.state();
    if (old_state == racer::RacerState::Racing || old_state == racer::RacerState::Countdown) {
        s_game.update(now_ms, build_input(now_ms));
    } else if (old_state == racer::RacerState::Ready) {
        // Keep the local IMU sampled once per frame even before the start so
        // the first racing frame does not inherit a stale tilt.
        (void)build_input(now_ms);
    }

    if (s_game.completed_laps() > s_logged_laps) {
        s_logged_laps = s_game.completed_laps();
        racer_audio_event(s_logged_laps >= racer::kRaceLaps ?
                          RacerAudioEvent::Finish : RacerAudioEvent::Lap);
        Serial.printf("[racer] lap %u time=%lums\n",
                      static_cast<unsigned>(s_logged_laps),
                      static_cast<unsigned long>(s_game.last_lap_time_ms()));
    }
    if (s_game.collisions() > s_logged_collisions) {
        s_logged_collisions = s_game.collisions();
        racer_audio_event(RacerAudioEvent::Collision);
        Serial.printf("[racer] collision score=%lu\n", static_cast<unsigned long>(s_game.score()));
    }
    if (s_game.clean_overtakes() > s_logged_overtakes) {
        s_logged_overtakes = s_game.clean_overtakes();
        racer_audio_event(RacerAudioEvent::Overtake);
        Serial.printf("[racer] clean overtake count=%u\n",
                      static_cast<unsigned>(s_logged_overtakes));
    }
    if (s_game.state() == racer::RacerState::Finished && !s_finish_processed) {
        s_finish_processed = true;
        save_rankings_if_needed(s_game.result());
    }
    racer_audio_step(s_game.state() == racer::RacerState::Racing, s_game.speed());

    const bool state_changed = old_state != s_game.state();
    if (state_changed || s_last_render_ms == 0 || now_ms - s_last_render_ms >= kRenderIntervalMs) {
        s_last_render_ms = now_ms;
        if (s_game.state() == racer::RacerState::Finished) {
            s_renderer.render_results(s_game, s_rankings, s_current_rank);
        } else {
            s_renderer.render(s_game, remote_fresh(now_ms), s_show_hud);
        }
    }
}

void racer_app_end(void)
{
    if (!s_active) return;
    clear_remote_input();
    s_remote_was_active = false;
    racer_audio_end();
    s_renderer.end();
    s_active = false;
    s_exit_requested = false;
    Serial.println("[racer] exit");
}

void racer_app_handle_key(const char* key, const char* event)
{
    if (!s_active || !key) return;
    const char* actual_event = event ? event : "press";
    const bool is_down = std::strcmp(actual_event, "down") == 0;
    const bool is_up = std::strcmp(actual_event, "up") == 0;
    const bool is_press = std::strcmp(actual_event, "press") == 0 ||
                          std::strcmp(actual_event, "repeat") == 0 || is_down;
    const bool is_left = std::strcmp(key, "left") == 0;
    const bool is_right = std::strcmp(key, "right") == 0;

    if (is_left || is_right) {
        /* The board adapter is shared by local and ECP key paths. Recording
         * activity here is harmless for local pulses and fixes the remote
         * key-only case where no IMU packet ever arrives. */
        s_last_remote_activity_ms = millis();
        if (s_game.state() == racer::RacerState::Racing) {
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
    }

    if (std::strcmp(key, "back") == 0 && is_press) {
        clear_remote_input();
        s_exit_requested = true;
        return;
    }
    if ((std::strcmp(key, "enter") == 0 || std::strcmp(key, "space") == 0) && is_press) {
        handle_confirm(millis());
        return;
    }
    if ((std::strcmp(key, "up") == 0 || std::strcmp(key, "down") == 0) && is_press) {
        if (s_game.state() == racer::RacerState::Racing &&
                   std::strcmp(key, "down") == 0) {
            s_show_hud = !s_show_hud;
        }
    }
}

void racer_app_handle_touch(uint16_t x, uint16_t y, bool pressed)
{
    if (!s_active || !pressed) return;
    if ((x >= 205 && y <= 35) || (x <= 35 && y <= 35)) {
        racer_app_handle_key("back", "press");
    } else if ((s_game.state() == racer::RacerState::Ready ||
                s_game.state() == racer::RacerState::Finished) &&
               y >= 70 && y <= 190) {
        racer_app_handle_key("enter", "press");
    }
}

void racer_app_handle_remote_imu(uint32_t seq, int16_t ax_mg, int16_t ay_mg,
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

void racer_app_handle_remote_disconnect(void)
{
    clear_remote_input();
    s_remote_was_active = false;
}

bool racer_app_exit_requested(void)
{
    return s_exit_requested;
}

const char* racer_app_state_name(void)
{
    return state_name(s_game.state());
}
