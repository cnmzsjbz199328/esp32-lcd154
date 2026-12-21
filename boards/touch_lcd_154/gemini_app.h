// Gemini Agent, the voice and text assistant of the launcher (replaces the
// XiaoZhi page; XiaoZhi's stored binding in NVS "xz_cfg" is left untouched).
//
// Every way of operating it ends in the same few actions (talk, stop talking,
// cancel, type, send, open settings, back): the touch screen, the board's
// BOOT/KEY buttons (as the launcher's semantic keys) and a BLE controller
// (input.key, input.text with session "gemini.chat").
#pragma once
#include <ArduinoJson.h>
#include <stddef.h>

/// Opens the app: loads the configuration and starts the audio and network
/// tasks. With a key stored it connects at once (the user just asked for it).
bool gemini_app_enter(void);
/// Releases everything; only after gemini_app_take_exit() returned true.
void gemini_app_exit(void);
bool gemini_app_active(void);
/// Once per launcher loop while the page is shown.
void gemini_app_step(void);

/// A semantic key: up, down, left, right, enter, back, space, char,
/// backspace. `event` is down, up, repeat or press (local buttons: press).
void gemini_app_key(const char* key, const char* event, const char* char_val);
/// The raw touch state, every loop.
void gemini_app_touch(bool down, int x, int y);
/// input.text from a BLE controller.
void gemini_app_text(const char* session, const char* text, bool final);
/// The BLE controller went away: whatever it was holding is let go.
void gemini_app_remote_lost(void);

/// True once, when the app has finished closing. `open_app` is then the
/// launcher label of the app to open next (open_app tool), or nullptr, and
/// `query` what Music should search for at once ("" for none; whole UTF-8
/// characters, at most 31 bytes, cut to fit `query_size`).
bool gemini_app_take_exit(const char** open_app, char* query, size_t query_size);

/// Short state for the BLE state notify (keep it small: 256-byte limit).
const char* gemini_app_state_name(void);
/// Adds state["text_prompt"] while the keyboard is open.
void gemini_app_text_prompt(JsonObject& state);
