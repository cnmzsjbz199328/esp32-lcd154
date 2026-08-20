#pragma once

#include <stdint.h>

#include "racer_track.h"

namespace racer {

class RacerGame {
public:
    RacerGame();

    void reset(uint32_t now_ms);
    void confirm(uint32_t now_ms);
    void update(uint32_t now_ms, const RacerControlInput& input);

    RacerState state() const { return _state; }
    const RacerTrack& track() const { return _track; }
    const TrafficCar& traffic(size_t index) const { return _traffic[index % kTrafficCarCount]; }
    const TrafficCar* traffic_data() const { return _traffic; }
    const RacerControlInput& input() const { return _input; }

    float distance() const { return _distance; }
    float player_x() const { return _player_x; }
    float speed() const { return _speed; }
    bool on_road() const { return _on_road; }
    uint8_t completed_laps() const { return _completed_laps; }
    uint32_t total_time_ms() const;
    uint32_t current_lap_time_ms() const;
    uint32_t last_lap_time_ms() const { return _last_lap_ms; }
    uint32_t best_lap_ms() const { return _run_best_lap_ms; }
    uint32_t drift_charge_percent() const;
    float boost_remaining() const { return _drift_boost_remaining; }
    uint32_t score() const { return _score < 0 ? 0U : static_cast<uint32_t>(_score); }
    uint16_t collisions() const { return _collisions; }
    uint16_t clean_overtakes() const { return _clean_overtakes; }
    float collision_cooldown() const { return _collision_cooldown; }
    RacerRunResult result() const;

private:
    RacerTrack _track;
    TrafficCar _traffic[kTrafficCarCount];
    RacerControlInput _input;
    RacerState _state;
    uint32_t _last_update_ms;
    uint32_t _countdown_started_ms;
    float _distance;
    float _player_x;
    float _speed;
    bool _on_road;
    float _race_elapsed;
    float _lap_elapsed;
    uint32_t _last_lap_ms;
    uint32_t _run_best_lap_ms;
    uint8_t _completed_laps;
    int32_t _score;
    uint16_t _collisions;
    uint16_t _clean_overtakes;
    float _collision_cooldown;
    float _drift_charge;
    float _drift_boost_remaining;
    bool _was_in_curve;
    bool _was_on_road;
    bool _finish_reported;

    void reset_traffic();
    void update_racing(float dt, const RacerControlInput& input);
    void update_traffic(float dt, float previous_distance);
    void finish_race();
};

}  // namespace racer
