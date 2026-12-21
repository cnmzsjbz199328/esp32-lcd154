#include "home_carousel.h"

#include <Arduino.h>
#include <LovyanGFX.hpp>
#include <string.h>

#include "display.h"
#include "home_status.h"

namespace {

constexpr uint32_t HOME_CAROUSEL_ANIMATION_MS = 220;
constexpr uint32_t HOME_CAROUSEL_FRAME_MS = 33;
constexpr int HOME_CAROUSEL_MAX_PENDING = 8;

constexpr int SCREEN_W = 240;
constexpr int SCREEN_H = 240;
constexpr int CENTER_X = SCREEN_W / 2;
constexpr int ICON_CENTER_Y = 82;
constexpr int SLOT_OFFSET_X = 86;
constexpr int CURRENT_ICON_SIZE = 80;
constexpr int SIDE_ICON_SIZE = 48;
constexpr int TITLE_Y = 145;
constexpr int TITLE_MAX_WIDTH = SCREEN_W - 32;
constexpr int DOT_Y = 185;
constexpr int FOOTER_Y = SCREEN_H - 14;

constexpr uint16_t CARD_SELECTED = TFT_DARKGREEN;
constexpr uint16_t CARD_SIDE = TFT_DARKGREY;
constexpr uint16_t ICON_SELECTED = TFT_WHITE;
constexpr uint16_t ICON_SIDE = TFT_LIGHTGREY;

const HomeCarouselItem s_items[HOME_CAROUSEL_ITEM_COUNT] = {
    {"Settings", HomeCarouselIcon::Settings},
    {"Melon", HomeCarouselIcon::Gravity},
    {"Science Lab", HomeCarouselIcon::Science},
    {"Reminder", HomeCarouselIcon::Reminder},
    {"Radio", HomeCarouselIcon::Radio},
    {"Music", HomeCarouselIcon::Music},
    {"Gemini", HomeCarouselIcon::Gemini},
    {"Racer", HomeCarouselIcon::Racer},
    {"Starship", HomeCarouselIcon::Starship},
};

LGFX_Sprite s_sprite_a(&lcd);
LGFX_Sprite s_sprite_b(&lcd);
bool s_sprite_attempted = false;
bool s_sprite_ready = false;
uint8_t s_frame_index = 0;

bool s_initialized = false;
bool s_active = false;
int s_selected_index = 0;
int s_visual_index = 0;
int s_from_index = 0;
int s_to_index = 0;
int s_direction = 1;
uint32_t s_started_ms = 0;
uint32_t s_last_frame_ms = 0;
int8_t s_pending_directions[HOME_CAROUSEL_MAX_PENDING] = {};
uint8_t s_pending_count = 0;

int normalize_index(int index)
{
    index %= HOME_CAROUSEL_ITEM_COUNT;
    if (index < 0) index += HOME_CAROUSEL_ITEM_COUNT;
    return index;
}

int move_index(int index, int direction)
{
    return direction >= 0 ? home_carousel_next_index(index)
                           : home_carousel_previous_index(index);
}

void clear_pending()
{
    s_pending_count = 0;
}

void start_transition(int from_index, int to_index, int direction, uint32_t now_ms)
{
    s_from_index = normalize_index(from_index);
    s_to_index = normalize_index(to_index);
    s_visual_index = s_from_index;
    s_direction = direction >= 0 ? 1 : -1;
    s_started_ms = now_ms;
    s_last_frame_ms = now_ms - HOME_CAROUSEL_FRAME_MS;
    s_active = s_from_index != s_to_index;
}

void enqueue_direction(int direction)
{
    if (s_pending_count >= HOME_CAROUSEL_MAX_PENDING) return;
    s_pending_directions[s_pending_count++] = direction >= 0 ? 1 : -1;
}

int dequeue_direction()
{
    if (s_pending_count == 0) return 0;

    const int direction = s_pending_directions[0];
    for (uint8_t i = 1; i < s_pending_count; i++) {
        s_pending_directions[i - 1] = s_pending_directions[i];
    }
    s_pending_count--;
    return direction;
}

float animation_progress(uint32_t now_ms)
{
    if (!s_active) return 1.0f;
    const uint32_t elapsed = now_ms - s_started_ms;
    if (elapsed >= HOME_CAROUSEL_ANIMATION_MS) return 1.0f;
    return static_cast<float>(elapsed) /
           static_cast<float>(HOME_CAROUSEL_ANIMATION_MS);
}

float ease_out(float progress)
{
    const float remaining = 1.0f - progress;
    return 1.0f - remaining * remaining * remaining;
}

template <typename Display>
void draw_home_icon(Display& canvas, int cx, int cy, int size,
                    HomeCarouselIcon icon, uint16_t color)
{
    const float scale = static_cast<float>(size) /
                        static_cast<float>(CURRENT_ICON_SIZE);
    const int r = static_cast<int>(0.5f + 22.0f * scale);
    const int small = static_cast<int>(0.5f + 3.0f * scale);

    switch (icon) {
        case HomeCarouselIcon::Settings:
            canvas.drawCircle(cx, cy, r, color);
            canvas.fillCircle(cx, cy, small, color);
            break;

        case HomeCarouselIcon::Gravity:
            canvas.fillCircle(cx, cy, r, color);
            break;

        case HomeCarouselIcon::Science: {
            const int w = static_cast<int>(0.5f + 42.0f * scale);
            const int h = static_cast<int>(0.5f + 30.0f * scale);
            canvas.drawRoundRect(cx - w / 2, cy - h / 2, w, h,
                                 max(3, size / 10), color);
            canvas.drawFastHLine(cx - w / 3, cy - h / 5,
                                 2 * w / 3, color);
            canvas.fillCircle(cx - w / 5, cy + h / 5,
                              max(2, size / 14), color);
            canvas.fillCircle(cx + w / 5, cy + h / 5,
                              max(2, size / 14), color);
            break;
        }

        case HomeCarouselIcon::Reminder: {
            canvas.drawRoundRect(cx - static_cast<int>(18 * scale), cy - static_cast<int>(20 * scale),
                                 static_cast<int>(36 * scale), static_cast<int>(40 * scale),
                                 max(3, size / 10), color);
            canvas.drawFastHLine(cx - static_cast<int>(10 * scale), cy - static_cast<int>(6 * scale),
                                 static_cast<int>(20 * scale), color);
            canvas.drawFastHLine(cx - static_cast<int>(10 * scale), cy + static_cast<int>(5 * scale),
                                 static_cast<int>(20 * scale), color);
            break;
        }

        case HomeCarouselIcon::Radio: {
            const int body_w = static_cast<int>(40 * scale);
            const int body_h = static_cast<int>(28 * scale);
            canvas.drawRoundRect(cx - body_w / 2, cy - body_h / 2,
                                 body_w, body_h, max(3, size / 12), color);
            canvas.drawLine(cx - body_w / 3, cy - body_h / 2,
                            cx + body_w / 4, cy - body_h / 2 - static_cast<int>(13 * scale), color);
            canvas.fillCircle(cx + static_cast<int>(10 * scale), cy,
                              max(3, static_cast<int>(5 * scale)), color);
            canvas.drawFastHLine(cx - static_cast<int>(14 * scale), cy - static_cast<int>(4 * scale),
                                 static_cast<int>(13 * scale), color);
            canvas.drawFastHLine(cx - static_cast<int>(14 * scale), cy + static_cast<int>(4 * scale),
                                 static_cast<int>(13 * scale), color);
            break;
        }

        case HomeCarouselIcon::Music: {
            const int stem_h = static_cast<int>(31 * scale);
            const int beam_w = static_cast<int>(20 * scale);
            const int note_r = max(3, static_cast<int>(6 * scale));
            const int left_x = cx - static_cast<int>(9 * scale);
            const int right_x = cx + static_cast<int>(11 * scale);
            const int top_y = cy - static_cast<int>(16 * scale);
            canvas.drawFastVLine(left_x, top_y, stem_h, color);
            canvas.drawFastVLine(right_x, top_y - static_cast<int>(4 * scale), stem_h, color);
            canvas.drawLine(left_x, top_y, right_x, top_y - static_cast<int>(4 * scale), color);
            canvas.drawLine(left_x, top_y + static_cast<int>(5 * scale),
                            right_x, top_y + static_cast<int>(1 * scale), color);
            canvas.fillCircle(left_x - note_r / 2, cy + static_cast<int>(15 * scale), note_r, color);
            canvas.fillCircle(right_x - note_r / 2, cy + static_cast<int>(11 * scale), note_r, color);
            break;
        }

        case HomeCarouselIcon::Gemini: {
            // A generic four-point sparkle with a small companion star.
            const int outer = max(6, static_cast<int>(0.5f + 22.0f * scale));
            const int inner = max(2, static_cast<int>(0.5f + 5.0f * scale));
            const int x = cx - static_cast<int>(4.0f * scale);
            const int y = cy + static_cast<int>(3.0f * scale);
            canvas.fillTriangle(x, y - outer, x - inner, y, x + inner, y, color);
            canvas.fillTriangle(x, y + outer, x - inner, y, x + inner, y, color);
            canvas.fillTriangle(x - outer, y, x, y - inner, x, y + inner, color);
            canvas.fillTriangle(x + outer, y, x, y - inner, x, y + inner, color);
            const int small = max(3, static_cast<int>(0.5f + 8.0f * scale));
            const int thin = max(1, static_cast<int>(0.5f + 2.0f * scale));
            const int sx = cx + static_cast<int>(16.0f * scale);
            const int sy = cy - static_cast<int>(15.0f * scale);
            canvas.fillTriangle(sx, sy - small, sx - thin, sy, sx + thin, sy, color);
            canvas.fillTriangle(sx, sy + small, sx - thin, sy, sx + thin, sy, color);
            canvas.fillTriangle(sx - small, sy, sx, sy - thin, sx, sy + thin, color);
            canvas.fillTriangle(sx + small, sy, sx, sy - thin, sx, sy + thin, color);
            break;
        }

        case HomeCarouselIcon::Racer: {
            const int wheel = max(3, static_cast<int>(0.5f + 4.0f * scale));
            const int body_w = static_cast<int>(0.5f + 38.0f * scale);
            const int body_h = static_cast<int>(0.5f + 18.0f * scale);
            canvas.fillRoundRect(cx - body_w / 2, cy - body_h / 3,
                                 body_w, body_h, max(3, size / 10), color);
            canvas.fillTriangle(cx - body_w / 4, cy - body_h / 3,
                                cx - body_w / 8, cy - static_cast<int>(16.0f * scale),
                                cx + body_w / 5, cy - body_h / 3, color);
            canvas.fillCircle(cx - static_cast<int>(body_w * 0.28f),
                              cy + body_h / 2, wheel, TFT_BLACK);
            canvas.fillCircle(cx + static_cast<int>(body_w * 0.28f),
                              cy + body_h / 2, wheel, TFT_BLACK);
            canvas.drawFastHLine(cx - static_cast<int>(body_w * 0.32f),
                                 cy - static_cast<int>(body_h * 0.05f),
                                 static_cast<int>(body_w * 0.64f), TFT_CYAN);
            break;
        }

        case HomeCarouselIcon::Starship: {
            // Original icon (plan section 6.2): triangular-nosed hull with
            // two swept wings and an engine flare, plus two small four-point
            // stars -- distinct silhouette from Racer's car so it reads at
            // both the 80px center slot and the 48px side slot.
            const int hull_h = static_cast<int>(0.5f + 34.0f * scale);
            const int hull_w = static_cast<int>(0.5f + 16.0f * scale);
            const int wing_w = static_cast<int>(0.5f + 30.0f * scale);
            const int nose_y = cy - hull_h / 2;
            const int tail_y = cy + hull_h / 2;

            // Hull: nose triangle + tail rectangle.
            canvas.fillTriangle(cx, nose_y, cx - hull_w / 2, cy, cx + hull_w / 2, cy, color);
            canvas.fillRect(cx - hull_w / 2, cy, hull_w, hull_h / 2, color);

            // Swept wings.
            canvas.fillTriangle(cx - hull_w / 2, cy, cx - wing_w / 2, tail_y,
                                cx - hull_w / 2, tail_y, color);
            canvas.fillTriangle(cx + hull_w / 2, cy, cx + wing_w / 2, tail_y,
                                cx + hull_w / 2, tail_y, color);

            // Engine flare (warm accent, always present regardless of focus
            // color so the silhouette keeps a third color at both scales).
            canvas.fillTriangle(cx - static_cast<int>(3.0f * scale), tail_y,
                                cx + static_cast<int>(3.0f * scale), tail_y,
                                cx, tail_y + static_cast<int>(9.0f * scale), TFT_ORANGE);

            // Two four-point stars, offset above/beside the hull.
            const int star_r = max(2, static_cast<int>(0.5f + 4.0f * scale));
            const int star1_x = cx - static_cast<int>(20.0f * scale);
            const int star1_y = cy - static_cast<int>(16.0f * scale);
            const int star2_x = cx + static_cast<int>(18.0f * scale);
            const int star2_y = cy - static_cast<int>(6.0f * scale);
            for (int s = 0; s < 2; s++) {
                const int sx = s == 0 ? star1_x : star2_x;
                const int sy = s == 0 ? star1_y : star2_y;
                canvas.drawFastHLine(sx - star_r, sy, star_r * 2 + 1, TFT_YELLOW);
                canvas.drawFastVLine(sx, sy - star_r, star_r * 2 + 1, TFT_YELLOW);
            }
            break;
        }
    }
}

template <typename Display>
void draw_home_item(Display& canvas, int cx, int size,
                    const HomeCarouselItem& item)
{
    const int left = cx - size / 2;
    const int top = ICON_CENTER_Y - size / 2;
    const bool selected = size >= (CURRENT_ICON_SIZE + SIDE_ICON_SIZE) / 2;
    const uint16_t card_color = selected ? CARD_SELECTED : CARD_SIDE;
    const uint16_t icon_color = selected ? ICON_SELECTED : ICON_SIDE;

    canvas.fillRoundRect(left, top, size, size, max(6, size / 8), card_color);
    draw_home_icon(canvas, cx, ICON_CENTER_Y, size, item.icon, icon_color);
}

template <typename Display>
void draw_title(Display& canvas, int index)
{
    char title[32];
    const char* source = s_items[normalize_index(index)].title;
    const size_t source_len = strlen(source);
    strncpy(title, source, sizeof(title) - 1);
    title[sizeof(title) - 1] = '\0';

    if (canvas.textWidth(title) > TITLE_MAX_WIDTH) {
        title[0] = '\0';
        for (size_t keep = source_len; keep > 0; keep--) {
            if (keep + 3 >= sizeof(title)) continue;
            memcpy(title, source, keep);
            memcpy(title + keep, "...", 4);
            if (canvas.textWidth(title) <= TITLE_MAX_WIDTH) break;
        }
        if (title[0] == '\0') strcpy(title, "...");
    }

    const int width = canvas.textWidth(title);
    canvas.setTextSize(1);
    canvas.setTextColor(TFT_WHITE, TFT_BLACK);
    canvas.setCursor(max(0, (SCREEN_W - width) / 2), TITLE_Y);
    canvas.print(title);
}

template <typename Display>
void draw_page_dots(Display& canvas, int selected_index)
{
    const int first_x = CENTER_X - (HOME_CAROUSEL_ITEM_COUNT - 1) * 5;
    for (int i = 0; i < HOME_CAROUSEL_ITEM_COUNT; i++) {
        const int x = first_x + i * 10;
        if (i == normalize_index(selected_index)) {
            canvas.fillCircle(x, DOT_Y, 3, TFT_CYAN);
        } else {
            canvas.drawCircle(x, DOT_Y, 3, TFT_DARKGREY);
        }
    }
}

template <typename Display>
void draw_footer(Display& canvas)
{
    canvas.fillRect(0, FOOTER_Y, SCREEN_W, 14, TFT_BLACK);
    canvas.drawFastHLine(0, FOOTER_Y, SCREEN_W, TFT_DARKGREY);
    canvas.setTextSize(1);
    canvas.setTextColor(TFT_DARKGREY, TFT_BLACK);
    canvas.setCursor(4, FOOTER_Y + 3);
    canvas.print("SWIPE/BOOT: move  KEY: open");
}

template <typename Display>
void draw_status_corners(Display& canvas)
{
    const core::TimeManager& clock = home_status_time();
    canvas.setTextSize(1);
    canvas.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    canvas.setCursor(4, 4);
    canvas.print(clock.isSynced() ? clock.getFormattedTime() : "--:--:--");

    const core::WeatherData& weather = home_status_weather();
    char weather_text[24];
    if (weather.synced) {
        snprintf(weather_text, sizeof(weather_text), "%dC %s", weather.tempC, weather.condition);
    } else {
        strcpy(weather_text, "--C");
    }
    const int width = canvas.textWidth(weather_text);
    canvas.setCursor(max(0, SCREEN_W - width - 4), 4);
    canvas.print(weather_text);
}

template <typename Display>
void render_frame(Display& canvas, int focus_index, uint32_t now_ms)
{
    canvas.fillScreen(TFT_BLACK);
    canvas.setTextSize(1);
    draw_status_corners(canvas);

    int title_index = normalize_index(focus_index);
    if (!s_active) {
        const int previous = home_carousel_previous_index(focus_index);
        const int next = home_carousel_next_index(focus_index);
        draw_home_item(canvas, CENTER_X - SLOT_OFFSET_X, SIDE_ICON_SIZE,
                       s_items[previous]);
        draw_home_item(canvas, CENTER_X, CURRENT_ICON_SIZE, s_items[title_index]);
        draw_home_item(canvas, CENTER_X + SLOT_OFFSET_X, SIDE_ICON_SIZE,
                       s_items[next]);
    } else {
        const float progress = ease_out(animation_progress(now_ms));
        title_index = progress < 0.5f ? s_from_index : s_to_index;
        const int first_slot = s_direction > 0 ? -1 : -2;

        for (int slot = first_slot; slot <= first_slot + 3; slot++) {
            int item_index = 0;
            if (s_direction > 0) {
                item_index = slot == -1
                                 ? home_carousel_previous_index(s_from_index)
                                 : slot == 0
                                       ? s_from_index
                                       : slot == 1
                                             ? s_to_index
                                             : home_carousel_next_index(s_to_index);
            } else {
                item_index = slot == -2
                                 ? home_carousel_previous_index(s_to_index)
                                 : slot == -1
                                       ? s_to_index
                                       : slot == 0
                                             ? s_from_index
                                             : home_carousel_next_index(s_from_index);
            }

            const float x = static_cast<float>(CENTER_X + slot * SLOT_OFFSET_X) -
                            static_cast<float>(s_direction * SLOT_OFFSET_X) * progress;
            float distance = fabsf(x - static_cast<float>(CENTER_X)) /
                             static_cast<float>(SLOT_OFFSET_X);
            if (distance > 1.0f) distance = 1.0f;
            const int size = SIDE_ICON_SIZE + static_cast<int>(
                (CURRENT_ICON_SIZE - SIDE_ICON_SIZE) * (1.0f - distance) + 0.5f);
            draw_home_item(canvas, static_cast<int>(x + 0.5f), size, s_items[item_index]);
        }
    }

    draw_title(canvas, title_index);
    draw_page_dots(canvas, title_index);
    draw_footer(canvas);
}

void ensure_sprite_buffers()
{
    if (s_sprite_attempted) return;
    s_sprite_attempted = true;

    s_sprite_a.setColorDepth(16);
    s_sprite_b.setColorDepth(16);
    s_sprite_a.setPsram(true);
    s_sprite_b.setPsram(true);

    const bool first_ok = s_sprite_a.createSprite(SCREEN_W, SCREEN_H) != nullptr;
    const bool second_ok = first_ok &&
                           s_sprite_b.createSprite(SCREEN_W, SCREEN_H) != nullptr;
    if (!first_ok || !second_ok) {
        s_sprite_a.deleteSprite();
        s_sprite_b.deleteSprite();
        Serial.println("[home] PSRAM sprite unavailable; using direct draw fallback");
        return;
    }

    s_sprite_ready = true;
    Serial.println("[home] PSRAM double buffer ready: 240x240 RGB565 x2");
}

}  // namespace

const HomeCarouselItem* home_carousel_items()
{
    return s_items;
}

int home_carousel_next_index(int index)
{
    return normalize_index(index + 1);
}

int home_carousel_previous_index(int index)
{
    return normalize_index(index - 1);
}

void home_carousel_set_focus(int index)
{
    s_selected_index = normalize_index(index);
    s_visual_index = s_selected_index;
    s_from_index = s_selected_index;
    s_to_index = s_selected_index;
    s_active = false;
    clear_pending();
    s_initialized = true;
}

void home_carousel_stop(int index)
{
    home_carousel_set_focus(index);
}

int home_carousel_navigate(int current_index, int direction, uint32_t now_ms)
{
    direction = direction >= 0 ? 1 : -1;
    if (!s_initialized) home_carousel_set_focus(current_index);

    if (!s_active && s_selected_index != normalize_index(current_index)) {
        home_carousel_set_focus(current_index);
    }

    if (s_active && s_pending_count >= HOME_CAROUSEL_MAX_PENDING) {
        return s_selected_index;
    }

    s_selected_index = move_index(s_selected_index, direction);
    if (s_active) {
        enqueue_direction(direction);
    } else {
        start_transition(s_visual_index, s_selected_index, direction, now_ms);
    }
    return s_selected_index;
}

bool home_carousel_active()
{
    return s_active;
}

bool home_carousel_tick(uint32_t now_ms)
{
    if (!s_active) return false;

    const uint32_t elapsed = now_ms - s_started_ms;
    const bool finished = elapsed >= HOME_CAROUSEL_ANIMATION_MS;
    if (!finished && now_ms - s_last_frame_ms < HOME_CAROUSEL_FRAME_MS) {
        return false;
    }
    s_last_frame_ms = now_ms;

    if (!finished) return true;

    s_visual_index = s_to_index;
    const int direction = dequeue_direction();
    if (direction != 0) {
        start_transition(s_visual_index,
                         move_index(s_visual_index, direction), direction, now_ms);
    } else {
        s_selected_index = s_visual_index;
        s_active = false;
    }
    return true;
}

void home_carousel_render(int focus_index)
{
    if (!s_initialized) home_carousel_set_focus(focus_index);
    if (!s_active && s_selected_index != normalize_index(focus_index)) {
        home_carousel_set_focus(focus_index);
    }

    ensure_sprite_buffers();
    const uint32_t now_ms = millis();
    if (s_sprite_ready) {
        LGFX_Sprite& frame = s_frame_index == 0 ? s_sprite_a : s_sprite_b;
        render_frame(frame, s_selected_index, now_ms);
        frame.pushSprite(0, 0);
        s_frame_index ^= 1;
    } else {
        render_frame(lcd, s_selected_index, now_ms);
    }
}

HomeCarouselHit home_carousel_hit_test(uint16_t x, uint16_t y)
{
    constexpr int current_left = CENTER_X - CURRENT_ICON_SIZE / 2;
    constexpr int current_right = CENTER_X + CURRENT_ICON_SIZE / 2;
    constexpr int side_top = ICON_CENTER_Y - SIDE_ICON_SIZE / 2;
    constexpr int side_bottom = ICON_CENTER_Y + SIDE_ICON_SIZE / 2;

    if (x >= current_left && x < current_right &&
        y >= ICON_CENTER_Y - CURRENT_ICON_SIZE / 2 &&
        y <= ICON_CENTER_Y + CURRENT_ICON_SIZE / 2) {
        return HomeCarouselHit::Current;
    }
    if (x < current_left - 2 && y >= side_top && y <= side_bottom) {
        return HomeCarouselHit::Previous;
    }
    if (x > current_right + 2 && y >= side_top && y <= side_bottom) {
        return HomeCarouselHit::Next;
    }
    if (x >= 16 && x <= SCREEN_W - 16 && y >= TITLE_Y - 4 && y <= TITLE_Y + 12) {
        return HomeCarouselHit::Current;
    }
    return HomeCarouselHit::None;
}
