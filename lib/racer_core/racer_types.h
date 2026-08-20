#pragma once

#include <stdint.h>

namespace racer {

constexpr uint16_t kSegmentCount = 290;
constexpr uint8_t kTrafficCarCount = 4;
constexpr uint8_t kRankingEntryCount = 10;
constexpr uint8_t kMapPointCount = 64;
constexpr float kSegmentLength = 20.0f;
constexpr float kTrackLength = static_cast<float>(kSegmentCount) * kSegmentLength;
constexpr float kMaxSpeed = 280.0f;
constexpr float kMaxBoostedSpeed = 364.0f;
constexpr float kRoadHalfWidth = 1.0f;
constexpr float kPlayerHalfWidth = 1.6f;
constexpr float kOffRoadSpeedFactor = 0.62f;
constexpr float kOffRoadSteeringFactor = 0.68f;
constexpr float kCollisionDistance = 23.0f;
constexpr float kCollisionLaneOverlap = 0.28f;
constexpr float kCleanOvertakeWindow = 320.0f;
constexpr float kBehindWindow = 40.0f;
constexpr int32_t kCollisionScorePenalty = 250;
constexpr int32_t kCleanOvertakeScore = 180;
constexpr float kDriftYawThresholdDps = 35.0f;
constexpr float kDriftCurveThreshold = 0.001f;
constexpr float kDriftBoostDuration = 1.0f;
constexpr uint8_t kRaceLaps = 3;

enum class RacerState : uint8_t {
    Ready = 0,
    Countdown,
    Racing,
    Finished,
    Rankings,
};

enum class RacerInputSource : uint8_t {
    LocalImu = 0,
    RemoteImu,
};

struct RacerControlInput {
    float steering;       // -1 left, +1 right
    float pitch;          // -1 brake, +1 accelerate
    float yaw_rate_dps;   // positive magnitude is enough for drift detection
    bool left_held;
    bool right_held;

    RacerControlInput()
        : steering(0.0f), pitch(0.0f), yaw_rate_dps(0.0f),
          left_held(false), right_held(false) {}
};

struct RacerRunResult {
    uint32_t score;
    uint32_t total_time_ms;
    uint32_t best_lap_ms;
    uint16_t collisions;
    uint8_t mode;

    RacerRunResult()
        : score(0), total_time_ms(0), best_lap_ms(0), collisions(0), mode(0) {}
};

struct TrafficCar {
    float distance;
    float lane;
    float speed;
    uint16_t color;
    bool clean_overtake_eligible;

    TrafficCar()
        : distance(0.0f), lane(0.0f), speed(0.0f), color(0),
          clean_overtake_eligible(false) {}
};

struct MapPoint {
    float x;
    float y;
};

}  // namespace racer
