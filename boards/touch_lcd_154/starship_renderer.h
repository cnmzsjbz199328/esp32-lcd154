#pragma once

#include <stdint.h>

#include <LovyanGFX.hpp>

#include "starship_game.h"
#include "starship_rankings.h"

// 240x240 renderer for Starship. Follows the same architectural pattern as
// RacerRenderer (boards/touch_lcd_154/racer_renderer.*): a single owned
// 240x240 RGB565 PSRAM sprite with a degrade-to-direct-draw fallback, and a
// render() call cheap enough to be invoked at the board's existing 33ms
// render-throttle cadence -- this class does not impose its own timer.
//
// Purely a read+draw layer: it only calls the const accessors on
// starship::StarshipGame / starship::StarshipRankings and never mutates
// game state or owns gameplay logic (no scoring, no hit detection).
class StarshipRenderer {
public:
    StarshipRenderer();

    // Acquire the PSRAM sprite (idempotent). Returns true if the sprite is
    // ready; false means direct-draw fallback is in effect. Either way,
    // render()/render_results() remain safe to call.
    bool begin();
    // Release the sprite (if any) on page exit. Safe to call multiple times.
    void end();
    bool ready() const { return _sprite_ready; }

    // In-flight gameplay frame: background/starfield, pickups, enemies,
    // enemy bullets, player bullets/laser, player ship, HUD, and any
    // Countdown/sector-banner overlay implied by `game.state()`.
    // `remote_active` only affects the small LOCAL/REMOTE HUD tag, mirroring
    // RacerRenderer::render()'s corresponding parameter.
    void render(const starship::StarshipGame& game, bool remote_active);

    // Single-screen run summary + full Top 10, used for both StarshipState::
    // Ready (pre-run) and StarshipState::Results (post-run). `current_rank`
    // is the 1-based rank of this run in `rankings` (0 = not ranked / not
    // yet finished), used only to highlight that row.
    void render_results(const starship::StarshipGame& game,
                        const starship::StarshipRankings& rankings,
                        uint8_t current_rank);

private:
    LGFX_Sprite _sprite;
    bool _sprite_attempted;
    bool _sprite_ready;

    // Renderer-owned, purely cosmetic sector-banner timer. Reads
    // game.sector_transitions() (a monotonic core counter) to detect a new
    // sector without the renderer tracking or mutating any gameplay state.
    uint32_t _last_seen_sector_transitions;
    uint32_t _sector_banner_until_ms;
    uint8_t _sector_banner_index;

    template <typename Canvas>
    void draw_scene(Canvas& canvas, const starship::StarshipGame& game, bool remote_active);
    template <typename Canvas>
    void draw_background(Canvas& canvas, const starship::StarshipGame& game);
    template <typename Canvas>
    void draw_pickup(Canvas& canvas, const starship::Pickup& pickup);
    template <typename Canvas>
    void draw_enemy(Canvas& canvas, const starship::Enemy& enemy);
    template <typename Canvas>
    void draw_enemy_bullet(Canvas& canvas, const starship::EnemyBullet& bullet);
    template <typename Canvas>
    void draw_player_bullet(Canvas& canvas, const starship::PlayerBullet& bullet);
    template <typename Canvas>
    void draw_laser(Canvas& canvas, const starship::StarshipGame& game);
    template <typename Canvas>
    void draw_particle(Canvas& canvas, const starship::ParticleEvent& particle);
    template <typename Canvas>
    void draw_player(Canvas& canvas, const starship::StarshipGame& game);
    template <typename Canvas>
    void draw_hud(Canvas& canvas, const starship::StarshipGame& game, bool remote_active);
    template <typename Canvas>
    void draw_skill_icon(Canvas& canvas, starship::SkillType skill, int x, int y, uint16_t color);
    template <typename Canvas>
    void draw_overlay(Canvas& canvas, const starship::StarshipGame& game);
    template <typename Canvas>
    void draw_result_text(Canvas& canvas, const starship::StarshipGame& game,
                          const starship::StarshipRankings& rankings, uint8_t current_rank);
};
