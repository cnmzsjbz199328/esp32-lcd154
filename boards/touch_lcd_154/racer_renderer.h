#pragma once

#include <stdint.h>

#include <LovyanGFX.hpp>

#include "racer_game.h"
#include "racer_rankings.h"

class RacerRenderer {
public:
    RacerRenderer();

    bool begin();
    void end();
    bool ready() const { return _sprite_ready; }

    void render(const racer::RacerGame& game, bool remote_active, bool show_hud);
    void render_results(const racer::RacerGame& game, const racer::RacerRankings& rankings,
                        uint8_t current_rank);

private:
    struct Projection {
        float y;
        float center;
        float road_half_width;
        size_t track_index;
    };

    struct TrafficProjection {
        float z;
        float y;
        float center;
        float scale;
        int segment_slot;
        uint16_t color;
    };

    LGFX_Sprite _sprite;
    Projection _projection[96];
    TrafficProjection _traffic_projection[racer::kTrafficCarCount];
    uint8_t _traffic_projection_count;
    bool _sprite_attempted;
    bool _sprite_ready;

    template <typename Canvas>
    void draw_scene(Canvas& canvas, const racer::RacerGame& game,
                    bool remote_active, bool show_hud);
    template <typename Canvas>
    void draw_band(Canvas& canvas, const Projection& far_edge, const Projection& near_edge,
                   int width, int height, bool center_line, bool off_road);
    template <typename Canvas>
    void draw_traffic(Canvas& canvas, const TrafficProjection& projection);
    template <typename Canvas>
    void draw_scenery(Canvas& canvas, const Projection& near_edge, size_t track_index);
    template <typename Canvas>
    void draw_player(Canvas& canvas, int width, int height, float player_x);
    template <typename Canvas>
    void draw_hud(Canvas& canvas, const racer::RacerGame& game, bool remote_active,
                  bool show_hud);
    template <typename Canvas>
    void draw_map(Canvas& canvas, const racer::RacerGame& game);
    template <typename Canvas>
    void draw_speed_dial(Canvas& canvas, const racer::RacerGame& game);
    template <typename Canvas>
    void draw_result_text(Canvas& canvas, const racer::RacerGame& game,
                          const racer::RacerRankings& rankings, uint8_t current_rank);
};
