#include "starship_renderer.h"

#include <Arduino.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "display.h"

using starship::Enemy;
using starship::EnemyBullet;
using starship::EnemyType;
using starship::ParticleEvent;
using starship::Pickup;
using starship::PlayerBullet;
using starship::SkillType;
using starship::StarshipGame;
using starship::StarshipRankings;
using starship::StarshipState;

namespace {

constexpr int kScreenWidth = 240;
constexpr int kScreenHeight = 240;
constexpr int kHudHeight = 20;
constexpr uint16_t kDeepSpaceColor = 0x0008;      // near-black navy, not pure black
constexpr uint16_t kStarNearColor = 0xBDF7;       // bright bluish-white
constexpr uint16_t kStarFarColor = 0x4A69;        // dim blue-grey
constexpr uint32_t kSectorBannerMs = 1200;

int clamp_int(int value, int low, int high)
{
    return std::max(low, std::min(value, high));
}

float clamp_float(float value, float low, float high)
{
    return std::max(low, std::min(value, high));
}

// Fixed deterministic starfield layout (no per-frame RNG, no owned mutable
// per-star state): each star's on-screen y is derived purely from its fixed
// seed position plus the game's world distance, so parallax scroll follows
// distance/speed exactly like the rest of the world.
struct StarSeed {
    uint8_t x;
    uint16_t y0;
};

constexpr StarSeed kNearStars[] = {
    {12, 10}, {34, 70}, {58, 140}, {77, 25}, {96, 190}, {118, 60},
    {140, 210}, {162, 95}, {181, 15}, {200, 160}, {221, 45}, {9, 220},
    {49, 175}, {90, 5}, {130, 130}, {170, 200}, {210, 80}, {230, 110},
};
constexpr StarSeed kFarStars[] = {
    {20, 40}, {45, 120}, {70, 200}, {95, 30}, {123, 165}, {150, 90},
    {175, 5}, {198, 145}, {215, 60}, {5, 100}, {60, 230}, {110, 210},
    {155, 230}, {190, 20},
};

void format_ms_as_seconds(char* buffer, size_t capacity, uint32_t remaining_ms)
{
    std::snprintf(buffer, capacity, "%u.%01us", static_cast<unsigned>(remaining_ms / 1000U),
                  static_cast<unsigned>((remaining_ms % 1000U) / 100U));
}

const char* skill_short_name(SkillType skill)
{
    switch (skill) {
        case SkillType::Rapid: return "RAPID";
        case SkillType::Spiral: return "SPIRAL";
        case SkillType::Spread: return "SPREAD";
        case SkillType::Laser: return "LASER";
        case SkillType::Invincible: return "INVINC";
        case SkillType::None: return "";
    }
    return "";
}

uint32_t skill_duration_ms(SkillType skill)
{
    switch (skill) {
        case SkillType::Rapid: return starship::kRapidDurationMs;
        case SkillType::Spiral: return starship::kSpiralDurationMs;
        case SkillType::Spread: return starship::kSpreadDurationMs;
        case SkillType::Laser: return starship::kLaserDurationMs;
        case SkillType::Invincible: return starship::kInvincibleDurationMs;
        case SkillType::None: return 1;
    }
    return 1;
}

}  // namespace

StarshipRenderer::StarshipRenderer()
    : _sprite(&lcd), _sprite_attempted(false), _sprite_ready(false),
      _last_seen_sector_transitions(0), _sector_banner_until_ms(0), _sector_banner_index(0)
{
}

bool StarshipRenderer::begin()
{
    _last_seen_sector_transitions = 0;
    _sector_banner_until_ms = 0;
    _sector_banner_index = 0;
    if (_sprite_attempted) return _sprite_ready;
    _sprite_attempted = true;
    _sprite.setColorDepth(16);
    _sprite.setPsram(true);
    if (_sprite.createSprite(kScreenWidth, kScreenHeight) == nullptr) {
        Serial.println("[starship] PSRAM sprite unavailable; using direct draw fallback");
        return false;
    }
    _sprite_ready = true;
    Serial.println("[starship] PSRAM sprite ready: 240x240 RGB565");
    return true;
}

void StarshipRenderer::end()
{
    if (_sprite_ready) _sprite.deleteSprite();
    _sprite_ready = false;
    _sprite_attempted = false;
}

void StarshipRenderer::render(const StarshipGame& game, bool remote_active)
{
    if (_sprite_ready) {
        draw_scene(_sprite, game, remote_active);
        _sprite.pushSprite(0, 0);
    } else {
        draw_scene(lcd, game, remote_active);
    }
}

void StarshipRenderer::render_results(const StarshipGame& game, const StarshipRankings& rankings,
                                      uint8_t current_rank)
{
    if (_sprite_ready) {
        _sprite.fillScreen(TFT_BLACK);
        draw_result_text(_sprite, game, rankings, current_rank);
        _sprite.pushSprite(0, 0);
    } else {
        lcd.fillScreen(TFT_BLACK);
        draw_result_text(lcd, game, rankings, current_rank);
    }
}

template <typename Canvas>
void StarshipRenderer::draw_scene(Canvas& canvas, const StarshipGame& game, bool remote_active)
{
    // 1. Deep-space background + two-layer parallax starfield.
    draw_background(canvas, game);

    // 2. Pickups, enemies, enemy bullets, and their cosmetic particle bursts
    // (explosions / pickup sparks -- purely visual, owned by the core's
    // fixed particle pool but carrying no gameplay weight).
    for (uint8_t i = 0; i < game.pickup_capacity(); ++i) {
        const Pickup& p = game.pickup_at(i);
        if (p.active) draw_pickup(canvas, p);
    }
    for (uint8_t i = 0; i < game.enemy_capacity(); ++i) {
        const Enemy& e = game.enemy_at(i);
        if (e.active) draw_enemy(canvas, e);
    }
    for (uint8_t i = 0; i < game.enemy_bullet_capacity(); ++i) {
        const EnemyBullet& b = game.enemy_bullet_at(i);
        if (b.active) draw_enemy_bullet(canvas, b);
    }
    for (uint8_t i = 0; i < game.particle_capacity(); ++i) {
        const ParticleEvent& particle = game.particle_at(i);
        if (particle.active) draw_particle(canvas, particle);
    }

    // 3. Player bullets / laser.
    for (uint8_t i = 0; i < game.player_bullet_capacity(); ++i) {
        const PlayerBullet& b = game.player_bullet_at(i);
        if (b.active) draw_player_bullet(canvas, b);
    }
    if (game.laser_active()) draw_laser(canvas, game);

    // 4. Player ship / explosion / respawn blink.
    draw_player(canvas, game);

    // 5. Top HUD.
    draw_hud(canvas, game, remote_active);

    // 6. Countdown / sector-banner overlay.
    draw_overlay(canvas, game);
}

template <typename Canvas>
void StarshipRenderer::draw_background(Canvas& canvas, const StarshipGame& game)
{
    canvas.fillScreen(kDeepSpaceColor);
    const float distance = game.distance();
    for (const StarSeed& seed : kFarStars) {
        const float y = std::fmod(seed.y0 + distance * 0.16f, static_cast<float>(kScreenHeight));
        canvas.drawPixel(seed.x, static_cast<int>(y), kStarFarColor);
    }
    for (const StarSeed& seed : kNearStars) {
        const float y = std::fmod(seed.y0 + distance * 0.46f, static_cast<float>(kScreenHeight));
        canvas.drawPixel(seed.x, static_cast<int>(y), kStarNearColor);
        canvas.drawPixel(seed.x, clamp_int(static_cast<int>(y) - 1, 0, kScreenHeight - 1), kStarNearColor);
    }
}

template <typename Canvas>
void StarshipRenderer::draw_pickup(Canvas& canvas, const Pickup& pickup)
{
    // Diamond container + bright "+" mark. Distinct silhouette from every
    // bullet/enemy shape used elsewhere.
    const int x = clamp_int(static_cast<int>(pickup.x), 0, kScreenWidth - 1);
    const int y = clamp_int(static_cast<int>(pickup.y), 0, kScreenHeight - 1);
    constexpr int r = 6;
    canvas.fillTriangle(x, y - r, x - r, y, x + r, y, TFT_GREENYELLOW);
    canvas.fillTriangle(x, y + r, x - r, y, x + r, y, TFT_GREENYELLOW);
    canvas.drawFastHLine(x - 2, y, 5, TFT_BLACK);
    canvas.drawFastVLine(x, y - 2, 5, TFT_BLACK);
}

template <typename Canvas>
void StarshipRenderer::draw_enemy(Canvas& canvas, const Enemy& enemy)
{
    const int x = clamp_int(static_cast<int>(enemy.x), 0, kScreenWidth - 1);
    const int y = clamp_int(static_cast<int>(enemy.y), 0, kScreenHeight - 1);
    switch (enemy.type) {
        case EnemyType::Scout:
            // Small inverted triangle (nose pointing toward the player).
            canvas.fillTriangle(x, y + 8, x - 7, y - 6, x + 7, y - 6, TFT_RED);
            canvas.fillRect(x - 2, y - 8, 4, 4, TFT_MAROON);
            break;
        case EnemyType::Zigzag:
            // Wide chevron -- two stacked triangles reading as an arrowhead.
            canvas.fillTriangle(x, y + 7, x - 8, y - 4, x + 8, y - 4, TFT_MAGENTA);
            canvas.fillTriangle(x, y - 1, x - 8, y - 9, x + 8, y - 9, TFT_PINK);
            break;
        case EnemyType::Charger:
            // Long narrow spike -- reads as "fast and aimed" at a glance.
            canvas.fillTriangle(x, y + 10, x - 4, y - 8, x + 4, y - 8, TFT_ORANGE);
            canvas.fillRect(x - 1, y - 8, 2, 6, TFT_YELLOW);
            break;
        case EnemyType::Gunship:
            // Wide blocky hull with two side pods -- clearly the "tanky"
            // silhouette among the four.
            canvas.fillRect(x - 9, y - 4, 18, 8, TFT_PURPLE);
            canvas.fillRect(x - 11, y - 2, 4, 4, TFT_DARKGREY);
            canvas.fillRect(x + 7, y - 2, 4, 4, TFT_DARKGREY);
            canvas.fillTriangle(x, y + 8, x - 5, y + 2, x + 5, y + 2, TFT_PURPLE);
            break;
    }
}

template <typename Canvas>
void StarshipRenderer::draw_enemy_bullet(Canvas& canvas, const EnemyBullet& bullet)
{
    // Thicker, warm-outlined -- unmistakably different from the thin bright
    // player bullets and from the cool-colored starfield.
    const int x = clamp_int(static_cast<int>(bullet.x), 0, kScreenWidth - 1);
    const int y = clamp_int(static_cast<int>(bullet.y), 0, kScreenHeight - 1);
    canvas.fillCircle(x, y, 3, TFT_ORANGE);
    canvas.drawCircle(x, y, 4, TFT_RED);
}

template <typename Canvas>
void StarshipRenderer::draw_player_bullet(Canvas& canvas, const PlayerBullet& bullet)
{
    // Thin, bright vertical sliver -- reads as fast and precise.
    const int x = clamp_int(static_cast<int>(bullet.x), 0, kScreenWidth - 1);
    const int y = clamp_int(static_cast<int>(bullet.y), 0, kScreenHeight - 1);
    canvas.drawFastVLine(x, clamp_int(y - 4, 0, kScreenHeight - 1), 8, TFT_WHITE);
    canvas.drawPixel(x, y, TFT_CYAN);
}

template <typename Canvas>
void StarshipRenderer::draw_laser(Canvas& canvas, const StarshipGame& game)
{
    // Continuous beam from the ship to the top of the field. A slow width
    // "breathe" (not a high-frequency flash, and confined to the thin beam
    // rather than the whole screen) keeps it visually distinct from a static
    // line without violating the no-full-screen-strobe rule.
    const int x = clamp_int(static_cast<int>(game.laser_x()), 0, kScreenWidth - 1);
    const int top = static_cast<int>(starship::kFieldTop);
    const int bottom = clamp_int(static_cast<int>(game.player_y()) - 6, top, kScreenHeight - 1);
    const float breathe = 0.5f + 0.5f * std::sin(static_cast<float>(millis() % 600) / 600.0f * 6.2831853f);
    const int half_width = 1 + static_cast<int>(breathe * 2.0f);
    for (int dx = -half_width; dx <= half_width; ++dx) {
        const int lx = clamp_int(x + dx, 0, kScreenWidth - 1);
        canvas.drawFastVLine(lx, top, bottom - top, dx == 0 ? TFT_WHITE : TFT_CYAN);
    }
}

template <typename Canvas>
void StarshipRenderer::draw_particle(Canvas& canvas, const ParticleEvent& particle)
{
    const int x = clamp_int(static_cast<int>(particle.x), 0, kScreenWidth - 1);
    const int y = clamp_int(static_cast<int>(particle.y), 0, kScreenHeight - 1);
    const float life = clamp_float(static_cast<float>(particle.ttl_ms) / 400.0f, 0.0f, 1.0f);
    const int radius = 2 + static_cast<int>((1.0f - life) * 8.0f);  // expands as it fades
    switch (particle.kind) {
        case 0:  // enemy explosion
            canvas.drawCircle(x, y, radius, TFT_ORANGE);
            if (life > 0.5f) canvas.fillCircle(x, y, radius / 2, TFT_YELLOW);
            break;
        case 1:  // player explosion -- larger, warmer
            canvas.drawCircle(x, y, radius + 3, TFT_RED);
            canvas.drawCircle(x, y, radius, TFT_ORANGE);
            if (life > 0.4f) canvas.fillCircle(x, y, radius / 2, TFT_WHITE);
            break;
        case 2:  // pickup spark
        default:
            canvas.drawCircle(x, y, radius / 2 + 1, TFT_GREENYELLOW);
            break;
    }
}

template <typename Canvas>
void StarshipRenderer::draw_player(Canvas& canvas, const StarshipGame& game)
{
    if (game.player_sub_state() == starship::PlayerSubState::Exploding) {
        // The explosion itself is drawn via the core's particle pool
        // (kind == 1, spawned by trigger_player_hit()); the ship stays
        // hidden for the ~600ms Exploding window.
        return;
    }

    const int x = clamp_int(static_cast<int>(game.player_x()), 0, kScreenWidth - 1);
    const int y = clamp_int(static_cast<int>(game.player_y()), 0, kScreenHeight - 1);
    const bool protected_now = !game.player_vulnerable();
    const bool skill_shield = game.active_skill() == SkillType::Invincible;

    bool draw_solid = true;
    if (protected_now) {
        // Flicker between a solid ship and an outline-only ship at ~4Hz --
        // contained to the ship's own footprint, not a full-screen strobe.
        draw_solid = (millis() / 120U) % 2U == 0U;
    }
    const uint16_t outline_color = skill_shield ? TFT_CYAN : TFT_WHITE;

    // Triangle nose + wings + engine flame, >=3 distinct colors.
    if (draw_solid) {
        canvas.fillTriangle(x, y - 10, x - 8, y + 6, x + 8, y + 6, TFT_BLUE);
        canvas.fillTriangle(x - 8, y + 6, x - 13, y + 9, x - 4, y + 3, TFT_SILVER);
        canvas.fillTriangle(x + 8, y + 6, x + 13, y + 9, x + 4, y + 3, TFT_SILVER);
        canvas.fillTriangle(x - 3, y + 6, x + 3, y + 6, x, y + 12, TFT_ORANGE);
        canvas.fillTriangle(x - 2, y + 6, x + 2, y + 6, x, y + 9, TFT_YELLOW);
    }
    if (protected_now) {
        canvas.drawTriangle(x, y - 11, x - 9, y + 7, x + 9, y + 7, outline_color);
    }
}

template <typename Canvas>
void StarshipRenderer::draw_skill_icon(Canvas& canvas, SkillType skill, int x, int y, uint16_t color)
{
    // Distinct symbol *shapes* per skill (never color-only), sized to sit
    // inline with the HUD's second text row.
    switch (skill) {
        case SkillType::Rapid:
            canvas.fillTriangle(x, y + 3, x + 3, y, x, y - 3, color);
            canvas.fillTriangle(x + 3, y + 3, x + 6, y, x + 3, y - 3, color);
            break;
        case SkillType::Spiral:
            canvas.drawCircle(x + 2, y, 3, color);
            canvas.drawPixel(x + 2, y, color);
            break;
        case SkillType::Spread:
            canvas.drawLine(x, y + 3, x + 4, y - 3, color);
            canvas.drawLine(x, y, x + 4, y, color);
            canvas.drawLine(x, y - 3, x + 4, y + 3, color);
            break;
        case SkillType::Laser:
            canvas.drawFastVLine(x + 2, y - 4, 8, color);
            canvas.drawFastHLine(x, y - 4, 5, color);
            break;
        case SkillType::Invincible:
            canvas.drawTriangle(x + 2, y - 4, x - 2, y + 2, x + 6, y + 2, color);
            canvas.drawFastHLine(x - 1, y + 2, 6, color);
            break;
        case SkillType::None:
            break;
    }
}

template <typename Canvas>
void StarshipRenderer::draw_hud(Canvas& canvas, const StarshipGame& game, bool remote_active)
{
    canvas.fillRect(0, 0, kScreenWidth, kHudHeight, TFT_BLACK);
    canvas.setFont(&fonts::Font0);
    canvas.setTextSize(1);

    // Row 1: score (>=6 digits, never overlaps deaths), deaths, speed.
    char row1[48];
    std::snprintf(row1, sizeof(row1), "S%06lu D%02u", static_cast<unsigned long>(game.score()),
                  static_cast<unsigned>(std::min<uint16_t>(game.deaths(), 99)));
    canvas.setTextColor(TFT_WHITE, TFT_BLACK);
    canvas.drawString(row1, 2, 2);

    canvas.setTextColor(TFT_CYAN, TFT_BLACK);
    canvas.drawString("SPD", 132, 2);
    const int chevrons = 1 + clamp_int(
        static_cast<int>((game.speed_ratio() - starship::kMinSpeedRatio) /
                          (starship::kMaxSpeedRatio - starship::kMinSpeedRatio) * 3.0f),
        0, 3);
    for (int i = 0; i < chevrons; ++i) {
        const int cx = 155 + i * 6;
        canvas.fillTriangle(cx, 3, cx + 4, 6, cx, 9, TFT_CYAN);
    }
    canvas.setTextColor(remote_active ? TFT_YELLOW : TFT_LIGHTGREY, TFT_BLACK);
    canvas.drawString(remote_active ? "R" : "L", 232, 2);

    // Row 2: active-skill name + remaining bar, or XP progress when idle.
    // Bar geometry is identical for both so the row never jumps around; only
    // the icon/label/color differ.
    constexpr int bar_x = 40;
    constexpr int bar_y = 12;
    constexpr int bar_w = 90;
    constexpr int bar_h = 6;
    if (game.active_skill() != SkillType::None) {
        const uint16_t color = TFT_YELLOW;
        draw_skill_icon(canvas, game.active_skill(), 2, bar_y + 3, color);
        canvas.setTextColor(color, TFT_BLACK);
        canvas.drawString(skill_short_name(game.active_skill()), 12, 11);
        canvas.drawRect(bar_x, bar_y, bar_w, bar_h, TFT_DARKGREY);
        const uint32_t duration = skill_duration_ms(game.active_skill());
        const int fill = clamp_int(
            static_cast<int>(static_cast<uint64_t>(game.skill_remaining_ms()) * (bar_w - 2) / duration),
            0, bar_w - 2);
        canvas.fillRect(bar_x + 1, bar_y + 1, fill, bar_h - 2, color);
        char remain[16];
        format_ms_as_seconds(remain, sizeof(remain), game.skill_remaining_ms());
        canvas.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
        canvas.drawString(remain, bar_x + bar_w + 4, 11);
    } else {
        canvas.setTextColor(TFT_GREENYELLOW, TFT_BLACK);
        canvas.drawString("XP", 2, 11);
        canvas.drawRect(bar_x, bar_y, bar_w, bar_h, TFT_DARKGREY);
        const int fill = clamp_int(
            static_cast<int>(game.xp_progress()) * (bar_w - 2) / std::max<int>(1, starship::kXpPickupThreshold),
            0, bar_w - 2);
        canvas.fillRect(bar_x + 1, bar_y + 1, fill, bar_h - 2, TFT_GREENYELLOW);
    }
}

template <typename Canvas>
void StarshipRenderer::draw_overlay(Canvas& canvas, const StarshipGame& game)
{
    const uint32_t now = millis();
    if (game.state() == StarshipState::Countdown) {
        canvas.fillRect(58, 100, 124, 30, TFT_BLACK);
        canvas.drawRect(58, 100, 124, 30, TFT_CYAN);
        canvas.setTextColor(TFT_YELLOW, TFT_BLACK);
        canvas.drawString("GET READY", 68, 110);
        return;
    }

    // Transient sector banner: purely cosmetic, driven by reading the core's
    // monotonic sector_transitions() counter (never mutated here).
    if (game.sector_transitions() != _last_seen_sector_transitions) {
        _last_seen_sector_transitions = game.sector_transitions();
        _sector_banner_index = game.current_sector_index();
        _sector_banner_until_ms = now + kSectorBannerMs;
    }
    if (game.state() == StarshipState::Flying && now < _sector_banner_until_ms) {
        char text[24];
        std::snprintf(text, sizeof(text), "SECTOR %u",
                      static_cast<unsigned>(_sector_banner_index + 1));
        const int w = static_cast<int>(std::strlen(text)) * 6 + 16;
        const int x0 = (kScreenWidth - w) / 2;
        canvas.fillRect(x0, 96, w, 20, TFT_BLACK);
        canvas.drawRect(x0, 96, w, 20, TFT_YELLOW);
        canvas.setTextColor(TFT_YELLOW, TFT_BLACK);
        canvas.drawString(text, x0 + 8, 102);
    }
}

template <typename Canvas>
void StarshipRenderer::draw_result_text(Canvas& canvas, const StarshipGame& game,
                                        const StarshipRankings& rankings, uint8_t current_rank)
{
    canvas.setFont(&fonts::Font0);
    canvas.setTextSize(1);
    canvas.setTextColor(TFT_CYAN, TFT_BLACK);
    const bool is_ready = game.state() == StarshipState::Ready;
    canvas.drawString(is_ready ? "STARSHIP READY" : "STARSHIP RESULT", is_ready ? 62 : 58, 5);

    canvas.setTextColor(TFT_WHITE, TFT_BLACK);
    if (is_ready) {
        char best[40];
        if (rankings.size() > 0) {
            std::snprintf(best, sizeof(best), "BEST D%02u  %06lu",
                          static_cast<unsigned>(rankings.at(0).deaths),
                          static_cast<unsigned long>(rankings.at(0).score));
        } else {
            std::snprintf(best, sizeof(best), "NO RUNS YET");
        }
        canvas.drawString(best, 45, 45);
        canvas.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
        canvas.drawString("Tilt to fly, auto-fire", 47, 80);
        canvas.drawString("KEY / touch: start", 54, 98);
        canvas.drawString("hold: home", 83, 130);
        return;
    }

    /* Fixed 240x240 layout, in the spirit of RacerRenderer::draw_result_text's
     * row spacing: Font0 is 6x8 at text size 1; 14px row pitch keeps row ten
     * (index 9) at y=76+9*14=202, safely below the 240px screen edge. */
    char line[64];
    char elapsed[16];
    const uint32_t elapsed_ms = game.elapsed_ms();
    std::snprintf(elapsed, sizeof(elapsed), "%u:%02u", static_cast<unsigned>(elapsed_ms / 60000U),
                  static_cast<unsigned>((elapsed_ms / 1000U) % 60U));
    if (current_rank > 0) {
        std::snprintf(line, sizeof(line), "D%02u  %06lu  RANK #%02u",
                      static_cast<unsigned>(game.deaths()), static_cast<unsigned long>(game.score()),
                      static_cast<unsigned>(current_rank));
    } else {
        std::snprintf(line, sizeof(line), "D%02u  %06lu  RANK --",
                      static_cast<unsigned>(game.deaths()), static_cast<unsigned long>(game.score()));
    }
    canvas.drawString(line, 3, 22);
    std::snprintf(line, sizeof(line), "TIME %s  SECTORS %u/%u", elapsed,
                  static_cast<unsigned>(game.sectors_cleared()),
                  static_cast<unsigned>(starship::kSectorCount));
    canvas.drawString(line, 3, 36);

    canvas.drawFastHLine(3, 55, kScreenWidth - 6, TFT_DARKGREY);
    canvas.setTextColor(TFT_CYAN, TFT_BLACK);
    canvas.drawString("TOP 10", 3, 62);
    for (uint8_t i = 0; i < starship::kRankingEntryCount; ++i) {
        const int y = 76 + static_cast<int>(i) * 14;
        canvas.setTextColor(i + 1 == current_rank ? TFT_YELLOW : TFT_WHITE, TFT_BLACK);
        if (i < rankings.size()) {
            const starship::StarshipRunResult& result = rankings.at(i);
            std::snprintf(line, sizeof(line), "#%02u  D%02u  %06lu", static_cast<unsigned>(i + 1),
                          static_cast<unsigned>(result.deaths), static_cast<unsigned long>(result.score));
        } else {
            std::snprintf(line, sizeof(line), "#%02u  D--  ------", static_cast<unsigned>(i + 1));
        }
        canvas.drawString(line, 3, y);
    }
}
