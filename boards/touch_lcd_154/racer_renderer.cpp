#include "racer_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "display.h"

namespace {

constexpr int kScreenWidth = 240;
constexpr int kScreenHeight = 240;
constexpr int kDrawDistance = 96;
constexpr float kCameraDepth = 0.86f;
constexpr float kCameraHeight = 1700.0f;
constexpr float kRoadWorldHalfWidth = 2000.0f;
constexpr float kRumbleWidthRatio = 0.13f;
constexpr int kMapX = 168;
constexpr int kMapY = 28;
constexpr int kMapWidth = 64;
constexpr int kMapHeight = 45;
constexpr int kDialCenterX = 38;
constexpr int kDialCenterY = 205;
constexpr int kDialRadius = 29;

int clamp_int(int value, int low, int high)
{
    return std::max(low, std::min(value, high));
}

float clamp_float(float value, float low, float high)
{
    return std::max(low, std::min(value, high));
}

struct DialTick {
    int x0;
    int y0;
    int x1;
    int y1;
};

// Precomputed half-circle tick coordinates. The pointer is the only dial
// geometry that changes per frame.
constexpr DialTick kDialTicks[] = {
    {10, 205, 13, 194}, {13, 190, 20, 184}, {23, 180, 29, 176},
    {35, 176, 38, 176}, {47, 180, 53, 184}, {56, 190, 63, 194},
    {60, 205, 63, 205},
};

void format_time(char* buffer, size_t capacity, uint32_t time_ms)
{
    if (time_ms == 0) {
        std::snprintf(buffer, capacity, "--:--.-");
        return;
    }
    const uint32_t minutes = time_ms / 60000U;
    const uint32_t seconds = (time_ms / 1000U) % 60U;
    const uint32_t tenths = (time_ms % 1000U) / 100U;
    std::snprintf(buffer, capacity, "%02lu:%02lu.%lu",
                  static_cast<unsigned long>(minutes),
                  static_cast<unsigned long>(seconds),
                  static_cast<unsigned long>(tenths));
}

}  // namespace

RacerRenderer::RacerRenderer()
    : _sprite(&lcd), _traffic_projection_count(0), _sprite_attempted(false),
      _sprite_ready(false)
{
}

bool RacerRenderer::begin()
{
    if (_sprite_attempted) return _sprite_ready;
    _sprite_attempted = true;
    _sprite.setColorDepth(16);
    _sprite.setPsram(true);
    if (_sprite.createSprite(kScreenWidth, kScreenHeight) == nullptr) {
        Serial.println("[racer] PSRAM sprite unavailable; using direct draw fallback");
        return false;
    }
    _sprite_ready = true;
    Serial.println("[racer] PSRAM sprite ready: 240x240 RGB565");
    return true;
}

void RacerRenderer::end()
{
    if (_sprite_ready) _sprite.deleteSprite();
    _sprite_ready = false;
    _sprite_attempted = false;
}

void RacerRenderer::render(const racer::RacerGame& game, bool remote_active, bool show_hud)
{
    if (_sprite_ready) {
        draw_scene(_sprite, game, remote_active, show_hud);
        _sprite.pushSprite(0, 0);
    } else {
        draw_scene(lcd, game, remote_active, show_hud);
    }
}

void RacerRenderer::render_results(const racer::RacerGame& game,
                                   const racer::RacerRankings& rankings,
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
void RacerRenderer::draw_scene(Canvas& canvas, const racer::RacerGame& game,
                               bool remote_active, bool show_hud)
{
    const int width = canvas.width();
    const int height = canvas.height();
    const float horizon = static_cast<float>(height) * 0.32f;
    canvas.fillRect(0, 0, width, static_cast<int>(horizon), TFT_SKYBLUE);
    canvas.fillRect(0, static_cast<int>(horizon), width,
                    height - static_cast<int>(horizon), TFT_DARKGREEN);
    canvas.fillRect(0, 18, width, 10, TFT_CYAN);
    canvas.fillTriangle(0, static_cast<int>(horizon) + 8, 46,
                        static_cast<int>(horizon) - 26, 92,
                        static_cast<int>(horizon) + 8, TFT_DARKGREY);
    canvas.fillTriangle(65, static_cast<int>(horizon) + 8, 126,
                        static_cast<int>(horizon) - 35, 185,
                        static_cast<int>(horizon) + 8, TFT_DARKGREY);
    canvas.fillTriangle(155, static_cast<int>(horizon) + 8, 210,
                        static_cast<int>(horizon) - 20, 260,
                        static_cast<int>(horizon) + 8, TFT_DARKGREY);

    const float segment_position = std::fmod(game.distance(), racer::kSegmentLength);
    const size_t current_segment = static_cast<size_t>(game.distance() /
                                                        racer::kSegmentLength);
    const float camera_y = game.track().height_at_distance(game.distance());
    float curve_offset = 0.0f;
    float curve_velocity = 0.0f;

    for (int i = 0; i < kDrawDistance; ++i) {
        const size_t track_index = current_segment + static_cast<size_t>(i);
        const racer::TrackSegment& segment = game.track().segment(track_index);
        curve_velocity += segment.curve;
        curve_offset += curve_velocity;
        const float z = std::max(1.0f, (static_cast<float>(i) + 1.0f) *
                                      racer::kSegmentLength - segment_position);
        const float scale = kCameraDepth / z;
        const float segment_y = game.track().height_at_distance(game.distance() + z);
        _projection[i].y = std::min(static_cast<float>(height),
            horizon + (kCameraHeight + camera_y - segment_y) * scale);
        _projection[i].center = static_cast<float>(width) * 0.5f +
                                curve_offset * scale * kRoadWorldHalfWidth;
        _projection[i].road_half_width = scale * kRoadWorldHalfWidth;
        _projection[i].track_index = track_index;
    }

    _traffic_projection_count = 0;
    const float max_visible_z = static_cast<float>(kDrawDistance) *
                                racer::kSegmentLength - segment_position;
    for (size_t i = 0; i < racer::kTrafficCarCount; ++i) {
        const racer::TrafficCar& car = game.traffic(i);
        const float z = game.track().forward_distance(game.distance(), car.distance);
        if (z < 1.0f || z >= max_visible_z || _traffic_projection_count >= racer::kTrafficCarCount) {
            continue;
        }
        const int slot = static_cast<int>((z + segment_position) / racer::kSegmentLength);
        if (slot < 0 || slot >= kDrawDistance) continue;
        const Projection near_edge = slot == 0
            ? Projection{static_cast<float>(height), static_cast<float>(width) * 0.5f,
                         _projection[0].road_half_width * 1.2f, current_segment}
            : _projection[slot - 1];
        const Projection& far_edge = _projection[slot];
        const float near_z = slot == 0 ? 0.0f : static_cast<float>(slot) *
                                                racer::kSegmentLength - segment_position;
        const float far_z = static_cast<float>(slot + 1) * racer::kSegmentLength -
                            segment_position;
        const float t = clamp_float((z - near_z) / std::max(0.001f, far_z - near_z), 0.0f, 1.0f);
        TrafficProjection& projection = _traffic_projection[_traffic_projection_count++];
        projection.z = z;
        projection.y = near_edge.y + (far_edge.y - near_edge.y) * t;
        projection.center = near_edge.center + (far_edge.center - near_edge.center) * t +
                            car.lane * (near_edge.road_half_width +
                                        (far_edge.road_half_width - near_edge.road_half_width) * t) * 0.72f;
        projection.scale = kCameraDepth / std::max(1.0f, z);
        projection.segment_slot = slot;
        projection.color = car.color;
    }
    for (uint8_t i = 0; i < _traffic_projection_count; ++i) {
        for (uint8_t j = static_cast<uint8_t>(i + 1); j < _traffic_projection_count; ++j) {
            if (_traffic_projection[i].z < _traffic_projection[j].z) {
                const TrafficProjection swap = _traffic_projection[i];
                _traffic_projection[i] = _traffic_projection[j];
                _traffic_projection[j] = swap;
            }
        }
    }

    for (int i = kDrawDistance - 1; i >= 0; --i) {
        const Projection& far_edge = _projection[i];
        const Projection near_edge = i == 0
            ? Projection{static_cast<float>(height), static_cast<float>(width) * 0.5f,
                         _projection[i].road_half_width * 1.2f, far_edge.track_index}
            : _projection[i - 1];
        draw_band(canvas, far_edge, near_edge, width, height,
                  (far_edge.track_index & 1U) == 0U, !game.on_road());
        draw_scenery(canvas, near_edge, far_edge.track_index);
        for (uint8_t j = 0; j < _traffic_projection_count; ++j) {
            if (_traffic_projection[j].segment_slot == i) {
                draw_traffic(canvas, _traffic_projection[j]);
            }
        }
    }
    draw_player(canvas, width, height, game.player_x());
    draw_hud(canvas, game, remote_active, show_hud);
}

template <typename Canvas>
void RacerRenderer::draw_band(Canvas& canvas, const Projection& far_edge,
                              const Projection& near_edge, int width, int height,
                              bool center_line, bool off_road)
{
    const float top = clamp_float(std::min(far_edge.y, near_edge.y), 0.0f,
                                  static_cast<float>(height));
    const float bottom = clamp_float(std::max(far_edge.y, near_edge.y), 0.0f,
                                     static_cast<float>(height));
    const int top_pixel = clamp_int(static_cast<int>(std::ceil(top)), 0, height - 1);
    const int bottom_pixel = clamp_int(static_cast<int>(std::floor(bottom)), 0, height - 1);
    if (bottom_pixel < top_pixel) return;
    const uint16_t grass = (far_edge.track_index & 1U) ? TFT_GREEN : TFT_DARKGREEN;
    const uint16_t rumble = off_road ? TFT_ORANGE :
        ((far_edge.track_index & 1U) ? TFT_WHITE : TFT_RED);
    canvas.fillRect(0, top_pixel, width, bottom_pixel - top_pixel + 1, grass);
    const float span = std::max(0.001f, bottom - top);
    for (int y = top_pixel; y <= bottom_pixel; ++y) {
        const float t = clamp_float((static_cast<float>(y) - top) / span, 0.0f, 1.0f);
        const float center = far_edge.center + (near_edge.center - far_edge.center) * t;
        const float road_half = far_edge.road_half_width +
                                 (near_edge.road_half_width - far_edge.road_half_width) * t;
        const float rumble_half = road_half * (1.0f + kRumbleWidthRatio);
        const int rumble_left = clamp_int(static_cast<int>(center - rumble_half), 0, width - 1);
        const int rumble_right = clamp_int(static_cast<int>(center + rumble_half), 0, width - 1);
        const int road_left = clamp_int(static_cast<int>(center - road_half), 0, width - 1);
        const int road_right = clamp_int(static_cast<int>(center + road_half), 0, width - 1);
        if (rumble_right >= rumble_left) {
            canvas.drawFastHLine(rumble_left, y, rumble_right - rumble_left + 1, rumble);
        }
        if (road_right >= road_left) {
            canvas.drawFastHLine(road_left, y, road_right - road_left + 1, TFT_DARKGREY);
        }
        if (center_line && road_half > 4.0f) {
            const int line_half = std::max(1, static_cast<int>(road_half * 0.025f));
            const int line_left = clamp_int(static_cast<int>(center) - line_half, 0, width - 1);
            const int line_right = clamp_int(static_cast<int>(center) + line_half, 0, width - 1);
            canvas.drawFastHLine(line_left, y, line_right - line_left + 1, TFT_YELLOW);
        }
    }
}

template <typename Canvas>
void RacerRenderer::draw_traffic(Canvas& canvas, const TrafficProjection& projection)
{
    const float size = clamp_float(projection.scale / (kCameraDepth / 20.0f), 0.18f, 1.0f);
    const int half_width = std::max(2, static_cast<int>(7.0f * size));
    const int body_height = std::max(3, static_cast<int>(9.0f * size));
    const int center_x = clamp_int(static_cast<int>(projection.center), 0, kScreenWidth - 1);
    const int bottom_y = clamp_int(static_cast<int>(projection.y), 0, kScreenHeight - 1);
    const uint16_t color = projection.color == 0 ? TFT_CYAN : projection.color;
    canvas.fillRect(center_x - half_width, bottom_y - body_height,
                    half_width * 2 + 1, body_height, color);
    if (size > 0.35f) {
        const int cabin_width = std::max(2, half_width - 2);
        const int cabin_height = std::max(2, body_height / 2);
        canvas.fillRect(center_x - cabin_width, bottom_y - body_height - cabin_height + 1,
                        cabin_width * 2 + 1, cabin_height, TFT_BLACK);
    }
}

template <typename Canvas>
void RacerRenderer::draw_scenery(Canvas& canvas, const Projection& near_edge, size_t track_index)
{
    const int y = clamp_int(static_cast<int>(near_edge.y), 0, kScreenHeight - 1);
    const int tree_size = clamp_int(static_cast<int>(near_edge.road_half_width * 0.18f), 3, 20);
    if (track_index % 13U == 4U) {
        const int x = clamp_int(static_cast<int>(near_edge.center - near_edge.road_half_width * 1.55f),
                                4, kScreenWidth - 5);
        canvas.fillRect(x - 1, y - tree_size, 3, tree_size, TFT_BROWN);
        canvas.fillCircle(x, y - tree_size, std::max(3, tree_size / 2), TFT_GREEN);
    }
    if (track_index % 17U == 9U) {
        const int x = clamp_int(static_cast<int>(near_edge.center + near_edge.road_half_width * 1.45f),
                                4, kScreenWidth - 5);
        canvas.fillRect(x - 1, y - tree_size, 3, tree_size, TFT_BROWN);
        canvas.fillCircle(x, y - tree_size, std::max(3, tree_size / 2), TFT_DARKGREEN);
    }
    if (track_index % 29U == 7U) {
        const int x = clamp_int(static_cast<int>(near_edge.center - near_edge.road_half_width * 1.32f),
                                4, kScreenWidth - 5);
        canvas.fillRect(x, y - tree_size * 2, 2, tree_size * 2, TFT_LIGHTGREY);
        canvas.fillRect(x - 4, y - tree_size * 2, 10, 5, TFT_YELLOW);
    }
}

template <typename Canvas>
void RacerRenderer::draw_player(Canvas& canvas, int width, int height, float player_x)
{
    const int center_x = clamp_int(static_cast<int>(width * 0.5f + player_x * 58.0f), 12, width - 12);
    const int bottom_y = height - 3;
    canvas.fillRect(center_x - 10, bottom_y - 10, 20, 10, TFT_RED);
    canvas.fillRect(center_x - 7, bottom_y - 14, 14, 5, TFT_ORANGE);
    canvas.fillRect(center_x - 5, bottom_y - 12, 10, 3, TFT_CYAN);
    canvas.fillRect(center_x - 12, bottom_y - 6, 3, 7, TFT_BLACK);
    canvas.fillRect(center_x + 9, bottom_y - 6, 3, 7, TFT_BLACK);
    canvas.drawFastHLine(center_x - 8, bottom_y - 1, 16, TFT_YELLOW);
}

template <typename Canvas>
void RacerRenderer::draw_hud(Canvas& canvas, const racer::RacerGame& game,
                             bool remote_active, bool show_hud)
{
    canvas.setFont(&fonts::Font0);
    canvas.setTextSize(1);
    if (show_hud) {
        char top_line[64];
        char time_text[16];
        format_time(time_text, sizeof(time_text), game.total_time_ms());
        std::snprintf(top_line, sizeof(top_line), "L%u/%u %s  S%05lu",
                      static_cast<unsigned>(std::min<uint8_t>(racer::kRaceLaps,
                                                               static_cast<uint8_t>(game.completed_laps() + 1))),
                      static_cast<unsigned>(racer::kRaceLaps), time_text,
                      static_cast<unsigned long>(game.score()));
        canvas.fillRect(0, 0, kScreenWidth, 24, TFT_BLACK);
        canvas.setTextColor(TFT_WHITE, TFT_BLACK);
    canvas.drawString(top_line, 3, 3);
        canvas.setTextColor(remote_active ? TFT_CYAN : TFT_LIGHTGREY, TFT_BLACK);
        canvas.drawString(remote_active ? "REMOTE" : "LOCAL", 184, 3);
        if (!game.on_road()) {
            canvas.setTextColor(TFT_ORANGE, TFT_BLACK);
        canvas.drawString("OFFROAD", 3, 14);
    }
    if (game.state() == racer::RacerState::Countdown) {
        canvas.fillRect(78, 88, 84, 28, TFT_BLACK);
        canvas.setTextColor(TFT_YELLOW, TFT_BLACK);
        canvas.drawString("COUNTDOWN", 83, 98);
    }
    }
    draw_map(canvas, game);
    draw_speed_dial(canvas, game);
    const int drift_width = 50;
    const int drift_value = static_cast<int>(game.drift_charge_percent() * drift_width / 100U);
    canvas.drawRect(181, 205, drift_width + 4, 9, TFT_DARKGREY);
    canvas.fillRect(183, 207, drift_value, 5, game.boost_remaining() > 0.0f ? TFT_YELLOW : TFT_CYAN);
    canvas.setTextColor(game.boost_remaining() > 0.0f ? TFT_YELLOW : TFT_LIGHTGREY, TFT_BLACK);
    canvas.drawString(game.boost_remaining() > 0.0f ? "BOOST" : "DRIFT", 185, 217);
}

template <typename Canvas>
void RacerRenderer::draw_map(Canvas& canvas, const racer::RacerGame& game)
{
    canvas.fillRect(kMapX, kMapY, kMapWidth, kMapHeight, TFT_BLACK);
    canvas.drawRect(kMapX, kMapY, kMapWidth, kMapHeight, TFT_DARKGREY);
    const racer::RacerTrack& track = game.track();
    for (size_t i = 0; i < track.map_point_count(); ++i) {
        const racer::MapPoint& a = track.map_point(i);
        const racer::MapPoint& b = track.map_point(i + 1);
        const int ax = kMapX + kMapWidth / 2 + static_cast<int>(a.x * (kMapWidth - 10) * 0.5f);
        const int ay = kMapY + kMapHeight / 2 + static_cast<int>(a.y * (kMapHeight - 8) * 0.5f);
        const int bx = kMapX + kMapWidth / 2 + static_cast<int>(b.x * (kMapWidth - 10) * 0.5f);
        const int by = kMapY + kMapHeight / 2 + static_cast<int>(b.y * (kMapHeight - 8) * 0.5f);
        canvas.drawLine(ax, ay, bx, by, TFT_DARKGREY);
    }
    const size_t player_point = track.map_point_for_distance(game.distance());
    const racer::MapPoint& player = track.map_point(player_point);
    const int px = kMapX + kMapWidth / 2 + static_cast<int>(player.x * (kMapWidth - 10) * 0.5f);
    const int py = kMapY + kMapHeight / 2 + static_cast<int>(player.y * (kMapHeight - 8) * 0.5f);
    canvas.fillCircle(px, py, 2, TFT_YELLOW);
    for (size_t i = 0; i < racer::kTrafficCarCount; ++i) {
        const size_t point_index = track.map_point_for_distance(game.traffic(i).distance);
        const racer::MapPoint& car = track.map_point(point_index);
        const int x = kMapX + kMapWidth / 2 + static_cast<int>(car.x * (kMapWidth - 10) * 0.5f);
        const int y = kMapY + kMapHeight / 2 + static_cast<int>(car.y * (kMapHeight - 8) * 0.5f);
        canvas.fillCircle(x, y, 1, TFT_RED);
    }
}

template <typename Canvas>
void RacerRenderer::draw_speed_dial(Canvas& canvas, const racer::RacerGame& game)
{
    canvas.drawCircle(kDialCenterX, kDialCenterY, kDialRadius, TFT_DARKGREY);
    canvas.drawCircle(kDialCenterX, kDialCenterY, kDialRadius - 2, TFT_DARKGREY);
    for (const DialTick& tick : kDialTicks) {
        canvas.drawLine(tick.x0, tick.y0, tick.x1, tick.y1, TFT_LIGHTGREY);
    }
    const float ratio = clamp_float(game.speed() / racer::kMaxBoostedSpeed, 0.0f, 1.0f);
    const float angle = 3.1415926f - ratio * 3.1415926f;
    const int needle_x = kDialCenterX + static_cast<int>(std::cos(angle) * (kDialRadius - 6));
    const int needle_y = kDialCenterY - static_cast<int>(std::sin(angle) * (kDialRadius - 6));
    canvas.drawLine(kDialCenterX, kDialCenterY, needle_x, needle_y,
                    game.boost_remaining() > 0.0f ? TFT_YELLOW : TFT_CYAN);
    canvas.fillCircle(kDialCenterX, kDialCenterY, 3, TFT_WHITE);
    char speed[16];
    std::snprintf(speed, sizeof(speed), "%03d", static_cast<int>(game.speed()));
    canvas.setTextColor(TFT_WHITE, TFT_BLACK);
    canvas.drawString(speed, 22, 211);
    canvas.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    canvas.drawString("km/h", 22, 222);
}

template <typename Canvas>
void RacerRenderer::draw_result_text(Canvas& canvas, const racer::RacerGame& game,
                                     const racer::RacerRankings& rankings,
                                     uint8_t current_rank)
{
    canvas.setFont(&fonts::Font0);
    canvas.setTextSize(1);
    canvas.setTextColor(TFT_CYAN, TFT_BLACK);
    canvas.drawString(game.state() == racer::RacerState::Ready ? "RACER READY" : "RACE RESULT",
                      game.state() == racer::RacerState::Ready ? 76 : 72, 5);
    canvas.setTextColor(TFT_WHITE, TFT_BLACK);
    if (game.state() == racer::RacerState::Ready) {
        char best[32];
        std::snprintf(best, sizeof(best), "BEST SCORE %lu",
                      rankings.size() > 0 ? static_cast<unsigned long>(rankings.at(0).score) : 0UL);
        canvas.setTextColor(TFT_WHITE, TFT_BLACK);
        canvas.drawString(best, 45, 45);
        canvas.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
        canvas.drawString("Tilt to drive", 69, 80);
        canvas.drawString("KEY / touch: start", 54, 98);
        canvas.drawString("hold: home", 83, 130);
        return;
    }

    /* Fixed 240x240 result layout. Font0 is 6x8 at text size 1; rows are
     * 13px apart, leaving a 5px gap between glyph boxes and keeping row ten
     * below y=217. */
    char line[64];
    char total[16];
    char best[16];
    format_time(total, sizeof(total), game.total_time_ms());
    format_time(best, sizeof(best), game.best_lap_ms());
    if (current_rank > 0) {
        std::snprintf(line, sizeof(line), "SCORE %lu  RANK #%02u",
                      static_cast<unsigned long>(game.score()),
                      static_cast<unsigned>(current_rank));
    } else {
        std::snprintf(line, sizeof(line), "SCORE %lu  RANK --",
                      static_cast<unsigned long>(game.score()));
    }
    canvas.drawString(line, 3, 22);
    std::snprintf(line, sizeof(line), "TIME %s  BEST %s", total, best);
    canvas.drawString(line, 3, 36);
    std::snprintf(line, sizeof(line), "HITS %02u", static_cast<unsigned>(game.collisions()));
    canvas.drawString(line, 3, 50);

    canvas.drawFastHLine(3, 71, kScreenWidth - 6, TFT_DARKGREY);
    canvas.setTextColor(TFT_CYAN, TFT_BLACK);
    canvas.drawString("TOP 10", 3, 78);
    for (uint8_t i = 0; i < racer::kRankingEntryCount; ++i) {
        const int y = 92 + static_cast<int>(i) * 13;
        canvas.setTextColor(i + 1 == current_rank ? TFT_YELLOW : TFT_WHITE, TFT_BLACK);
        if (i < rankings.size()) {
            const racer::RacerRunResult& result = rankings.at(i);
            char time_text[16];
            format_time(time_text, sizeof(time_text), result.total_time_ms);
            std::snprintf(line, sizeof(line), "#%02u  %lu  %s",
                          static_cast<unsigned>(i + 1),
                          static_cast<unsigned long>(result.score), time_text);
        } else {
            std::snprintf(line, sizeof(line), "#%02u  --  --:--.-",
                          static_cast<unsigned>(i + 1));
        }
        canvas.drawString(line, 3, y);
    }
}
