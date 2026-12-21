#pragma once

#include <stdint.h>

enum class HomeCarouselIcon {
    Settings,
    Gravity,
    Science,
    Reminder,
    Radio,
    Music,
    Gemini,  // was Xiaozhi: Gemini Agent took over this entry
    Racer,
    Starship,
};

struct HomeCarouselItem {
    const char* title;
    HomeCarouselIcon icon;
};

enum class HomeCarouselHit {
    None,
    Previous,
    Current,
    Next,
};

constexpr int HOME_CAROUSEL_ITEM_COUNT = 9;

const HomeCarouselItem* home_carousel_items();
int home_carousel_next_index(int index);
int home_carousel_previous_index(int index);

void home_carousel_set_focus(int index);
void home_carousel_stop(int index);
int home_carousel_navigate(int current_index, int direction, uint32_t now_ms);

bool home_carousel_active();
bool home_carousel_tick(uint32_t now_ms);
void home_carousel_render(int focus_index);
HomeCarouselHit home_carousel_hit_test(uint16_t x, uint16_t y);
