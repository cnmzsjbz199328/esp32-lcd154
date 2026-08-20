#include "starship_game.h"

#include <cmath>

namespace starship {
namespace {

float clamp_value(float value, float low, float high)
{
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

bool circles_overlap(float x1, float y1, float r1, float x2, float y2, float r2)
{
    const float dx = x1 - x2;
    const float dy = y1 - y2;
    const float rr = r1 + r2;
    return (dx * dx + dy * dy) <= (rr * rr);
}

// Precomputed sin() table for 16 evenly spaced phase steps (22.5 deg apart),
// used by the Spiral skill so the hot bullet-spawn path never calls sinf().
constexpr float kSpiralTable[kSpiralPhaseTableSize] = {
    0.0000f, 0.3827f, 0.7071f, 0.9239f, 1.0000f, 0.9239f, 0.7071f, 0.3827f,
    0.0000f, -0.3827f, -0.7071f, -0.9239f, -1.0000f, -0.9239f, -0.7071f, -0.3827f,
};

// Fixed Spread fan angles: -24, -12, 0, 12, 24 degrees, precomputed.
struct SpreadDir { float sin_v; float cos_v; };
constexpr SpreadDir kSpreadTable[kSpreadBulletCount] = {
    {-0.4067f, 0.9135f},
    {-0.2079f, 0.9781f},
    {0.0000f, 1.0000f},
    {0.2079f, 0.9781f},
    {0.4067f, 0.9135f},
};

constexpr SkillType kSkillCycle[kSkillCount] = {
    SkillType::Rapid, SkillType::Spiral, SkillType::Spread, SkillType::Laser,
    SkillType::Invincible,
};

uint32_t duration_for_skill(SkillType type)
{
    switch (type) {
        case SkillType::Rapid: return kRapidDurationMs;
        case SkillType::Spiral: return kSpiralDurationMs;
        case SkillType::Spread: return kSpreadDurationMs;
        case SkillType::Laser: return kLaserDurationMs;
        case SkillType::Invincible: return kInvincibleDurationMs;
        default: return 0;
    }
}

}  // namespace

StarshipGame::StarshipGame()
    : _state(StarshipState::Ready), _seed(1), _rng_state(1), _tick_count(0),
      _countdown_ticks_remaining(0), _distance(0.0f), _sectors_cleared(0),
      _sector_enemy_spawned(0), _sector_enemy_killed(0), _finished(false),
      _speed_ratio(kCruiseSpeedRatio), _player_x(kPlayerSpawnX),
      _player_sub_state(PlayerSubState::Alive), _explode_remaining_ms(0),
      _invuln_remaining_ms(0), _skill_type(SkillType::None), _skill_remaining_ms(0),
      _skill_phase_index(0), _laser_tick_accum_ms(0),
      _player_fire_cooldown_ms(kPlayerBaseFireCooldownMs), _xp_progress(0), _score(0),
      _deaths(0), _next_encounter_index(0), _kills_total(0), _skill_activations(0),
      _sector_transitions(0), _enemy_pool_drops(0), _player_bullet_pool_drops(0),
      _enemy_bullet_pool_drops(0), _pickup_pool_drops(0), _particle_pool_drops(0)
{
    reset(1);
}

void StarshipGame::reset(uint32_t seed)
{
    _seed = (seed == 0) ? 1 : seed;
    _rng_state = _seed;
    _state = StarshipState::Ready;
    _tick_count = 0;
    _countdown_ticks_remaining = kCountdownMs / kTickMs;

    _distance = 0.0f;
    _sectors_cleared = 0;
    _sector_enemy_spawned = 0;
    _sector_enemy_killed = 0;
    _finished = false;

    _speed_ratio = kCruiseSpeedRatio;
    _player_x = kPlayerSpawnX;
    _player_sub_state = PlayerSubState::Alive;
    _explode_remaining_ms = 0;
    _invuln_remaining_ms = 0;

    _skill_type = SkillType::None;
    _skill_remaining_ms = 0;
    _skill_phase_index = 0;
    _laser_tick_accum_ms = 0;
    _player_fire_cooldown_ms = kPlayerBaseFireCooldownMs;

    _xp_progress = 0;
    _score = 0;
    _deaths = 0;

    _next_encounter_index = 0;
    for (size_t i = 0; i < kMaxEncounterEvents; ++i) _formations[i] = FormationTrack();

    _kills_total = 0;
    _skill_activations = 0;
    _sector_transitions = 0;
    _enemy_pool_drops = 0;
    _player_bullet_pool_drops = 0;
    _enemy_bullet_pool_drops = 0;
    _pickup_pool_drops = 0;
    _particle_pool_drops = 0;

    clear_all_pools();
}

void StarshipGame::clear_all_pools()
{
    for (size_t i = 0; i < kMaxEnemies; ++i) _enemies[i] = Enemy();
    for (size_t i = 0; i < kMaxPlayerBullets; ++i) _player_bullets[i] = PlayerBullet();
    for (size_t i = 0; i < kMaxEnemyBullets; ++i) _enemy_bullets[i] = EnemyBullet();
    for (size_t i = 0; i < kMaxPickups; ++i) _pickups[i] = Pickup();
    for (size_t i = 0; i < kMaxParticles; ++i) _particles[i] = ParticleEvent();
}

void StarshipGame::confirm()
{
    if (_state == StarshipState::Ready) {
        _state = StarshipState::Countdown;
    } else if (_state == StarshipState::Results) {
        const uint32_t seed = _seed;
        reset(seed);
        _state = StarshipState::Countdown;
    }
}

void StarshipGame::update_tick(const StarshipControlInput& input)
{
    if (_state == StarshipState::Ready || _state == StarshipState::Results) return;

    ++_tick_count;

    if (_state == StarshipState::Countdown) {
        if (_countdown_ticks_remaining > 0) --_countdown_ticks_remaining;
        if (_countdown_ticks_remaining == 0) _state = StarshipState::Flying;
        return;
    }

    simulate_flying_tick(input);
}

void StarshipGame::simulate_flying_tick(const StarshipControlInput& input)
{
    const float dt = static_cast<float>(kTickMs) * 0.001f;

    // Order fixed per plan 5.3: input/speed -> spawn -> move -> player fire
    // -> collision -> recycle -> settlement.
    update_speed_and_steering(input, dt);
    _distance += _speed_ratio * kWorldSpeedPerSec * dt;
    if (_distance > kTotalVoyageDistance) _distance = kTotalVoyageDistance;

    spawn_due_encounters();
    move_enemies(dt);
    update_enemy_firing(dt);
    update_player_firing(dt);
    update_laser(dt);
    resolve_collisions();
    resolve_pickups();
    update_skill_timer();
    update_respawn();
    recycle_offscreen();
    update_sector_progress();
}

void StarshipGame::update_speed_and_steering(const StarshipControlInput& input, float dt)
{
    const bool accel = input.accelerate_held || input.throttle > 0.05f;
    const bool decel = input.decelerate_held || input.throttle < -0.05f;
    float target = kCruiseSpeedRatio;
    float rate = kRecenterRatePerSec;
    if (accel && !decel) {
        target = kMaxSpeedRatio;
        rate = kAccelRatePerSec;
    } else if (decel && !accel) {
        target = kMinSpeedRatio;
        rate = kDecelRatePerSec;
    }
    const float diff = target - _speed_ratio;
    const float step = rate * dt;
    if (diff > step) _speed_ratio += step;
    else if (diff < -step) _speed_ratio -= step;
    else _speed_ratio = target;
    _speed_ratio = clamp_value(_speed_ratio, kMinSpeedRatio, kMaxSpeedRatio);

    if (_player_sub_state == PlayerSubState::Alive) {
        const float key_steer = (input.right_held ? 1.0f : 0.0f) - (input.left_held ? 1.0f : 0.0f);
        const float steer = clamp_value(input.steering + key_steer, -1.0f, 1.0f);
        constexpr float kMoveRate = 170.0f;  // px/sec at full deflection
        _player_x += steer * kMoveRate * dt;
        _player_x = clamp_value(_player_x, kPlayerHalfWidth, kFieldWidth - kPlayerHalfWidth);
    }
}

void StarshipGame::spawn_due_encounters()
{
    while (_next_encounter_index < _encounters.count() &&
           _encounters.at(_next_encounter_index).trigger_distance <= _distance) {
        spawn_formation(_encounters.at(_next_encounter_index),
                        static_cast<uint16_t>(_next_encounter_index));
        ++_next_encounter_index;
    }
}

void StarshipGame::spawn_formation(const EncounterEvent& event, uint16_t formation_id)
{
    FormationTrack& track = _formations[formation_id];
    track = FormationTrack();
    for (uint8_t i = 0; i < event.formation_size; ++i) {
        const float x = clamp_value(event.spawn_x + static_cast<float>(i) * 22.0f,
                                     kPlayerHalfWidth, kFieldWidth - kPlayerHalfWidth);
        const bool last = (i == static_cast<uint8_t>(event.formation_size - 1));
        if (spawn_enemy(event.type, x, kFieldTop - 12.0f, formation_id, last)) {
            ++track.total;
            ++_sector_enemy_spawned;
        } else {
            ++_enemy_pool_drops;
        }
    }
}

bool StarshipGame::spawn_enemy(EnemyType type, float x, float y, uint16_t formation_id,
                                bool formation_last)
{
    for (uint8_t i = 0; i < kMaxEnemies; ++i) {
        if (_enemies[i].active) continue;
        Enemy& e = _enemies[i];
        e = Enemy();
        e.active = true;
        e.type = type;
        e.x = x;
        e.y = y;
        e.hp = kEnemyBaseHp[static_cast<uint8_t>(type)];
        e.fire_cooldown_ms = static_cast<float>(kEnemyFireCooldownMs[static_cast<uint8_t>(type)]);
        e.lock_x = _player_x;
        e.diving = false;
        e.formation_id = formation_id;
        e.formation_last = formation_last;
        return true;
    }
    return false;
}

bool StarshipGame::debug_spawn_enemy(EnemyType type, float x, float y)
{
    // Sentinel formation id (>= kMaxEncounterEvents) is skipped by all
    // formation-tracking code paths, so a debug enemy never corrupts a real
    // formation's clear-bonus bookkeeping.
    return spawn_enemy(type, x, y, static_cast<uint16_t>(kMaxEncounterEvents), false);
}

void StarshipGame::move_enemies(float dt)
{
    const float dt_ms = static_cast<float>(kTickMs);
    for (uint8_t i = 0; i < kMaxEnemies; ++i) {
        Enemy& e = _enemies[i];
        if (!e.active) continue;
        e.phase_ms += dt_ms;

        switch (e.type) {
            case EnemyType::Scout: {
                const float t = std::fmod(e.phase_ms, 1600.0f) / 1600.0f;  // 0..1
                const float tri = (t < 0.5f) ? (t * 4.0f - 1.0f) : (3.0f - t * 4.0f);
                e.x += tri * 12.0f * dt;
                e.x = clamp_value(e.x, kPlayerHalfWidth, kFieldWidth - kPlayerHalfWidth);
                e.y += kEnemySpeedY[static_cast<uint8_t>(EnemyType::Scout)] * _speed_ratio * dt;
                break;
            }
            case EnemyType::Zigzag: {
                const float t = std::fmod(e.phase_ms, 900.0f) / 900.0f;
                const float tri = (t < 0.5f) ? (t * 4.0f - 1.0f) : (3.0f - t * 4.0f);
                e.x += tri * 34.0f * dt;
                e.x = clamp_value(e.x, kPlayerHalfWidth, kFieldWidth - kPlayerHalfWidth);
                e.y += kEnemySpeedY[static_cast<uint8_t>(EnemyType::Zigzag)] * _speed_ratio * dt;
                break;
            }
            case EnemyType::Charger: {
                if (!e.diving) {
                    const float delta = e.lock_x - e.x;
                    const float step = 70.0f * dt;
                    if (std::fabs(delta) <= step || e.phase_ms > 500.0f) {
                        e.diving = true;
                    } else {
                        e.x += (delta > 0.0f) ? step : -step;
                    }
                    e.y += kEnemySpeedY[static_cast<uint8_t>(EnemyType::Charger)] * 0.4f *
                           _speed_ratio * dt;
                } else {
                    e.y += kEnemySpeedY[static_cast<uint8_t>(EnemyType::Charger)] * 2.2f *
                           _speed_ratio * dt;
                }
                break;
            }
            case EnemyType::Gunship:
            default: {
                e.y += kEnemySpeedY[static_cast<uint8_t>(EnemyType::Gunship)] * _speed_ratio * dt;
                break;
            }
        }
    }
}

void StarshipGame::update_enemy_firing(float dt)
{
    const float dt_ms = static_cast<float>(kTickMs);
    for (uint8_t i = 0; i < kMaxEnemies; ++i) {
        Enemy& e = _enemies[i];
        if (!e.active) continue;
        const uint8_t type_index = static_cast<uint8_t>(e.type);
        if (kEnemyFireCooldownMs[type_index] == 0) continue;  // Charger never fires
        if (e.y < kFieldTop || e.y > kFieldBottom) continue;
        if (e.fire_cooldown_ms > dt_ms) {
            e.fire_cooldown_ms -= dt_ms;
            continue;
        }
        e.fire_cooldown_ms = static_cast<float>(kEnemyFireCooldownMs[type_index]);

        switch (e.type) {
            case EnemyType::Scout:
                if (!spawn_enemy_bullet(e.x, e.y, 0.0f, kEnemyBulletSpeed)) ++_enemy_bullet_pool_drops;
                break;
            case EnemyType::Zigzag:
                if (!spawn_enemy_bullet(e.x, e.y, -35.0f, kEnemyBulletSpeed)) ++_enemy_bullet_pool_drops;
                if (!spawn_enemy_bullet(e.x, e.y, 35.0f, kEnemyBulletSpeed)) ++_enemy_bullet_pool_drops;
                break;
            case EnemyType::Gunship:
                if (!spawn_enemy_bullet(e.x, e.y, -55.0f, kEnemyBulletSpeed)) ++_enemy_bullet_pool_drops;
                if (!spawn_enemy_bullet(e.x, e.y, 0.0f, kEnemyBulletSpeed)) ++_enemy_bullet_pool_drops;
                if (!spawn_enemy_bullet(e.x, e.y, 55.0f, kEnemyBulletSpeed)) ++_enemy_bullet_pool_drops;
                break;
            default:
                break;
        }
    }
    (void)dt;
}

bool StarshipGame::spawn_enemy_bullet(float x, float y, float vx, float vy)
{
    for (uint8_t i = 0; i < kMaxEnemyBullets; ++i) {
        if (_enemy_bullets[i].active) continue;
        _enemy_bullets[i] = EnemyBullet();
        _enemy_bullets[i].active = true;
        _enemy_bullets[i].x = x;
        _enemy_bullets[i].y = y;
        _enemy_bullets[i].vx = vx;
        _enemy_bullets[i].vy = vy;
        return true;
    }
    return false;
}

void StarshipGame::update_player_firing(float dt)
{
    // Enemy bullets always keep moving; do that first regardless of player
    // fire state.
    for (uint8_t i = 0; i < kMaxEnemyBullets; ++i) {
        if (!_enemy_bullets[i].active) continue;
        _enemy_bullets[i].x += _enemy_bullets[i].vx * dt;
        _enemy_bullets[i].y += _enemy_bullets[i].vy * dt;
    }
    for (uint8_t i = 0; i < kMaxPlayerBullets; ++i) {
        if (!_player_bullets[i].active) continue;
        _player_bullets[i].x += _player_bullets[i].vx * dt;
        _player_bullets[i].y += _player_bullets[i].vy * dt;
    }

    if (_player_sub_state != PlayerSubState::Alive) return;
    if (_skill_type == SkillType::Laser) return;  // laser replaces the auto-fire weapon

    const float dt_ms = static_cast<float>(kTickMs);
    if (_player_fire_cooldown_ms > dt_ms) {
        _player_fire_cooldown_ms -= dt_ms;
        return;
    }
    fire_player_weapon();
}

void StarshipGame::fire_player_weapon()
{
    const float muzzle_y = kPlayerSpawnY - 10.0f;
    switch (_skill_type) {
        case SkillType::Rapid:
            _player_fire_cooldown_ms = static_cast<float>(kPlayerRapidFireCooldownMs);
            if (!spawn_player_bullet(_player_x, muzzle_y, 0.0f, -kPlayerBulletSpeed,
                                      kPlayerBulletDamageBase)) {
                ++_player_bullet_pool_drops;
            }
            break;
        case SkillType::Spiral: {
            _player_fire_cooldown_ms = static_cast<float>(kSpiralFireCooldownMs);
            const uint8_t idx_a = _skill_phase_index % kSpiralPhaseTableSize;
            const uint8_t idx_b = static_cast<uint8_t>((_skill_phase_index + kSpiralPhaseTableSize / 2) %
                                                        kSpiralPhaseTableSize);
            const float vx_a = kSpiralTable[idx_a] * 90.0f;
            const float vx_b = kSpiralTable[idx_b] * 90.0f;
            if (!spawn_player_bullet(_player_x, muzzle_y, vx_a, -kPlayerBulletSpeed,
                                      kPlayerBulletDamageSpiral)) {
                ++_player_bullet_pool_drops;
            }
            if (!spawn_player_bullet(_player_x, muzzle_y, vx_b, -kPlayerBulletSpeed,
                                      kPlayerBulletDamageSpiral)) {
                ++_player_bullet_pool_drops;
            }
            _skill_phase_index = static_cast<uint8_t>((_skill_phase_index + 1) % kSpiralPhaseTableSize);
            break;
        }
        case SkillType::Spread:
            _player_fire_cooldown_ms = static_cast<float>(kSpreadFireCooldownMs);
            for (uint8_t i = 0; i < kSpreadBulletCount; ++i) {
                const float vx = kSpreadTable[i].sin_v * kPlayerBulletSpeed;
                const float vy = -kSpreadTable[i].cos_v * kPlayerBulletSpeed;
                if (!spawn_player_bullet(_player_x, muzzle_y, vx, vy, kPlayerBulletDamageSpread)) {
                    ++_player_bullet_pool_drops;
                }
            }
            break;
        case SkillType::None:
        case SkillType::Invincible:
        default:
            _player_fire_cooldown_ms = static_cast<float>(kPlayerBaseFireCooldownMs);
            if (!spawn_player_bullet(_player_x, muzzle_y, 0.0f, -kPlayerBulletSpeed,
                                      kPlayerBulletDamageBase)) {
                ++_player_bullet_pool_drops;
            }
            break;
    }
}

bool StarshipGame::spawn_player_bullet(float x, float y, float vx, float vy, float damage)
{
    for (uint8_t i = 0; i < kMaxPlayerBullets; ++i) {
        if (_player_bullets[i].active) continue;
        _player_bullets[i] = PlayerBullet();
        _player_bullets[i].active = true;
        _player_bullets[i].x = x;
        _player_bullets[i].y = y;
        _player_bullets[i].vx = vx;
        _player_bullets[i].vy = vy;
        _player_bullets[i].damage = damage;
        return true;
    }
    return false;
}

void StarshipGame::update_laser(float dt)
{
    (void)dt;
    if (_skill_type != SkillType::Laser) {
        _laser_tick_accum_ms = 0;
        return;
    }
    _laser_tick_accum_ms += kTickMs;
    if (_laser_tick_accum_ms < kLaserTickMs) return;
    _laser_tick_accum_ms -= kLaserTickMs;

    for (uint8_t i = 0; i < kMaxEnemies; ++i) {
        Enemy& e = _enemies[i];
        if (!e.active) continue;
        if (e.y >= kPlayerSpawnY) continue;
        if (std::fabs(e.x - _player_x) > kLaserHalfWidth) continue;
        damage_enemy(i, kLaserDamagePerTick);
    }
}

void StarshipGame::resolve_collisions()
{
    // Player bullets vs enemies: each bullet is single-target (base/Rapid/
    // Spiral/Spread); the Laser beam pierces via update_laser() instead.
    for (uint8_t bi = 0; bi < kMaxPlayerBullets; ++bi) {
        PlayerBullet& b = _player_bullets[bi];
        if (!b.active) continue;
        for (uint8_t ei = 0; ei < kMaxEnemies; ++ei) {
            Enemy& e = _enemies[ei];
            if (!e.active) continue;
            if (!circles_overlap(b.x, b.y, kPlayerBulletHitRadius, e.x, e.y, kEnemyHitRadius)) continue;
            damage_enemy(ei, b.damage);
            b.active = false;
            break;
        }
    }

    bool player_hit = false;
    const bool vulnerable = player_vulnerable();

    if (vulnerable) {
        for (uint8_t i = 0; i < kMaxEnemyBullets && !player_hit; ++i) {
            EnemyBullet& b = _enemy_bullets[i];
            if (!b.active) continue;
            if (!circles_overlap(b.x, b.y, kEnemyBulletHitRadius, _player_x, kPlayerSpawnY,
                                  kPlayerHitRadius)) {
                continue;
            }
            b.active = false;
            trigger_player_hit();
            player_hit = true;
        }
    }
    if (vulnerable && !player_hit) {
        for (uint8_t i = 0; i < kMaxEnemies && !player_hit; ++i) {
            Enemy& e = _enemies[i];
            if (!e.active) continue;
            if (!circles_overlap(e.x, e.y, kEnemyHitRadius, _player_x, kPlayerSpawnY,
                                  kPlayerHitRadius)) {
                continue;
            }
            trigger_player_hit();
            player_hit = true;
        }
    }
}

void StarshipGame::damage_enemy(uint8_t index, float damage)
{
    Enemy& e = _enemies[index];
    if (!e.active) return;
    e.hp -= damage;
    if (e.hp <= 0.0f) kill_enemy(index);
}

void StarshipGame::kill_enemy(uint8_t index)
{
    Enemy& e = _enemies[index];
    _score += kEnemyBaseScore[static_cast<uint8_t>(e.type)];
    ++_kills_total;
    ++_sector_enemy_killed;

    if (e.formation_id < kMaxEncounterEvents) {
        FormationTrack& track = _formations[e.formation_id];
        if (track.total > 0) {
            if (track.killed < track.total) ++track.killed;
            if (!track.awarded && track.killed >= track.total) {
                _score += kFormationClearBonus;
                track.awarded = true;
            }
        }
    }

    if (e.formation_last || e.type == EnemyType::Gunship) {
        if (!spawn_pickup(e.x, e.y)) ++_pickup_pool_drops;
    }
    if (!spawn_particle(e.x, e.y, 0)) ++_particle_pool_drops;

    e.active = false;
}

bool StarshipGame::spawn_pickup(float x, float y)
{
    for (uint8_t i = 0; i < kMaxPickups; ++i) {
        if (_pickups[i].active) continue;
        _pickups[i] = Pickup();
        _pickups[i].active = true;
        _pickups[i].x = x;
        _pickups[i].y = y;
        return true;
    }
    return false;
}

bool StarshipGame::debug_spawn_player_bullet(float x, float y, float vx, float vy, float damage)
{
    if (!spawn_player_bullet(x, y, vx, vy, damage)) {
        ++_player_bullet_pool_drops;
        return false;
    }
    return true;
}

bool StarshipGame::debug_spawn_pickup(float x, float y)
{
    if (!spawn_pickup(x, y)) {
        ++_pickup_pool_drops;
        return false;
    }
    return true;
}

bool StarshipGame::spawn_particle(float x, float y, uint8_t kind)
{
    for (uint8_t i = 0; i < kMaxParticles; ++i) {
        if (_particles[i].active) continue;
        _particles[i] = ParticleEvent();
        _particles[i].active = true;
        _particles[i].x = x;
        _particles[i].y = y;
        _particles[i].kind = kind;
        _particles[i].ttl_ms = 400;
        return true;
    }
    return false;
}

void StarshipGame::resolve_pickups()
{
    const float dt = static_cast<float>(kTickMs) * 0.001f;
    for (uint8_t i = 0; i < kMaxPickups; ++i) {
        if (!_pickups[i].active) continue;
        _pickups[i].y += kEnemySpeedY[static_cast<uint8_t>(EnemyType::Scout)] * _speed_ratio * dt;
    }
    if (_player_sub_state != PlayerSubState::Alive) return;
    for (uint8_t i = 0; i < kMaxPickups; ++i) {
        Pickup& p = _pickups[i];
        if (!p.active) continue;
        if (!circles_overlap(p.x, p.y, 6.0f, _player_x, kPlayerSpawnY, kPlayerHitRadius)) continue;
        p.active = false;
        _score += kXpPickupScore;
        if (!spawn_particle(p.x, p.y, 2)) ++_particle_pool_drops;
        ++_xp_progress;
        if (_xp_progress >= kXpPickupThreshold) {
            _xp_progress = 0;
            activate_random_skill();
        }
    }
}

void StarshipGame::activate_random_skill()
{
    const uint32_t r = starship_xorshift32_next(_rng_state);
    const SkillType picked = kSkillCycle[r % kSkillCount];
    debug_force_skill(picked, duration_for_skill(picked));
    ++_skill_activations;
}

void StarshipGame::debug_force_skill(SkillType type, uint32_t remaining_ms)
{
    if (_skill_type == type) {
        _skill_remaining_ms = remaining_ms;  // refresh
    } else {
        _skill_type = type;
        _skill_remaining_ms = remaining_ms;  // replace
        _skill_phase_index = 0;
        _laser_tick_accum_ms = 0;
    }
}

void StarshipGame::debug_set_player_x(float x)
{
    _player_x = clamp_value(x, kPlayerHalfWidth, kFieldWidth - kPlayerHalfWidth);
}

void StarshipGame::trigger_player_hit()
{
    if (_player_sub_state != PlayerSubState::Alive) return;
    _deaths = (_deaths < 0xFFFFU) ? static_cast<uint16_t>(_deaths + 1) : 0xFFFFU;
    _player_sub_state = PlayerSubState::Exploding;
    _explode_remaining_ms = kExplodingMs;
    _skill_type = SkillType::None;
    _skill_remaining_ms = 0;
    _laser_tick_accum_ms = 0;
    if (!spawn_particle(_player_x, kPlayerSpawnY, 1)) ++_particle_pool_drops;
}

void StarshipGame::update_skill_timer()
{
    if (_skill_type == SkillType::None) return;
    const uint32_t dt_ms = kTickMs;
    if (_skill_remaining_ms > dt_ms) {
        _skill_remaining_ms -= dt_ms;
    } else {
        _skill_remaining_ms = 0;
        _skill_type = SkillType::None;
        _laser_tick_accum_ms = 0;
    }
}

void StarshipGame::update_respawn()
{
    if (_player_sub_state == PlayerSubState::Exploding) {
        const uint32_t dt_ms = kTickMs;
        if (_explode_remaining_ms > dt_ms) {
            _explode_remaining_ms -= dt_ms;
        } else {
            _explode_remaining_ms = 0;
            _player_sub_state = PlayerSubState::Alive;
            _player_x = kPlayerSpawnX;
            _invuln_remaining_ms = kRespawnInvulnMs;
            _speed_ratio = kCruiseSpeedRatio;
        }
        return;
    }
    if (_invuln_remaining_ms > 0) {
        const uint32_t dt_ms = kTickMs;
        _invuln_remaining_ms = (_invuln_remaining_ms > dt_ms) ? (_invuln_remaining_ms - dt_ms) : 0;
    }
}

void StarshipGame::recycle_offscreen()
{
    constexpr float kMargin = 40.0f;
    for (uint8_t i = 0; i < kMaxEnemies; ++i) {
        Enemy& e = _enemies[i];
        if (e.active && e.y > kFieldBottom + kMargin) e.active = false;
    }
    for (uint8_t i = 0; i < kMaxPlayerBullets; ++i) {
        PlayerBullet& b = _player_bullets[i];
        if (b.active && (b.y < kFieldTop - kMargin || b.y > kFieldBottom + kMargin ||
                          b.x < -kMargin || b.x > kFieldWidth + kMargin)) {
            b.active = false;
        }
    }
    for (uint8_t i = 0; i < kMaxEnemyBullets; ++i) {
        EnemyBullet& b = _enemy_bullets[i];
        if (b.active && (b.y < kFieldTop - kMargin || b.y > kFieldBottom + kMargin ||
                          b.x < -kMargin || b.x > kFieldWidth + kMargin)) {
            b.active = false;
        }
    }
    for (uint8_t i = 0; i < kMaxPickups; ++i) {
        Pickup& p = _pickups[i];
        if (p.active && p.y > kFieldBottom + kMargin) p.active = false;
    }
    for (uint8_t i = 0; i < kMaxParticles; ++i) {
        ParticleEvent& p = _particles[i];
        if (!p.active) continue;
        if (p.ttl_ms > kTickMs) p.ttl_ms -= kTickMs;
        else p.active = false;
    }
}

void StarshipGame::update_sector_progress()
{
    while (_sectors_cleared < static_cast<uint8_t>(kSectorCount - 1) &&
           _distance >= kSectorLength * static_cast<float>(_sectors_cleared + 1)) {
        const uint32_t bonus = (_sector_enemy_spawned > 0)
            ? static_cast<uint32_t>(static_cast<float>(_sector_enemy_killed) /
                                     static_cast<float>(_sector_enemy_spawned) *
                                     static_cast<float>(kSectorEndBonusMax))
            : 0U;
        _score += bonus;
        ++_sectors_cleared;
        ++_sector_transitions;
        _sector_enemy_spawned = 0;
        _sector_enemy_killed = 0;
    }

    if (!_finished && _distance >= kTotalVoyageDistance) {
        const uint32_t bonus = (_sector_enemy_spawned > 0)
            ? static_cast<uint32_t>(static_cast<float>(_sector_enemy_killed) /
                                     static_cast<float>(_sector_enemy_spawned) *
                                     static_cast<float>(kSectorEndBonusMax))
            : 0U;
        _score += bonus;
        _score += kFinishBonus;
        _sectors_cleared = kSectorCount;
        ++_sector_transitions;
        _finished = true;
        _state = StarshipState::Results;
        clear_all_pools();
    }
}

uint8_t StarshipGame::enemy_active_count() const
{
    uint8_t count = 0;
    for (uint8_t i = 0; i < kMaxEnemies; ++i) if (_enemies[i].active) ++count;
    return count;
}

uint8_t StarshipGame::player_bullet_active_count() const
{
    uint8_t count = 0;
    for (uint8_t i = 0; i < kMaxPlayerBullets; ++i) if (_player_bullets[i].active) ++count;
    return count;
}

uint8_t StarshipGame::enemy_bullet_active_count() const
{
    uint8_t count = 0;
    for (uint8_t i = 0; i < kMaxEnemyBullets; ++i) if (_enemy_bullets[i].active) ++count;
    return count;
}

uint8_t StarshipGame::pickup_active_count() const
{
    uint8_t count = 0;
    for (uint8_t i = 0; i < kMaxPickups; ++i) if (_pickups[i].active) ++count;
    return count;
}

uint8_t StarshipGame::particle_active_count() const
{
    uint8_t count = 0;
    for (uint8_t i = 0; i < kMaxParticles; ++i) if (_particles[i].active) ++count;
    return count;
}

StarshipRunResult StarshipGame::result() const
{
    StarshipRunResult value;
    value.score = _score;
    value.elapsed_ms = elapsed_ms();
    value.deaths = _deaths;
    value.sectors_cleared = _sectors_cleared;
    value.mode = 0;
    return value;
}

}  // namespace starship
