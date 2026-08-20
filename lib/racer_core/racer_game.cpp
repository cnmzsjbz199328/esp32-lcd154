#include "racer_game.h"

#include <algorithm>
#include <cmath>

namespace racer {
namespace {

constexpr uint32_t kCountdownMs = 2500;
constexpr float kPitchBoost = 0.15f;
constexpr float kPitchBrakeRate = 190.0f;
constexpr float kDriftChargeRate = 1.0f;
constexpr float kDriftDecayRate = 3.5f;
constexpr float kDriftMinimumCharge = 0.30f;
constexpr float kDriftBoostMultiplier = 1.18f;

float clamp_value(float value, float low, float high)
{
    return std::max(low, std::min(value, high));
}

}  // namespace

RacerGame::RacerGame()
    : _state(RacerState::Ready), _last_update_ms(0), _countdown_started_ms(0),
      _distance(0.0f), _player_x(0.0f), _speed(0.0f), _race_elapsed(0.0f),
      _lap_elapsed(0.0f), _last_lap_ms(0), _run_best_lap_ms(0), _completed_laps(0), _score(0),
      _collisions(0), _clean_overtakes(0), _collision_cooldown(0.0f), _drift_charge(0.0f),
      _drift_boost_remaining(0.0f), _was_in_curve(false), _was_on_road(true),
      _finish_reported(false)
{
    reset(0);
}

void RacerGame::reset(uint32_t now_ms)
{
    _track.reset();
    reset_traffic();
    _input = RacerControlInput();
    _state = RacerState::Ready;
    _last_update_ms = now_ms;
    _countdown_started_ms = 0;
    _distance = 0.0f;
    _player_x = 0.0f;
    _speed = 0.0f;
    _on_road = true;
    _race_elapsed = 0.0f;
    _lap_elapsed = 0.0f;
    _last_lap_ms = 0;
    _run_best_lap_ms = 0;
    _completed_laps = 0;
    _score = 0;
    _collisions = 0;
    _clean_overtakes = 0;
    _collision_cooldown = 0.0f;
    _drift_charge = 0.0f;
    _drift_boost_remaining = 0.0f;
    _was_in_curve = false;
    _was_on_road = true;
    _finish_reported = false;
}

void RacerGame::confirm(uint32_t now_ms)
{
    if (_state == RacerState::Ready) {
        _state = RacerState::Countdown;
        _countdown_started_ms = now_ms;
        _last_update_ms = now_ms;
        return;
    }
    if (_state == RacerState::Finished) {
        reset(now_ms);
        _state = RacerState::Countdown;
        _countdown_started_ms = now_ms;
        return;
    }
    if (_state == RacerState::Rankings) {
        // Kept for compatibility with older callers; the normal result flow
        // no longer enters this state.
        reset(now_ms);
        _state = RacerState::Countdown;
        _countdown_started_ms = now_ms;
    }
}

void RacerGame::update(uint32_t now_ms, const RacerControlInput& input)
{
    _input = input;
    if (_state == RacerState::Countdown) {
        _last_update_ms = now_ms;
        if (now_ms - _countdown_started_ms >= kCountdownMs) {
            _state = RacerState::Racing;
            _last_update_ms = now_ms;
        }
        return;
    }
    if (_state != RacerState::Racing) {
        _last_update_ms = now_ms;
        return;
    }

    const uint32_t elapsed_ms = now_ms - _last_update_ms;
    _last_update_ms = now_ms;
    const float dt = clamp_value(static_cast<float>(elapsed_ms) * 0.001f, 0.0f, 0.12f);
    if (dt <= 0.0f) return;
    update_racing(dt, input);
}

void RacerGame::reset_traffic()
{
    const float distances[kTrafficCarCount] = {360.0f, 690.0f, 1040.0f, 1430.0f};
    const float lanes[kTrafficCarCount] = {-0.58f, 0.0f, 0.58f, -0.24f};
    const float speeds[kTrafficCarCount] = {150.0f, 190.0f, 215.0f, 175.0f};
    const uint16_t colors[kTrafficCarCount] = {0x07FF, 0x001F, 0xFD20, 0xFFE0};
    for (size_t i = 0; i < kTrafficCarCount; ++i) {
        _traffic[i].distance = distances[i];
        _traffic[i].lane = lanes[i];
        _traffic[i].speed = speeds[i];
        _traffic[i].color = colors[i];
        _traffic[i].clean_overtake_eligible = false;
    }
}

void RacerGame::update_racing(float dt, const RacerControlInput& input)
{
    const float previous_distance = _distance;
    const TrackSegment& current = _track.segment_at_distance(_distance);
    const bool in_curve = std::fabs(current.curve) > kDriftCurveThreshold;
    const float key_steering = static_cast<float>(input.right_held) -
                               static_cast<float>(input.left_held);
    const float steering_input = clamp_value(input.steering + key_steering, -1.0f, 1.0f);
    const float steering_rate = (1.0f + (_speed / kMaxSpeed) * 1.8f) *
                                (_on_road ? 1.0f : kOffRoadSteeringFactor);
    _player_x += steering_input * steering_rate * dt;
    _player_x -= current.curve * _speed * dt * 0.22f;
    _player_x = clamp_value(_player_x, -kPlayerHalfWidth, kPlayerHalfWidth);
    _on_road = std::fabs(_player_x) <= kRoadHalfWidth;

    float speed_target = kMaxSpeed * (_on_road ? 1.0f : kOffRoadSpeedFactor);
    if (input.pitch > 0.0f) speed_target *= 1.0f + input.pitch * kPitchBoost;
    if (_drift_boost_remaining > 0.0f) {
        speed_target *= 1.0f + (_drift_boost_remaining / kDriftBoostDuration) * 0.15f;
        _drift_boost_remaining = std::max(0.0f, _drift_boost_remaining - dt);
    }
    _speed += (speed_target - _speed) * std::min(1.0f, dt * 1.8f);
    if (input.pitch < 0.0f) _speed -= -input.pitch * kPitchBrakeRate * dt;
    _speed = clamp_value(_speed, 0.0f, kMaxBoostedSpeed);

    const bool leaving_curve = _was_in_curve && !in_curve;
    if (in_curve && std::fabs(input.yaw_rate_dps) > kDriftYawThresholdDps) {
        _drift_charge = std::min(1.0f, _drift_charge + dt * kDriftChargeRate);
    } else if (!leaving_curve) {
        _drift_charge = std::max(0.0f, _drift_charge - dt * kDriftDecayRate);
    }
    if (leaving_curve && _drift_charge >= kDriftMinimumCharge && _on_road) {
        _speed = std::min(kMaxBoostedSpeed, _speed * kDriftBoostMultiplier);
        _drift_boost_remaining = kDriftBoostDuration;
        _score += static_cast<int32_t>(std::lround(_drift_charge * 500.0f));
        _drift_charge = 0.0f;
    }
    _was_in_curve = in_curve;

    _distance += _speed * dt;
    const float distance_delta = _distance - previous_distance;
    _race_elapsed += dt;
    _lap_elapsed += dt;
    _score += static_cast<int32_t>(std::lround(distance_delta * (_on_road ? 1.0f : 0.35f)));

    update_traffic(dt, previous_distance);

    const uint8_t laps_completed = static_cast<uint8_t>(std::floor(_distance / _track.length()));
    while (_completed_laps < laps_completed && _completed_laps < kRaceLaps) {
        ++_completed_laps;
        const uint32_t lap_time = static_cast<uint32_t>(std::max(1.0f, _lap_elapsed * 1000.0f));
        _last_lap_ms = lap_time;
        if (_run_best_lap_ms == 0 || lap_time < _run_best_lap_ms) _run_best_lap_ms = lap_time;
        _lap_elapsed = 0.0f;
    }
    _was_on_road = _on_road;
    if (_completed_laps >= kRaceLaps) finish_race();
}

void RacerGame::update_traffic(float dt, float previous_distance)
{
    for (size_t i = 0; i < kTrafficCarCount; ++i) {
        TrafficCar& car = _traffic[i];
        const float previous_relative = _track.forward_distance(previous_distance, car.distance);
        car.distance += car.speed * dt;
        const float relative = _track.forward_distance(_distance, car.distance);
        if (!car.clean_overtake_eligible && relative > 60.0f && relative < kCleanOvertakeWindow) {
            car.clean_overtake_eligible = true;
        }
        if (car.clean_overtake_eligible && previous_relative <= kCleanOvertakeWindow &&
            relative >= _track.length() - kBehindWindow) {
            _score += kCleanOvertakeScore;
            ++_clean_overtakes;
            car.clean_overtake_eligible = false;
        }
    }

    _collision_cooldown = std::max(0.0f, _collision_cooldown - dt);
    if (_collision_cooldown > 0.0f) return;
    for (size_t i = 0; i < kTrafficCarCount; ++i) {
        TrafficCar& car = _traffic[i];
        const float relative = _track.forward_distance(_distance, car.distance);
        if (relative <= 1.0f || relative > kCollisionDistance ||
            std::fabs(car.lane - _player_x) > kCollisionLaneOverlap) continue;
        _speed *= 0.30f;
        _score = std::max<int32_t>(0, _score - kCollisionScorePenalty);
        _collision_cooldown = 0.8f;
        ++_collisions;
        car.distance = _distance + 120.0f;
        car.clean_overtake_eligible = false;
        break;
    }
}

void RacerGame::finish_race()
{
    if (_finish_reported) return;
    _finish_reported = true;
    _state = RacerState::Finished;
    _speed = 0.0f;
}

uint32_t RacerGame::total_time_ms() const
{
    return static_cast<uint32_t>(std::max(0.0f, _race_elapsed * 1000.0f));
}

uint32_t RacerGame::current_lap_time_ms() const
{
    return static_cast<uint32_t>(std::max(0.0f, _lap_elapsed * 1000.0f));
}

uint32_t RacerGame::drift_charge_percent() const
{
    return static_cast<uint32_t>(std::lround(clamp_value(_drift_charge, 0.0f, 1.0f) * 100.0f));
}

RacerRunResult RacerGame::result() const
{
    RacerRunResult value;
    value.score = score();
    value.total_time_ms = total_time_ms();
    value.best_lap_ms = _run_best_lap_ms;
    value.collisions = _collisions;
    value.mode = 0;
    return value;
}

}  // namespace racer
