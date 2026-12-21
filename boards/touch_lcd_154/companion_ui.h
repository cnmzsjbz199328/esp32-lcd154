#pragma once

#include <stdint.h>

#include "core/types.h"
namespace apps {
enum class AppID;
}

void companion_ui_enter(apps::AppID app);
void companion_ui_step();
void companion_ui_render();
void companion_ui_handle_intent(const core::Intent& intent);
void companion_ui_handle_key(const char* key, int16_t x = -1, int16_t y = -1);
uint8_t companion_ui_radio_category();
bool companion_ui_exit_requested();
void companion_ui_end();
const char* companion_ui_active_app_name();
bool companion_ui_music_awaiting_query();
void companion_ui_music_set_query_draft(const char* query);
void companion_ui_music_search(const char* query);
