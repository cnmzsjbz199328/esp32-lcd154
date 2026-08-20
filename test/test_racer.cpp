#include <unity.h>

#include <cstring>

#include "racer_game.h"
#include "racer_rankings.h"
#include "racer_track.h"

void rewrite_ranking_crc(uint8_t* blob)
{
    const uint32_t crc = racer::racer_crc32(blob, racer::kRankingBlobSize - 4);
    blob[racer::kRankingBlobSize - 4] = static_cast<uint8_t>(crc & 0xFFU);
    blob[racer::kRankingBlobSize - 3] = static_cast<uint8_t>((crc >> 8) & 0xFFU);
    blob[racer::kRankingBlobSize - 2] = static_cast<uint8_t>((crc >> 16) & 0xFFU);
    blob[racer::kRankingBlobSize - 1] = static_cast<uint8_t>((crc >> 24) & 0xFFU);
}

void start_race(racer::RacerGame& game)
{
    game.reset(0);
    game.confirm(0);
    game.update(2500, racer::RacerControlInput());
    TEST_ASSERT_EQUAL_INT(static_cast<int>(racer::RacerState::Racing),
                          static_cast<int>(game.state()));
}

void test_track_is_fixed_and_wraps_distances()
{
    racer::RacerTrack track;
    TEST_ASSERT_EQUAL_UINT(290, track.size());
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 5800.0f, track.length());
    TEST_ASSERT_EQUAL_FLOAT(track.segment_at_distance(-1.0f).curve,
                            track.segment_at_distance(track.length() - 1.0f).curve);
    TEST_ASSERT_EQUAL_FLOAT(track.segment_at_distance(track.length() + 22.0f).y,
                            track.segment_at_distance(22.0f).y);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 15.0f, track.forward_distance(5795.0f, 10.0f));
    TEST_ASSERT_EQUAL_UINT(64, track.map_point_count());
}

void test_game_counts_laps_and_freezes_after_finish()
{
    racer::RacerGame game;
    start_race(game);

    // Full pitch keeps the run fast enough to exercise multi-lap wrap logic.
    racer::RacerControlInput input;
    input.pitch = 1.0f;
    uint32_t now = 2500;
    for (int i = 0; i < 10000 && game.state() == racer::RacerState::Racing; ++i) {
        now += 100;
        game.update(now, input);
    }
    TEST_ASSERT_EQUAL_INT(static_cast<int>(racer::RacerState::Finished),
                          static_cast<int>(game.state()));
    TEST_ASSERT_EQUAL_UINT(3, game.completed_laps());
    const uint32_t frozen_time = game.total_time_ms();
    now += 5000;
    game.update(now, input);
    TEST_ASSERT_EQUAL_UINT(frozen_time, game.total_time_ms());
}

void test_game_offroad_penalty_and_collision_cooldown_are_bounded()
{
    racer::RacerGame game;
    start_race(game);
    racer::RacerControlInput input;
    input.pitch = 1.0f;
    input.steering = 1.0f;
    uint32_t now = 2500;
    for (int i = 0; i < 50; ++i) {
        now += 100;
        game.update(now, input);
    }
    TEST_ASSERT_TRUE(game.player_x() <= racer::kPlayerHalfWidth);
    TEST_ASSERT_TRUE(game.player_x() >= -racer::kPlayerHalfWidth);
    TEST_ASSERT_TRUE(game.score() >= 0U);
    TEST_ASSERT_TRUE(game.collision_cooldown() >= 0.0f);
}

void test_game_offroad_penalty_changes_speed_and_score()
{
    racer::RacerGame straight;
    racer::RacerGame offroad;
    start_race(straight);
    start_race(offroad);

    racer::RacerControlInput straight_input;
    straight_input.pitch = 1.0f;
    racer::RacerControlInput offroad_input = straight_input;
    offroad_input.steering = 1.0f;
    uint32_t now = 2500;
    for (int i = 0; i < 20; ++i) {
        now += 100;
        straight.update(now, straight_input);
        offroad.update(now, offroad_input);
    }
    TEST_ASSERT_FALSE(offroad.on_road());
    TEST_ASSERT_TRUE(offroad.speed() < straight.speed());
    TEST_ASSERT_TRUE(offroad.score() < straight.score());
}

void test_game_collision_triggers_once_during_cooldown()
{
    racer::RacerGame game;
    start_race(game);
    racer::RacerControlInput input;
    input.pitch = 1.0f;
    uint32_t now = 2500;
    bool collided = false;
    for (int i = 0; i < 100 && game.state() == racer::RacerState::Racing; ++i) {
        input.steering = i < 4 ? -0.30f : 0.0f;
        now += 100;
        game.update(now, input);
        if (game.collisions() > 0) {
            collided = true;
            const uint16_t collisions = game.collisions();
            now += 100;
            game.update(now, input);
            TEST_ASSERT_EQUAL_UINT16(collisions, game.collisions());
            break;
        }
    }
    TEST_ASSERT_TRUE(collided);
}

void test_game_clean_overtake_rewards_once()
{
    racer::RacerGame game;
    start_race(game);
    racer::RacerControlInput input;
    input.pitch = 1.0f;
    uint32_t now = 2500;
    uint32_t previous_score = game.score();
    for (int i = 0; i < 1000 && game.clean_overtakes() == 0; ++i) {
        now += 100;
        game.update(now, input);
        if (game.clean_overtakes() > 0) {
            TEST_ASSERT_TRUE(game.score() >= previous_score +
                             static_cast<uint32_t>(racer::kCleanOvertakeScore));
        }
        previous_score = game.score();
    }
    TEST_ASSERT_TRUE(game.clean_overtakes() > 0);
    const uint16_t overtakes = game.clean_overtakes();
    TEST_ASSERT_FALSE(game.traffic(0).clean_overtake_eligible);
    now += 100;
    game.update(now, input);
    TEST_ASSERT_EQUAL_UINT16(overtakes, game.clean_overtakes());
}

void test_game_restart_resets_finish_state_for_second_run()
{
    racer::RacerGame game;
    racer::RacerControlInput input;
    input.pitch = 1.0f;
    uint32_t now = 0;
    for (int run = 0; run < 2; ++run) {
        if (run == 0) {
            start_race(game);
            now = 2500;
        } else {
            game.confirm(now);
            TEST_ASSERT_EQUAL_INT(static_cast<int>(racer::RacerState::Countdown),
                                  static_cast<int>(game.state()));
            now += 2500;
            game.update(now, input);
            TEST_ASSERT_EQUAL_INT(static_cast<int>(racer::RacerState::Racing),
                                  static_cast<int>(game.state()));
        }
        for (int i = 0; i < 10000 && game.state() == racer::RacerState::Racing; ++i) {
            now += 100;
            game.update(now, input);
        }
        TEST_ASSERT_EQUAL_INT(static_cast<int>(racer::RacerState::Finished),
                              static_cast<int>(game.state()));
        TEST_ASSERT_EQUAL_UINT(3, game.completed_laps());
        TEST_ASSERT_TRUE(game.best_lap_ms() > 0);
    }
}

void test_rankings_sort_evict_and_round_trip()
{
    racer::RacerRankings rankings;
    for (uint32_t i = 0; i < racer::kRankingEntryCount; ++i) {
        racer::RacerRunResult result;
        result.score = 100 + i;
        result.total_time_ms = 10000 - i;
        result.best_lap_ms = 3000 - i;
        uint8_t rank = 0;
        TEST_ASSERT_TRUE(rankings.insert(result, rank));
    }
    racer::RacerRunResult better;
    better.score = 9999;
    better.total_time_ms = 1;
    better.best_lap_ms = 1;
    uint8_t rank = 0;
    TEST_ASSERT_TRUE(rankings.insert(better, rank));
    TEST_ASSERT_EQUAL_UINT8(1, rank);
    TEST_ASSERT_EQUAL_UINT32(9999, rankings.at(0).score);
    TEST_ASSERT_EQUAL_UINT(10, rankings.size());

    uint8_t blob[racer::kRankingBlobSize] = {};
    TEST_ASSERT_EQUAL_UINT(racer::kRankingBlobSize,
                           rankings.encode(blob, sizeof(blob)));
    racer::RacerRankings restored;
    TEST_ASSERT_TRUE(restored.decode(blob, sizeof(blob)));
    TEST_ASSERT_EQUAL_UINT(10, restored.size());
    TEST_ASSERT_EQUAL_UINT32(9999, restored.at(0).score);

    blob[10] ^= 0x01;
    TEST_ASSERT_FALSE(restored.decode(blob, sizeof(blob)));
    TEST_ASSERT_EQUAL_UINT(0, restored.size());
}

void test_identical_ranking_does_not_change_table()
{
    racer::RacerRankings rankings;
    racer::RacerRunResult result;
    result.score = 42;
    result.total_time_ms = 1000;
    result.best_lap_ms = 300;
    uint8_t rank = 0;
    TEST_ASSERT_TRUE(rankings.insert(result, rank));
    TEST_ASSERT_FALSE(rankings.insert(result, rank));
    TEST_ASSERT_EQUAL_UINT(1, rankings.size());
}

void test_ranking_rejects_bad_header_version_and_order()
{
    racer::RacerRankings rankings;
    uint8_t blob[racer::kRankingBlobSize] = {};
    TEST_ASSERT_EQUAL_UINT(racer::kRankingBlobSize,
                           rankings.encode(blob, sizeof(blob)));
    blob[4] = 9;
    TEST_ASSERT_FALSE(rankings.decode(blob, sizeof(blob)));

    rankings.clear();
    rankings.encode(blob, sizeof(blob));
    blob[5] = 11;
    TEST_ASSERT_FALSE(rankings.decode(blob, sizeof(blob)));

    rankings.clear();
    rankings.encode(blob, sizeof(blob));
    blob[15] = 1;
    rewrite_ranking_crc(blob);
    TEST_ASSERT_FALSE(rankings.decode(blob, sizeof(blob)));

    rankings.clear();
    rankings.encode(blob, sizeof(blob));
    blob[racer::kRankingBlobSize - 1] ^= 0x01;
    TEST_ASSERT_FALSE(rankings.decode(blob, sizeof(blob)));
}
