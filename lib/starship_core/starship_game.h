#pragma once

#include <stdint.h>

#include "starship_encounters.h"
#include "starship_rankings.h"
#include "starship_types.h"

namespace starship {

// Core simulation for the Starship vertical scroller. Platform-agnostic
// (no Arduino/board/BLE deps) and driven entirely by a fixed-step
// update_tick() -- no wall-clock time anywhere inside the core. Renderer
// and app layers only read through the const accessors below; they never
// touch the internal fixed arrays directly.
class StarshipGame {
public:
    StarshipGame();

    // Full reset to a fresh Ready run. seed drives only the skill-selection
    // RNG (0 is coerced to 1 so xorshift32 never sticks at zero); the
    // encounter/spawn table itself is always the same regardless of seed.
    void reset(uint32_t seed);

    // Ready -> Countdown, or Results -> Countdown (restarts a fresh run
    // reusing the seed passed to the last reset()). No-op otherwise.
    void confirm();

    // Advances the simulation by exactly one kTickMs step. No-op while
    // Ready or Results (frozen). Catch-up looping (running this multiple
    // times per frame, capped at kMaxCatchupTicksPerStep) is an app-layer
    // accumulator concern, not this function's.
    void update_tick(const StarshipControlInput& input);

    // ---- test-support hooks -------------------------------------------
    // Not used by normal gameplay; they let native tests drive deterministic
    // scenarios (a known enemy at a known position, a forced skill, etc.)
    // without needing to fight the RNG/encounter timing. Harmless to call
    // from a debug overlay too, but production app code should not depend
    // on these for gameplay logic.
    bool debug_spawn_enemy(EnemyType type, float x, float y);
    bool debug_spawn_pickup(float x, float y);
    bool debug_spawn_player_bullet(float x, float y, float vx, float vy, float damage);
    void debug_force_skill(SkillType type, uint32_t remaining_ms);
    void debug_set_player_x(float x);

    // ---- read-only query API (plan section 5.4) ------------------------
    StarshipState state() const { return _state; }
    uint32_t score() const { return _score; }
    uint16_t deaths() const { return _deaths; }
    uint32_t elapsed_ms() const { return _tick_count * kTickMs; }
    float distance() const { return _distance; }
    uint8_t sectors_cleared() const { return _sectors_cleared; }
    uint8_t current_sector_index() const {
        return _sectors_cleared < kSectorCount ? _sectors_cleared : static_cast<uint8_t>(kSectorCount - 1);
    }
    float speed_ratio() const { return _speed_ratio; }

    PlayerSubState player_sub_state() const { return _player_sub_state; }
    float player_x() const { return _player_x; }
    float player_y() const { return kPlayerSpawnY; }
    uint32_t invuln_remaining_ms() const { return _invuln_remaining_ms; }
    bool player_vulnerable() const {
        return _player_sub_state == PlayerSubState::Alive && _invuln_remaining_ms == 0 &&
               _skill_type != SkillType::Invincible;
    }
    SkillType active_skill() const { return _skill_type; }
    uint32_t skill_remaining_ms() const { return _skill_remaining_ms; }
    uint8_t xp_progress() const { return _xp_progress; }

    uint8_t enemy_capacity() const { return kMaxEnemies; }
    const Enemy& enemy_at(uint8_t index) const { return _enemies[index % kMaxEnemies]; }
    uint8_t enemy_active_count() const;

    uint8_t player_bullet_capacity() const { return kMaxPlayerBullets; }
    const PlayerBullet& player_bullet_at(uint8_t index) const {
        return _player_bullets[index % kMaxPlayerBullets];
    }
    uint8_t player_bullet_active_count() const;

    uint8_t enemy_bullet_capacity() const { return kMaxEnemyBullets; }
    const EnemyBullet& enemy_bullet_at(uint8_t index) const {
        return _enemy_bullets[index % kMaxEnemyBullets];
    }
    uint8_t enemy_bullet_active_count() const;

    uint8_t pickup_capacity() const { return kMaxPickups; }
    const Pickup& pickup_at(uint8_t index) const { return _pickups[index % kMaxPickups]; }
    uint8_t pickup_active_count() const;

    uint8_t particle_capacity() const { return kMaxParticles; }
    const ParticleEvent& particle_at(uint8_t index) const {
        return _particles[index % kMaxParticles];
    }
    uint8_t particle_active_count() const;

    bool laser_active() const { return _skill_type == SkillType::Laser; }
    float laser_x() const { return _player_x; }

    uint32_t kills_total() const { return _kills_total; }
    uint32_t skill_activations() const { return _skill_activations; }
    uint32_t sector_transitions() const { return _sector_transitions; }
    uint32_t enemy_pool_drops() const { return _enemy_pool_drops; }
    uint32_t player_bullet_pool_drops() const { return _player_bullet_pool_drops; }
    uint32_t enemy_bullet_pool_drops() const { return _enemy_bullet_pool_drops; }
    uint32_t pickup_pool_drops() const { return _pickup_pool_drops; }
    uint32_t particle_pool_drops() const { return _particle_pool_drops; }
    uint32_t encounter_events_fired() const { return static_cast<uint32_t>(_next_encounter_index); }
    size_t encounter_events_total() const { return _encounters.count(); }

    StarshipRunResult result() const;

private:
    struct FormationTrack {
        uint8_t total;
        uint8_t killed;
        bool awarded;
        FormationTrack() : total(0), killed(0), awarded(false) {}
    };

    StarshipEncounterTable _encounters;

    StarshipState _state;
    uint32_t _seed;
    uint32_t _rng_state;
    uint32_t _tick_count;
    uint32_t _countdown_ticks_remaining;

    float _distance;
    uint8_t _sectors_cleared;
    uint32_t _sector_enemy_spawned;
    uint32_t _sector_enemy_killed;
    bool _finished;

    float _speed_ratio;
    float _player_x;
    PlayerSubState _player_sub_state;
    uint32_t _explode_remaining_ms;
    uint32_t _invuln_remaining_ms;

    SkillType _skill_type;
    uint32_t _skill_remaining_ms;
    uint8_t _skill_phase_index;
    uint32_t _laser_tick_accum_ms;
    uint32_t _player_fire_cooldown_ms;

    uint8_t _xp_progress;

    uint32_t _score;
    uint16_t _deaths;

    size_t _next_encounter_index;
    FormationTrack _formations[kMaxEncounterEvents];

    uint32_t _kills_total;
    uint32_t _skill_activations;
    uint32_t _sector_transitions;
    uint32_t _enemy_pool_drops;
    uint32_t _player_bullet_pool_drops;
    uint32_t _enemy_bullet_pool_drops;
    uint32_t _pickup_pool_drops;
    uint32_t _particle_pool_drops;

    Enemy _enemies[kMaxEnemies];
    PlayerBullet _player_bullets[kMaxPlayerBullets];
    EnemyBullet _enemy_bullets[kMaxEnemyBullets];
    Pickup _pickups[kMaxPickups];
    ParticleEvent _particles[kMaxParticles];

    void simulate_flying_tick(const StarshipControlInput& input);
    void update_speed_and_steering(const StarshipControlInput& input, float dt);
    void spawn_due_encounters();
    void spawn_formation(const EncounterEvent& event, uint16_t formation_id);
    bool spawn_enemy(EnemyType type, float x, float y, uint16_t formation_id, bool formation_last);
    void move_enemies(float dt);
    void update_enemy_firing(float dt);
    bool spawn_enemy_bullet(float x, float y, float vx, float vy);
    void update_player_firing(float dt);
    void fire_player_weapon();
    bool spawn_player_bullet(float x, float y, float vx, float vy, float damage);
    void update_laser(float dt);
    void resolve_collisions();
    void damage_enemy(uint8_t index, float damage);
    void kill_enemy(uint8_t index);
    bool spawn_pickup(float x, float y);
    bool spawn_particle(float x, float y, uint8_t kind);
    void resolve_pickups();
    void trigger_player_hit();
    void update_skill_timer();
    void update_respawn();
    void recycle_offscreen();
    void update_sector_progress();
    void activate_random_skill();
    void clear_all_pools();
};

}  // namespace starship
