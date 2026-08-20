#pragma once

#include <stdint.h>

#include "core/types.h"

void companion_ui_begin();
void companion_ui_step();
void companion_ui_render();
void companion_ui_handle_intent(const core::Intent& intent);
void companion_ui_handle_key(const char* key);
bool companion_ui_consume_exit();
bool companion_ui_is_active();
int companion_ui_active_app_id();
int companion_ui_active_focus();
