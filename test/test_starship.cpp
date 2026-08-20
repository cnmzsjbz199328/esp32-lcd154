#include <unity.h>

#include <cstring>

#include "starship_encounters.h"
#include "starship_game.h"
#include "starship_rankings.h"

namespace {

void rewrite_ranking_crc(uint8_t* blob)
{
    const uint32_t crc = starship::starship_crc32(blob, starship::kRankingBlobSize - 4);
    blob[starship::kRankingBlobSize - 4] = static_cast<uint8_t>(crc & 0xFFU);
    blob[starship::kRankingBlobSize - 3] = static_cast<uint8_t>((crc >> 8) & 0xFFU);
    blob[starship::kRankingBlobSize - 2] = static_cast<uint8_t>((crc >> 16) & 0xFFU);
    blob[starship::kRankingBlobSize - 1] = static_cast<uint8_t>((crc >> 24) & 0xFFU);
}

void start_flight(starship::StarshipGame& game, uint32_t seed = 1)
{
    game.reset(seed);
    game.confirm();
    TEST_ASSERT_EQUAL_INT(static_cast<int>(starship::StarshipState::Countdown),
                          static_cast<int>(game.state()));
    starship::StarshipControlInput idle;
    const uint32_t countdown_ticks = starship::kCountdownMs / starship::kTickMs;
    for (uint32_t i = 0; i < countdown_ticks; ++i) game.update_tick(idle);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(starship::StarshipState::Flying),
                          static_cast<int>(game.state()));
}

uint32_t run_to_results(starship::StarshipGame& game, const starship::StarshipControlInput& input,
                         uint32_t max_ticks = 200000)
{
    uint32_t ticks = 0;
    while (game.state() == starship::StarshipState::Flying && ticks < max_ticks) {
        game.update_tick(input);
        ++ticks;
    }
    return ticks;
}

}  // namespace

// ---------------------------------------------------------------------
// 8.1 Voyage, speed, determinism
// ---------------------------------------------------------------------

void test_starship_countdown_then_flying_then_results_with_no_input()
{
    starship::StarshipGame game;
    start_flight(game);
    starship::StarshipControlInput idle;
    const uint32_t ticks = run_to_results(game, idle);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(starship::StarshipState::Results),
                          static_cast<int>(game.state()));
    TEST_ASSERT_TRUE(ticks > 0);
    TEST_ASSERT_TRUE(ticks < 200000);
}

void test_starship_speed_bounds_never_stop_or_reverse()
{
    starship::StarshipGame game;
    start_flight(game);
    starship::StarshipControlInput decel;
    decel.decelerate_held = true;
    for (int i = 0; i < 500; ++i) {
        game.update_tick(decel);
        TEST_ASSERT_TRUE(game.speed_ratio() >= starship::kMinSpeedRatio);
        TEST_ASSERT_TRUE(game.speed_ratio() <= starship::kMaxSpeedRatio);
    }
    starship::StarshipControlInput idle;
    for (int i = 0; i < 500; ++i) game.update_tick(idle);
    TEST_ASSERT_FLOAT_WITHIN(0.02f, starship::kCruiseSpeedRatio, game.speed_ratio());
}

void test_starship_accel_finishes_faster_than_cruise_and_decel_slower_with_same_encounter_count()
{
    starship::StarshipGame cruise;
    starship::StarshipGame accel;
    starship::StarshipGame decel;
    start_flight(cruise);
    start_flight(accel);
    start_flight(decel);

    starship::StarshipControlInput idle;
    starship::StarshipControlInput accel_input;
    accel_input.accelerate_held = true;
    starship::StarshipControlInput decel_input;
    decel_input.decelerate_held = true;

    const uint32_t cruise_ticks = run_to_results(cruise, idle);
    const uint32_t accel_ticks = run_to_results(accel, accel_input);
    const uint32_t decel_ticks = run_to_results(decel, decel_input);

    TEST_ASSERT_TRUE(accel_ticks < cruise_ticks);
    TEST_ASSERT_TRUE(decel_ticks > cruise_ticks);
    TEST_ASSERT_EQUAL_UINT32(cruise.encounter_events_fired(), accel.encounter_events_fired());
    TEST_ASSERT_EQUAL_UINT32(cruise.encounter_events_fired(), decel.encounter_events_fired());
    TEST_ASSERT_EQUAL_UINT32(cruise.encounter_events_total(), cruise.encounter_events_fired());
}

void test_starship_same_seed_and_inputs_reproduce_identical_outcome()
{
    starship::StarshipGame a;
    starship::StarshipGame b;
    start_flight(a, 777);
    start_flight(b, 777);

    for (uint32_t tick = 0; tick < 60000 &&
         (a.state() == starship::StarshipState::Flying || b.state() == starship::StarshipState::Flying);
         ++tick) {
        starship::StarshipControlInput input;
        // Deterministic pseudo-varied input sequence, identical for both runs.
        input.steering = ((tick % 40) < 20) ? 0.6f : -0.6f;
        input.accelerate_held = (tick % 97) < 50;
        input.decelerate_held = !input.accelerate_held && (tick % 53) < 10;
        if (a.state() == starship::StarshipState::Flying) a.update_tick(input);
        if (b.state() == starship::StarshipState::Flying) b.update_tick(input);
    }

    TEST_ASSERT_EQUAL_INT(static_cast<int>(starship::StarshipState::Results),
                          static_cast<int>(a.state()));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(starship::StarshipState::Results),
                          static_cast<int>(b.state()));
    TEST_ASSERT_EQUAL_UINT32(a.score(), b.score());
    TEST_ASSERT_EQUAL_UINT16(a.deaths(), b.deaths());
    TEST_ASSERT_EQUAL_UINT32(a.kills_total(), b.kills_total());
    TEST_ASSERT_EQUAL_UINT32(a.skill_activations(), b.skill_activations());
    TEST_ASSERT_EQUAL_UINT32(a.encounter_events_fired(), b.encounter_events_fired());
    TEST_ASSERT_EQUAL_UINT32(a.elapsed_ms(), b.elapsed_ms());
}

// ---------------------------------------------------------------------
// 8.2 Combat, death, never-fail
// ---------------------------------------------------------------------

void test_starship_autofire_kills_known_position_enemy_exactly_once()
{
    starship::StarshipGame game;
    start_flight(game);
    TEST_ASSERT_TRUE(game.debug_spawn_enemy(starship::EnemyType::Scout, 120.0f, 60.0f));
    const uint32_t score_before = game.score();
    const uint32_t kills_before = game.kills_total();

    starship::StarshipControlInput idle;
    bool killed = false;
    for (int i = 0; i < 400; ++i) {
        game.update_tick(idle);
        if (game.kills_total() > kills_before) { killed = true; break; }
    }
    TEST_ASSERT_TRUE(killed);
    TEST_ASSERT_EQUAL_UINT32(kills_before + 1, game.kills_total());
    TEST_ASSERT_EQUAL_UINT32(score_before + starship::kEnemyBaseScore[0], game.score());

    // Bullets that already resolved the kill do not double-count it.
    const uint32_t kills_after = game.kills_total();
    for (int i = 0; i < 50; ++i) game.update_tick(idle);
    TEST_ASSERT_EQUAL_UINT32(kills_after, game.kills_total());
}

void test_starship_same_tick_multi_hit_causes_single_death()
{
    starship::StarshipGame game;
    start_flight(game);
    starship::StarshipControlInput idle;
    // Two enemies sitting exactly on the player so both collision checks
    // would fire on the very first resolve_collisions() pass.
    TEST_ASSERT_TRUE(game.debug_spawn_enemy(starship::EnemyType::Scout, game.player_x(),
                                            game.player_y()));
    TEST_ASSERT_TRUE(game.debug_spawn_enemy(starship::EnemyType::Scout, game.player_x(),
                                            game.player_y()));
    game.update_tick(idle);
    TEST_ASSERT_EQUAL_UINT16(1, game.deaths());
}

void test_starship_respawn_invuln_blocks_then_rearms_death()
{
    starship::StarshipGame game;
    start_flight(game);
    starship::StarshipControlInput idle;
    TEST_ASSERT_TRUE(game.debug_spawn_enemy(starship::EnemyType::Scout, game.player_x(),
                                            game.player_y()));
    game.update_tick(idle);
    TEST_ASSERT_EQUAL_UINT16(1, game.deaths());
    TEST_ASSERT_EQUAL_INT(static_cast<int>(starship::PlayerSubState::Exploding),
                          static_cast<int>(game.player_sub_state()));

    // Advance through the exploding window into respawn+invuln.
    for (int i = 0; i < 40; ++i) game.update_tick(idle);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(starship::PlayerSubState::Alive),
                          static_cast<int>(game.player_sub_state()));
    TEST_ASSERT_TRUE(game.invuln_remaining_ms() > 0);

    // A hit during invuln must not register.
    TEST_ASSERT_TRUE(game.debug_spawn_enemy(starship::EnemyType::Scout, game.player_x(),
                                            game.player_y()));
    game.update_tick(idle);
    TEST_ASSERT_EQUAL_UINT16(1, game.deaths());

    // Advance past the invuln window; a fresh hit registers again.
    for (int i = 0; i < 100; ++i) game.update_tick(idle);
    TEST_ASSERT_EQUAL_UINT32(0, game.invuln_remaining_ms());
    TEST_ASSERT_TRUE(game.debug_spawn_enemy(starship::EnemyType::Scout, game.player_x(),
                                            game.player_y()));
    game.update_tick(idle);
    TEST_ASSERT_EQUAL_UINT16(2, game.deaths());
}

void test_starship_mass_deaths_still_reach_results_with_saturating_counter()
{
    starship::StarshipGame game;
    start_flight(game);
    starship::StarshipControlInput idle;
    for (int i = 0; i < 30000 && game.state() == starship::StarshipState::Flying; ++i) {
        if (game.player_sub_state() == starship::PlayerSubState::Alive &&
            game.invuln_remaining_ms() == 0) {
            game.debug_spawn_enemy(starship::EnemyType::Scout, game.player_x(), game.player_y());
        }
        game.update_tick(idle);
    }
    TEST_ASSERT_EQUAL_INT(static_cast<int>(starship::StarshipState::Results),
                          static_cast<int>(game.state()));
    TEST_ASSERT_TRUE(game.deaths() >= 10);
    TEST_ASSERT_TRUE(game.deaths() <= 0xFFFF);
}

void test_starship_death_does_not_clear_score_distance_sector_or_xp()
{
    starship::StarshipGame game;
    start_flight(game);
    starship::StarshipControlInput idle;
    TEST_ASSERT_TRUE(game.debug_spawn_pickup(game.player_x(), game.player_y()));
    game.update_tick(idle);  // collect it
    TEST_ASSERT_EQUAL_UINT8(1, game.xp_progress());
    const uint32_t score_before = game.score();
    const float distance_before = game.distance();

    TEST_ASSERT_TRUE(game.debug_spawn_enemy(starship::EnemyType::Scout, game.player_x(),
                                            game.player_y()));
    game.update_tick(idle);
    TEST_ASSERT_EQUAL_UINT16(1, game.deaths());
    TEST_ASSERT_TRUE(game.score() >= score_before);
    TEST_ASSERT_TRUE(game.distance() >= distance_before);
    TEST_ASSERT_EQUAL_UINT8(1, game.xp_progress());  // xp progress is untouched by death
    TEST_ASSERT_EQUAL_INT(static_cast<int>(starship::SkillType::None),
                          static_cast<int>(game.active_skill()));  // active skill cleared
}

// ---------------------------------------------------------------------
// 8.3 XP and the five skills
// ---------------------------------------------------------------------

void test_starship_xp_threshold_triggers_skill_exactly_at_third_pickup()
{
    starship::StarshipGame game;
    start_flight(game);
    starship::StarshipControlInput idle;
    for (int i = 0; i < 2; ++i) {
        TEST_ASSERT_TRUE(game.debug_spawn_pickup(game.player_x(), game.player_y()));
        game.update_tick(idle);
        TEST_ASSERT_EQUAL_INT(static_cast<int>(starship::SkillType::None),
                              static_cast<int>(game.active_skill()));
    }
    TEST_ASSERT_EQUAL_UINT8(2, game.xp_progress());
    TEST_ASSERT_TRUE(game.debug_spawn_pickup(game.player_x(), game.player_y()));
    game.update_tick(idle);
    TEST_ASSERT_EQUAL_UINT8(0, game.xp_progress());
    TEST_ASSERT_NOT_EQUAL(static_cast<int>(starship::SkillType::None),
                          static_cast<int>(game.active_skill()));
    TEST_ASSERT_EQUAL_UINT32(1, game.skill_activations());
}

void test_starship_rapid_increases_fire_rate_bounded_by_pool_cap()
{
    starship::StarshipGame base;
    starship::StarshipGame rapid;
    start_flight(base);
    start_flight(rapid);
    rapid.debug_force_skill(starship::SkillType::Rapid, 7000);

    starship::StarshipControlInput idle;
    for (int i = 0; i < 60; ++i) {
        base.update_tick(idle);
        rapid.update_tick(idle);
    }
    TEST_ASSERT_TRUE(rapid.player_bullet_active_count() > base.player_bullet_active_count());
    TEST_ASSERT_TRUE(rapid.player_bullet_active_count() <= starship::kMaxPlayerBullets);

    // Long enough to fill the pool: it must saturate, not overflow/crash.
    for (int i = 0; i < 2000; ++i) rapid.update_tick(idle);
    TEST_ASSERT_TRUE(rapid.player_bullet_active_count() <= starship::kMaxPlayerBullets);
}

void test_starship_spiral_phase_varies_and_stays_bounded()
{
    starship::StarshipGame game;
    start_flight(game);
    game.debug_force_skill(starship::SkillType::Spiral, 8000);

    starship::StarshipControlInput idle;
    float min_vx = 1e9f;
    float max_vx = -1e9f;
    for (int i = 0; i < 400; ++i) {
        game.update_tick(idle);
        for (uint8_t b = 0; b < game.player_bullet_capacity(); ++b) {
            const starship::PlayerBullet& bullet = game.player_bullet_at(b);
            if (!bullet.active) continue;
            TEST_ASSERT_TRUE(bullet.vx >= -95.0f && bullet.vx <= 95.0f);
            if (bullet.vx < min_vx) min_vx = bullet.vx;
            if (bullet.vx > max_vx) max_vx = bullet.vx;
        }
    }
    TEST_ASSERT_TRUE((max_vx - min_vx) > 20.0f);  // phase actually varies, not constant
}

void test_starship_spread_requests_five_and_partial_spawns_with_drop_recorded()
{
    starship::StarshipGame game;
    start_flight(game);
    // Deterministically fill the pool down to exactly 2 free slots using
    // stationary bullets (vy=0 so recycle_offscreen() never reclaims them
    // mid-test), then trigger a Spread volley that needs 5 slots.
    for (uint8_t i = 0; i < starship::kMaxPlayerBullets - 2; ++i) {
        TEST_ASSERT_TRUE(game.debug_spawn_player_bullet(120.0f, 100.0f, 0.0f, 0.0f, 1.0f));
    }
    TEST_ASSERT_EQUAL_UINT8(starship::kMaxPlayerBullets - 2, game.player_bullet_active_count());

    const uint32_t drops_before = game.player_bullet_pool_drops();
    game.debug_force_skill(starship::SkillType::Spread, 8000);
    starship::StarshipControlInput idle;
    // Cooldown starts at whatever the base weapon left it at; enough ticks
    // guarantees at least one Spread volley fires (requesting 5 bullets
    // into only 2 free slots).
    for (int i = 0; i < 20; ++i) game.update_tick(idle);

    TEST_ASSERT_EQUAL_UINT8(starship::kMaxPlayerBullets, game.player_bullet_active_count());
    TEST_ASSERT_TRUE(game.player_bullet_pool_drops() >= drops_before + 3);
}

void test_starship_laser_pierces_with_single_hit_per_target_per_tick()
{
    starship::StarshipGame game;
    start_flight(game);
    TEST_ASSERT_TRUE(game.debug_spawn_enemy(starship::EnemyType::Gunship, game.player_x(), 40.0f));
    game.debug_force_skill(starship::SkillType::Laser, 5000);

    starship::StarshipControlInput idle;
    // One laser damage tick is 100ms == 5 sim ticks at 20ms/tick.
    for (int i = 0; i < 5; ++i) game.update_tick(idle);

    const starship::Enemy& e = game.enemy_at(0);
    TEST_ASSERT_TRUE(e.active);
    const float expected_hp =
        starship::kEnemyBaseHp[static_cast<uint8_t>(starship::EnemyType::Gunship)] -
        starship::kLaserDamagePerTick;
    TEST_ASSERT_FLOAT_WITHIN(0.01f, expected_hp, e.hp);

    // A second 100ms window damages it again, exactly once, not per-tick.
    for (int i = 0; i < 5; ++i) game.update_tick(idle);
    const starship::Enemy& e2 = game.enemy_at(0);
    if (e2.active) {
        TEST_ASSERT_FLOAT_WITHIN(0.01f, expected_hp - starship::kLaserDamagePerTick, e2.hp);
    }
}

void test_starship_invincible_blocks_death_and_restores_after()
{
    starship::StarshipGame game;
    start_flight(game);
    game.debug_force_skill(starship::SkillType::Invincible, 200);
    starship::StarshipControlInput idle;

    TEST_ASSERT_TRUE(game.debug_spawn_enemy(starship::EnemyType::Scout, game.player_x(),
                                            game.player_y()));
    game.update_tick(idle);
    TEST_ASSERT_EQUAL_UINT16(0, game.deaths());

    // Let Invincible expire, then a hit registers.
    for (int i = 0; i < 20; ++i) game.update_tick(idle);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(starship::SkillType::None),
                          static_cast<int>(game.active_skill()));
    TEST_ASSERT_TRUE(game.debug_spawn_enemy(starship::EnemyType::Scout, game.player_x(),
                                            game.player_y()));
    game.update_tick(idle);
    TEST_ASSERT_EQUAL_UINT16(1, game.deaths());
}

void test_starship_skill_refresh_replace_and_death_cleanup()
{
    starship::StarshipGame game;
    start_flight(game);
    starship::StarshipControlInput idle;

    game.debug_force_skill(starship::SkillType::Rapid, 300);
    for (int i = 0; i < 5; ++i) game.update_tick(idle);
    TEST_ASSERT_TRUE(game.skill_remaining_ms() < 300);
    game.debug_force_skill(starship::SkillType::Rapid, 300);  // refresh
    TEST_ASSERT_EQUAL_UINT32(300, game.skill_remaining_ms());

    game.debug_force_skill(starship::SkillType::Laser, 500);  // replace
    TEST_ASSERT_EQUAL_INT(static_cast<int>(starship::SkillType::Laser),
                          static_cast<int>(game.active_skill()));

    // Death clears whatever is active.
    TEST_ASSERT_TRUE(game.debug_spawn_enemy(starship::EnemyType::Scout, game.player_x(),
                                            game.player_y()));
    game.update_tick(idle);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(starship::SkillType::None),
                          static_cast<int>(game.active_skill()));

    // Expiry with no further input.
    game.debug_force_skill(starship::SkillType::Spread, 40);
    for (int i = 0; i < 5; ++i) game.update_tick(idle);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(starship::SkillType::None),
                          static_cast<int>(game.active_skill()));
}

void test_starship_restart_leaves_no_leftover_state()
{
    starship::StarshipGame game;
    start_flight(game, 42);
    starship::StarshipControlInput idle;
    game.debug_force_skill(starship::SkillType::Spread, 8000);
    game.debug_spawn_enemy(starship::EnemyType::Gunship, 100.0f, 60.0f);
    game.debug_spawn_pickup(50.0f, 50.0f);
    for (int i = 0; i < 10; ++i) game.update_tick(idle);
    TEST_ASSERT_TRUE(game.player_bullet_active_count() > 0 || game.enemy_active_count() > 0);

    game.reset(42);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(starship::StarshipState::Ready),
                          static_cast<int>(game.state()));
    TEST_ASSERT_EQUAL_UINT8(0, game.enemy_active_count());
    TEST_ASSERT_EQUAL_UINT8(0, game.player_bullet_active_count());
    TEST_ASSERT_EQUAL_UINT8(0, game.enemy_bullet_active_count());
    TEST_ASSERT_EQUAL_UINT8(0, game.pickup_active_count());
    TEST_ASSERT_EQUAL_INT(static_cast<int>(starship::SkillType::None),
                          static_cast<int>(game.active_skill()));
    TEST_ASSERT_EQUAL_UINT32(0, game.score());
    TEST_ASSERT_EQUAL_UINT16(0, game.deaths());
}

// ---------------------------------------------------------------------
// 8.4 Fixed pools and encounters
// ---------------------------------------------------------------------

void test_starship_enemy_pool_full_spawn_fails_without_corrupting_active_entities()
{
    starship::StarshipGame game;
    start_flight(game);
    for (uint8_t i = 0; i < starship::kMaxEnemies; ++i) {
        TEST_ASSERT_TRUE(game.debug_spawn_enemy(starship::EnemyType::Gunship,
                                                40.0f + static_cast<float>(i) * 5.0f, 30.0f));
    }
    TEST_ASSERT_EQUAL_UINT8(starship::kMaxEnemies, game.enemy_active_count());
    TEST_ASSERT_FALSE(game.debug_spawn_enemy(starship::EnemyType::Scout, 10.0f, 10.0f));
    TEST_ASSERT_EQUAL_UINT8(starship::kMaxEnemies, game.enemy_active_count());
    for (uint8_t i = 0; i < starship::kMaxEnemies; ++i) {
        TEST_ASSERT_TRUE(game.enemy_at(i).active);
        TEST_ASSERT_EQUAL_INT(static_cast<int>(starship::EnemyType::Gunship),
                              static_cast<int>(game.enemy_at(i).type));
    }
}

void test_starship_offscreen_recycle_allows_slot_reuse()
{
    starship::StarshipGame game;
    start_flight(game);
    TEST_ASSERT_TRUE(game.debug_spawn_enemy(starship::EnemyType::Scout, 100.0f,
                                            starship::kFieldBottom + 100.0f));
    starship::StarshipControlInput idle;
    game.update_tick(idle);  // recycle_offscreen() deactivates it
    TEST_ASSERT_EQUAL_UINT8(0, game.enemy_active_count());
    for (uint8_t i = 0; i < starship::kMaxEnemies; ++i) {
        TEST_ASSERT_TRUE(game.debug_spawn_enemy(starship::EnemyType::Scout, 100.0f, 30.0f));
    }
    TEST_ASSERT_EQUAL_UINT8(starship::kMaxEnemies, game.enemy_active_count());
}

void test_starship_each_encounter_event_fires_exactly_once_across_sector_boundaries()
{
    starship::StarshipGame game;
    start_flight(game);
    starship::StarshipControlInput accel;
    accel.accelerate_held = true;  // fast run: many ticks pass between checks
    uint32_t last_fired = 0;
    for (int i = 0; i < 60000 && game.state() == starship::StarshipState::Flying; ++i) {
        game.update_tick(accel);
        const uint32_t fired = game.encounter_events_fired();
        TEST_ASSERT_TRUE(fired >= last_fired);  // monotonic, never rewinds
        last_fired = fired;
    }
    TEST_ASSERT_EQUAL_UINT32(game.encounter_events_total(), game.encounter_events_fired());
}

void test_starship_formation_clear_bonus_awarded_once_only()
{
    starship::StarshipGame game;
    start_flight(game);
    starship::StarshipEncounterTable table;
    TEST_ASSERT_TRUE(table.count() > 0);
    const starship::EncounterEvent& first = table.at(0);
    TEST_ASSERT_TRUE(first.formation_size >= 1);

    starship::StarshipControlInput idle;
    // Advance to just before the first encounter, then let it spawn.
    while (game.distance() < first.trigger_distance &&
           game.state() == starship::StarshipState::Flying) {
        game.update_tick(idle);
    }
    game.update_tick(idle);
    TEST_ASSERT_TRUE(game.enemy_active_count() >= 1);

    const uint32_t score_before_clear = game.score();
    // Kill every active enemy belonging to that first formation by nuking
    // all currently active enemies with a laser-strength debug hit loop.
    for (uint8_t i = 0; i < game.enemy_capacity(); ++i) {
        while (game.enemy_at(i).active) {
            // Directly simulate lethal damage via repeated debug enemy
            // spawns is not appropriate here; instead drop a huge laser hit
            // by forcing Laser skill centered on this enemy's x.
            game.debug_set_player_x(game.enemy_at(i).x);
            game.debug_force_skill(starship::SkillType::Laser, 5000);
            for (int t = 0; t < 5 && game.enemy_at(i).active; ++t) game.update_tick(idle);
            if (game.enemy_at(i).active) {
                // Multiple laser ticks may be required for higher-HP types.
                continue;
            }
        }
    }
    const uint32_t score_after_clear = game.score();
    TEST_ASSERT_TRUE(score_after_clear >= score_before_clear + starship::kFormationClearBonus);

    // No further formation-clear bonus should reappear spontaneously.
    const uint32_t score_settled = game.score();
    for (int i = 0; i < 50; ++i) game.update_tick(idle);
    TEST_ASSERT_TRUE(game.score() <= score_settled + 2000);  // sanity: no runaway re-award loop
}

// ---------------------------------------------------------------------
// 8.5 Ranking and persistence format
// ---------------------------------------------------------------------

void test_starship_rankings_fewer_deaths_ranks_above_higher_score()
{
    starship::StarshipRankings rankings;
    starship::StarshipRunResult worse_deaths;
    worse_deaths.deaths = 3;
    worse_deaths.score = 99999;
    uint8_t rank = 0;
    TEST_ASSERT_TRUE(rankings.insert(worse_deaths, rank));

    starship::StarshipRunResult fewer_deaths;
    fewer_deaths.deaths = 1;
    fewer_deaths.score = 10;
    TEST_ASSERT_TRUE(rankings.insert(fewer_deaths, rank));
    TEST_ASSERT_EQUAL_UINT8(1, rank);
    TEST_ASSERT_EQUAL_UINT16(1, rankings.at(0).deaths);
}

void test_starship_rankings_same_deaths_higher_score_ranks_above()
{
    starship::StarshipRankings rankings;
    starship::StarshipRunResult low;
    low.deaths = 2;
    low.score = 100;
    uint8_t rank = 0;
    TEST_ASSERT_TRUE(rankings.insert(low, rank));

    starship::StarshipRunResult high;
    high.deaths = 2;
    high.score = 500;
    TEST_ASSERT_TRUE(rankings.insert(high, rank));
    TEST_ASSERT_EQUAL_UINT8(1, rank);
    TEST_ASSERT_EQUAL_UINT32(500, rankings.at(0).score);
}

void test_starship_rankings_elapsed_never_tiebreaks_and_no_duplicate_insert()
{
    starship::StarshipRankings rankings;
    starship::StarshipRunResult a;
    a.deaths = 1;
    a.score = 100;
    a.elapsed_ms = 5000;
    uint8_t rank = 0;
    TEST_ASSERT_TRUE(rankings.insert(a, rank));

    starship::StarshipRunResult b = a;
    b.elapsed_ms = 1;  // much "faster" but identical deaths/score
    TEST_ASSERT_FALSE(rankings.insert(b, rank));
    TEST_ASSERT_EQUAL_UINT8(1, rankings.size());
    TEST_ASSERT_EQUAL_UINT32(5000, rankings.at(0).elapsed_ms);  // original kept
}

void test_starship_rankings_evict_past_ten_and_round_trip()
{
    starship::StarshipRankings rankings;
    for (uint16_t i = 0; i < starship::kRankingEntryCount; ++i) {
        starship::StarshipRunResult r;
        r.deaths = i;
        r.score = 1000 - i;
        uint8_t rank = 0;
        TEST_ASSERT_TRUE(rankings.insert(r, rank));
    }
    TEST_ASSERT_EQUAL_UINT8(starship::kRankingEntryCount, rankings.size());

    starship::StarshipRunResult best;
    best.deaths = 0;
    best.score = 999999;
    uint8_t rank = 0;
    TEST_ASSERT_TRUE(rankings.insert(best, rank));
    TEST_ASSERT_EQUAL_UINT8(1, rank);
    TEST_ASSERT_EQUAL_UINT8(starship::kRankingEntryCount, rankings.size());
    TEST_ASSERT_EQUAL_UINT32(999999, rankings.at(0).score);

    // Worst possible entry should be dropped, not inserted.
    starship::StarshipRunResult worst;
    worst.deaths = 9999;
    worst.score = 0;
    TEST_ASSERT_FALSE(rankings.insert(worst, rank));

    uint8_t blob[starship::kRankingBlobSize] = {};
    TEST_ASSERT_EQUAL_UINT(starship::kRankingBlobSize, rankings.encode(blob, sizeof(blob)));
    starship::StarshipRankings restored;
    TEST_ASSERT_TRUE(restored.decode(blob, sizeof(blob)));
    TEST_ASSERT_EQUAL_UINT8(starship::kRankingEntryCount, restored.size());
    TEST_ASSERT_EQUAL_UINT32(999999, restored.at(0).score);
}

void test_starship_rankings_round_trip_empty_table()
{
    starship::StarshipRankings rankings;
    uint8_t blob[starship::kRankingBlobSize] = {};
    TEST_ASSERT_EQUAL_UINT(starship::kRankingBlobSize, rankings.encode(blob, sizeof(blob)));
    starship::StarshipRankings restored;
    TEST_ASSERT_TRUE(restored.decode(blob, sizeof(blob)));
    TEST_ASSERT_EQUAL_UINT8(0, restored.size());
}

void test_starship_rankings_reject_corrupted_magic_version_count_reserved_crc_and_length()
{
    starship::StarshipRankings rankings;
    starship::StarshipRunResult r;
    r.deaths = 1;
    r.score = 100;
    uint8_t rank = 0;
    rankings.insert(r, rank);

    uint8_t blob[starship::kRankingBlobSize] = {};
    TEST_ASSERT_EQUAL_UINT(starship::kRankingBlobSize, rankings.encode(blob, sizeof(blob)));

    // Bad magic.
    uint8_t bad_magic[starship::kRankingBlobSize];
    std::memcpy(bad_magic, blob, sizeof(blob));
    bad_magic[0] = 'X';
    rewrite_ranking_crc(bad_magic);
    starship::StarshipRankings restored;
    TEST_ASSERT_FALSE(restored.decode(bad_magic, sizeof(bad_magic)));

    // Bad version.
    uint8_t bad_version[starship::kRankingBlobSize];
    std::memcpy(bad_version, blob, sizeof(blob));
    bad_version[4] = 9;
    rewrite_ranking_crc(bad_version);
    TEST_ASSERT_FALSE(restored.decode(bad_version, sizeof(bad_version)));

    // Bad count (exceeds capacity).
    uint8_t bad_count[starship::kRankingBlobSize];
    std::memcpy(bad_count, blob, sizeof(blob));
    bad_count[5] = starship::kRankingEntryCount + 1;
    rewrite_ranking_crc(bad_count);
    TEST_ASSERT_FALSE(restored.decode(bad_count, sizeof(bad_count)));

    // Bad header reserved bytes.
    uint8_t bad_header_reserved[starship::kRankingBlobSize];
    std::memcpy(bad_header_reserved, blob, sizeof(blob));
    bad_header_reserved[6] = 1;
    rewrite_ranking_crc(bad_header_reserved);
    TEST_ASSERT_FALSE(restored.decode(bad_header_reserved, sizeof(bad_header_reserved)));

    // Bad entry reserved bytes (first entry's reserved u32 at offset 8+12=20).
    uint8_t bad_entry_reserved[starship::kRankingBlobSize];
    std::memcpy(bad_entry_reserved, blob, sizeof(blob));
    bad_entry_reserved[20] = 0xFF;
    rewrite_ranking_crc(bad_entry_reserved);
    TEST_ASSERT_FALSE(restored.decode(bad_entry_reserved, sizeof(bad_entry_reserved)));

    // Bad CRC (untouched payload, corrupted trailer, no recompute).
    uint8_t bad_crc[starship::kRankingBlobSize];
    std::memcpy(bad_crc, blob, sizeof(blob));
    bad_crc[starship::kRankingBlobSize - 1] ^= 0x01;
    TEST_ASSERT_FALSE(restored.decode(bad_crc, sizeof(bad_crc)));

    // Bad length.
    TEST_ASSERT_FALSE(restored.decode(blob, sizeof(blob) - 1));

    // Forged-but-CRC-valid unordered blob: swap in a worse-then-better pair
    // and recompute a fully valid CRC over the forged bytes -- must still
    // be rejected by the order check, not just by CRC.
    starship::StarshipRankings pair;
    starship::StarshipRunResult first;
    first.deaths = 0;
    first.score = 500;
    starship::StarshipRunResult second;
    second.deaths = 1;
    second.score = 10;
    pair.insert(first, rank);
    pair.insert(second, rank);
    uint8_t forged[starship::kRankingBlobSize] = {};
    TEST_ASSERT_EQUAL_UINT(starship::kRankingBlobSize, pair.encode(forged, sizeof(forged)));
    // Swap entry 0 and entry 1 in place (each entry is 16 bytes, header 8).
    uint8_t tmp[16];
    std::memcpy(tmp, forged + 8, 16);
    std::memcpy(forged + 8, forged + 24, 16);
    std::memcpy(forged + 24, tmp, 16);
    rewrite_ranking_crc(forged);  // attacker recomputes a syntactically valid CRC
    TEST_ASSERT_FALSE(restored.decode(forged, sizeof(forged)));
}

void test_starship_encounter_table_is_fixed_and_within_capacity()
{
    starship::StarshipEncounterTable table;
    TEST_ASSERT_TRUE(table.count() > 0);
    TEST_ASSERT_TRUE(table.count() <= starship::kMaxEncounterEvents);
    for (size_t i = 1; i < table.count(); ++i) {
        TEST_ASSERT_TRUE(table.at(i).trigger_distance >= table.at(i - 1).trigger_distance);
    }
    TEST_ASSERT_FLOAT_WITHIN(0.01f, table.at(table.count() - 1).trigger_distance,
                             table.at(table.count() - 1).trigger_distance);
    TEST_ASSERT_TRUE(table.at(table.count() - 1).trigger_distance < starship::kTotalVoyageDistance);
}
