#ifndef CORE_MUSIC_TRACK_H
#define CORE_MUSIC_TRACK_H

#include <cstdint>
#include <cstddef>

namespace core {

// Unlike the radio, music has no built-in catalogue: there is nothing to preset,
// because every track comes from a search the user speaks. So this header carries
// only the shapes and the geometry â€” the data itself arrives from the backend.

enum class MusicState : uint8_t {
    IDLE_LISTENING = 0,  // voice window open, waiting for a spoken query
    SEARCHING,           // query sent to the backend, awaiting results
    SELECTING_TRACK,     // results on screen, voice/touch selection window open
    PLAYING,
    PAUSED
};

// Why playback or search failed. Coarse for the same reason RadioError is: the
// card has one short line to say it in.
enum class MusicError : uint8_t {
    NONE = 0,
    SEARCH_FAILED,   // the backend could not be reached, or returned an error
    NO_RESULTS,      // search succeeded but nothing playable came back
    STREAM_FAILED    // a track was chosen but its stream would not play
};

inline const char* musicErrorText(MusicError e) {
    switch (e) {
        case MusicError::SEARCH_FAILED: return "SEARCH FAILED";
        case MusicError::NO_RESULTS:    return "NO RESULTS";
        case MusicError::STREAM_FAILED: return "STREAM ERROR";
        case MusicError::NONE:
        default:                        return "";
    }
}

// Text is stored inline rather than pointed at: search results are transient and
// owned by nobody once the HTTP response buffer is recycled.
struct MusicTrackItem {
    char     title[32]{};
    char     artist[32]{};
    char     streamUrl[192]{};
    uint16_t durationSec{0};
};

constexpr size_t MUSIC_MAX_RESULTS = 4;

// Track-list layout, in the 240x240 design space.
//
// SIMULATOR ONLY, except MUSIC_HEADER_H. apps/music/app_music.cpp derives its
// row pitch from Viewport::charH() instead: geometry scales with the panel but
// glyphs do not, so a row fixed at 34 design units held two lines of text at
// scale 1.0 and printed them into each other at 0.533. The touch-zone constants
// below outlived their last caller when the on-screen button bar was removed â€”
// no target in this repo delivers a positioned tap. simulator/simulator.js
// still mirrors all of these for its own 240x240 rendering; keep those in sync
// or delete both together.
constexpr float MUSIC_HEADER_H   = 26.0f;
constexpr float MUSIC_LIST_TOP   = 52.0f;
constexpr float MUSIC_ROW_H      = 34.0f;
constexpr float MUSIC_ROW_GAP    = 3.0f;
constexpr float MUSIC_ROW_STEP   = MUSIC_ROW_H + MUSIC_ROW_GAP;
constexpr float MUSIC_CONTROLS_Y = 200.0f;

// Bottom bar is split into three touch zones: [MIC] [PLAY/PAUSE] [EXIT].
constexpr float MUSIC_BTN_MIC_MAX  = 80.0f;
constexpr float MUSIC_BTN_PLAY_MAX = 160.0f;

// How long the voice window stays open, for both the initial query and the
// track selection that follows.
constexpr float MUSIC_LISTEN_WINDOW_S = 10.0f;

// strncpy leaves the destination unterminated when the source is too long, and
// every string here is drawn straight onto the screen. Truncating is fine;
// running off the end of the buffer is not.
inline void copyFixed(char* dst, size_t dstSize, const char* src) {
    if (dstSize == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t i = 0;
    for (; i + 1 < dstSize && src[i] != '\0'; ++i) {
        dst[i] = src[i];
    }
    dst[i] = '\0';
}

} // namespace core

#endif // CORE_MUSIC_TRACK_H
