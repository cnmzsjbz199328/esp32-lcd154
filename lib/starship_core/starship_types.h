#pragma once

// Pure C++11 shared types for the Starship vertical-scroller core.
//
// This header (and everything else under lib/starship_core) must stay free
// of Arduino/LovyanGFX/NimBLE/board-pin/audio headers so it links into the
// `native` PlatformIO test environment. Do not reuse or rename Racer's
// types -- Starship is an independent parallel implementation.

#include <stddef.h>
#include <stdint.h>

namespace starship {

// ---------------------------------------------------------------------
// Fixed resource caps (plan section 5.2). Pools never grow past these.
// ---------------------------------------------------------------------
constexpr uint8_t kMaxEnemies = 12;
constexpr uint8_t kMaxPlayerBullets = 48;
constexpr uint8_t kMaxEnemyBullets = 48;
constexpr uint8_t kMaxPickups = 6;
constexpr uint8_t kMaxParticles = 16;
constexpr uint8_t kMaxEncounterEvents = 64;
constexpr uint8_t kRankingEntryCount = 10;
constexpr uint8_t kEnemyTypeCount = 4;

// ---------------------------------------------------------------------
// Timing / tick model (plan section 5.3).
// ---------------------------------------------------------------------
constexpr uint32_t kTickMs = 20;
constexpr uint32_t kMaxCatchupTicksPerStep = 4;  // app-layer accumulator hint
constexpr uint32_t kCountdownMs = 2500;

// ---------------------------------------------------------------------
// World / voyage geometry (plan section 4.1 / 4.3).
// ---------------------------------------------------------------------
constexpr uint8_t kSectorCount = 5;
constexpr float kWorldSpeedPerSec = 150.0f;          // world units/sec at 1.0x
constexpr float kSectorLength = 3600.0f;             // world units per sector
constexpr float kTotalVoyageDistance =
    kSectorLength * static_cast<float>(kSectorCount);

constexpr float kMinSpeedRatio = 0.65f;
constexpr float kCruiseSpeedRatio = 1.00f;
constexpr float kMaxSpeedRatio = 1.45f;
constexpr float kAccelRatePerSec = 0.75f;
constexpr float kDecelRatePerSec = 0.95f;
constexpr float kRecenterRatePerSec = 0.30f;

// ---------------------------------------------------------------------
// Playfield (240x240, HUD occupies the top ~20px).
// ---------------------------------------------------------------------
constexpr float kFieldWidth = 240.0f;
constexpr float kFieldTop = 20.0f;
constexpr float kFieldBottom = 239.0f;
constexpr float kPlayerSpawnX = 120.0f;
constexpr float kPlayerSpawnY = 205.0f;
constexpr float kPlayerHalfWidth = 8.0f;

// Collision distances (simple radius-sum circles, tuned for readability at
// 240x240, not physical accuracy).
constexpr float kPlayerHitRadius = 9.0f;
constexpr float kEnemyHitRadius = 9.0f;
constexpr float kPlayerBulletHitRadius = 3.0f;
constexpr float kEnemyBulletHitRadius = 4.0f;

// ---------------------------------------------------------------------
// Death / respawn (plan section 4.5).
// ---------------------------------------------------------------------
constexpr uint32_t kExplodingMs = 600;
constexpr uint32_t kRespawnInvulnMs = 1500;

// ---------------------------------------------------------------------
// XP / skills (plan section 4.6).
// ---------------------------------------------------------------------
constexpr uint8_t kXpPickupThreshold = 3;
constexpr uint32_t kXpPickupScore = 50;
constexpr uint32_t kFormationClearBonus = 250;
constexpr uint32_t kSectorEndBonusMax = 500;
constexpr uint32_t kFinishBonus = 1000;

constexpr uint32_t kPlayerBaseFireCooldownMs = 220;
constexpr uint32_t kPlayerRapidFireCooldownMs = 85;
constexpr uint32_t kSpreadFireCooldownMs = 260;
constexpr uint32_t kSpiralFireCooldownMs = 220;

constexpr float kPlayerBulletDamageBase = 40.0f;
constexpr float kPlayerBulletDamageSpread = 20.0f;
constexpr float kPlayerBulletDamageSpiral = 26.0f;
constexpr float kPlayerBulletSpeed = 260.0f;   // magnitude, moves toward -y
constexpr float kEnemyBulletSpeed = 90.0f;     // magnitude, moves toward +y

constexpr uint8_t kSpreadBulletCount = 5;
constexpr uint8_t kSpiralPhaseTableSize = 16;

constexpr uint32_t kLaserTickMs = 100;
constexpr float kLaserDamagePerTick = 30.0f;
constexpr float kLaserHalfWidth = 10.0f;

constexpr uint32_t kRapidDurationMs = 7000;
constexpr uint32_t kSpiralDurationMs = 8000;
constexpr uint32_t kSpreadDurationMs = 8000;
constexpr uint32_t kLaserDurationMs = 5000;
constexpr uint32_t kInvincibleDurationMs = 6000;

// ---------------------------------------------------------------------
// Enemy parameter tables (plan section 4.4), indexed by EnemyType.
// ---------------------------------------------------------------------
constexpr float kEnemyBaseHp[kEnemyTypeCount] = {80.0f, 120.0f, 150.0f, 260.0f};
constexpr uint32_t kEnemyBaseScore[kEnemyTypeCount] = {100, 160, 220, 350};
constexpr uint32_t kEnemyFireCooldownMs[kEnemyTypeCount] = {1400, 1600, 0, 2200};
constexpr float kEnemySpeedY[kEnemyTypeCount] = {58.0f, 52.0f, 70.0f, 38.0f};

enum class StarshipState : uint8_t {
    Ready = 0,
    Countdown,
    Flying,
    Results,
};

enum class PlayerSubState : uint8_t {
    Alive = 0,
    Exploding,
};

enum class EnemyType : uint8_t {
    Scout = 0,
    Zigzag,
    Charger,
    Gunship,
};

// SkillType::None must sort/compare as "no skill" -- never treat it as an
// active timed skill.
enum class SkillType : uint8_t {
    None = 0,
    Rapid,
    Spiral,
    Spread,
    Laser,
    Invincible,
};

constexpr uint8_t kSkillCount = 5;  // excludes None

struct StarshipControlInput {
    float steering;         // -1 left, +1 right
    float throttle;         // -1 decelerate, +1 accelerate
    bool left_held;
    bool right_held;
    bool accelerate_held;
    bool decelerate_held;

    StarshipControlInput()
        : steering(0.0f), throttle(0.0f), left_held(false), right_held(false),
          accelerate_held(false), decelerate_held(false) {}
};

struct StarshipRunResult {
    uint32_t score;
    uint32_t elapsed_ms;   // display/diagnostic only -- never a ranking key
    uint16_t deaths;
    uint8_t sectors_cleared;
    uint8_t mode;

    StarshipRunResult()
        : score(0), elapsed_ms(0), deaths(0), sectors_cleared(0), mode(0) {}
};

struct Enemy {
    bool active;
    EnemyType type;
    float x;
    float y;
    float hp;
    float phase_ms;        // per-type movement phase accumulator
    float fire_cooldown_ms;
    float lock_x;          // Charger: player x captured at spawn
    bool diving;            // Charger: homing -> dive phase switch
    uint16_t formation_id;
    bool formation_last;    // last enemy of its formation (drops a pickup)

    Enemy()
        : active(false), type(EnemyType::Scout), x(0.0f), y(0.0f), hp(0.0f),
          phase_ms(0.0f), fire_cooldown_ms(0.0f), lock_x(0.0f), diving(false),
          formation_id(0), formation_last(false) {}
};

struct PlayerBullet {
    bool active;
    float x;
    float y;
    float vx;
    float vy;
    float damage;

    PlayerBullet()
        : active(false), x(0.0f), y(0.0f), vx(0.0f), vy(0.0f), damage(0.0f) {}
};

struct EnemyBullet {
    bool active;
    float x;
    float y;
    float vx;
    float vy;

    EnemyBullet() : active(false), x(0.0f), y(0.0f), vx(0.0f), vy(0.0f) {}
};

struct Pickup {
    bool active;
    float x;
    float y;

    Pickup() : active(false), x(0.0f), y(0.0f) {}
};

// Visual-only spawn record; the core owns it so kill/death events have a
// single source of truth, but it carries no gameplay weight (no hp/damage).
struct ParticleEvent {
    bool active;
    float x;
    float y;
    uint8_t kind;   // 0 = enemy explosion, 1 = player explosion, 2 = pickup spark
    uint32_t ttl_ms;

    ParticleEvent()
        : active(false), x(0.0f), y(0.0f), kind(0), ttl_ms(0) {}
};

struct EncounterEvent {
    float trigger_distance;
    EnemyType type;
    float spawn_x;
    uint8_t formation_size;
    uint8_t sector_index;

    EncounterEvent()
        : trigger_distance(0.0f), type(EnemyType::Scout), spawn_x(0.0f),
          formation_size(1), sector_index(0) {}
};

// Deterministic xorshift32. Never called with a zero state (reset() below
// coerces seed 0 -> 1); exposed so tests can predict the exact sequence the
// core will draw for skill selection.
inline uint32_t starship_xorshift32_next(uint32_t& state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

}  // namespace starship
