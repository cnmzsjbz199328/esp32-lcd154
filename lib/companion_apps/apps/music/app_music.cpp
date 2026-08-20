#include "apps/music/app_music.h"
#include <cmath>
#include <cstdio>

namespace apps {

using core::MusicError;
using core::MusicState;

MusicApp::MusicApp() {
    // Deliberately empty. Unlike the radio there is no catalogue to preset:
    // every track this app can show is the answer to a query the user spoke.
}

void MusicApp::onEnter() {
    m_state = MusicState::IDLE_LISTENING;
    m_listeningTimer = core::MUSIC_LISTEN_WINDOW_S;
    m_animTime = 0.0f;
    m_error = MusicError::NONE;
}

void MusicApp::onExit() {
    // Leaving the app tears the stream down (the platform layer watches this
    // transition), so nothing is left buffering behind a screen nobody is on.
    if (m_state == MusicState::PLAYING) m_state = MusicState::PAUSED;
}

// --- Search lifecycle ---

void MusicApp::startActiveListening(float seconds) {
    m_state = MusicState::IDLE_LISTENING;
    m_listeningTimer = seconds;
    m_error = MusicError::NONE;
}

void MusicApp::beginSearch(const char* query) {
    core::copyFixed(m_query, sizeof(m_query), query);
    m_state = MusicState::SEARCHING;
    m_error = MusicError::NONE;
    m_resultCount = 0;
    m_selectedIndex = 0;
}

void MusicApp::setSearchResults(const core::MusicTrackItem* items, size_t count,
                                float selectionWindowSec) {
    if (!items || count == 0) {
        setSearchFailed(MusicError::NO_RESULTS);
        return;
    }

    m_resultCount = count > MAX_SEARCH_RESULTS ? MAX_SEARCH_RESULTS : count;
    for (size_t i = 0; i < m_resultCount; i++) {
        // Copied field by field rather than by struct assignment: the caller's
        // strings come off the wire and may not be terminated.
        core::copyFixed(m_results[i].title, sizeof(m_results[i].title), items[i].title);
        core::copyFixed(m_results[i].artist, sizeof(m_results[i].artist), items[i].artist);
        core::copyFixed(m_results[i].streamUrl, sizeof(m_results[i].streamUrl), items[i].streamUrl);
        m_results[i].durationSec = items[i].durationSec;
    }
    m_selectedIndex = 0;
    m_error = MusicError::NONE;
    m_state = MusicState::SELECTING_TRACK;
    m_listeningTimer = selectionWindowSec;
}

void MusicApp::setSearchFailed(MusicError why) {
    m_resultCount = 0;
    m_selectedIndex = 0;
    m_error = why;
    // Back to the voice window rather than an error screen with no way out:
    // the recovery for a failed search is another search.
    m_state = MusicState::IDLE_LISTENING;
    m_listeningTimer = core::MUSIC_LISTEN_WINDOW_S;
}

// --- Playback ---

void MusicApp::selectTrack(size_t index) {
    if (index >= m_resultCount) return;
    m_selectedIndex = index;
    setSongInfo(m_results[index].title, m_results[index].artist, "",
                m_results[index].durationSec);
}

void MusicApp::setSongInfo(const char* title, const char* artist, const char* album,
                           uint16_t durationSec) {
    core::copyFixed(m_currentTitle, sizeof(m_currentTitle), title);
    core::copyFixed(m_currentArtist, sizeof(m_currentArtist), artist);
    core::copyFixed(m_currentAlbum, sizeof(m_currentAlbum), album);
    m_durationSec = durationSec;
    m_currentSec = 0;
    m_playbackProgress = 0.0f;
    m_hasTrack = true;
    m_error = MusicError::NONE;
    m_state = MusicState::PLAYING;
}

void MusicApp::onPlaybackProgress(uint16_t currentSec, uint16_t durationSec) {
    if (!m_hasTrack) return;
    // The decoder knows the real duration; a search result's is only a hint, and
    // for a stream it is often absent entirely.
    if (durationSec > 0) m_durationSec = durationSec;
    m_currentSec = currentSec;
    m_playbackProgress = m_durationSec > 0
        ? static_cast<float>(m_currentSec) / static_cast<float>(m_durationSec)
        : 0.0f;
    if (m_playbackProgress > 1.0f) m_playbackProgress = 1.0f;
    if (m_state == MusicState::PAUSED) m_state = MusicState::PLAYING;
}

void MusicApp::onPlaybackEnded() {
    m_playbackProgress = 1.0f;
    m_currentSec = m_durationSec;
    m_state = MusicState::PAUSED;
}

void MusicApp::onPlaybackError(MusicError why) {
    m_error = why;
    m_state = MusicState::PAUSED;
}

// --- Frame ---

void MusicApp::onUpdate(float deltaTime) {
    m_animTime += deltaTime;
    if (m_animTime > 10000.0f) m_animTime = 0.0f; // prevent float precision drift

    updateRing(deltaTime);

    if (m_state == MusicState::IDLE_LISTENING) {
        if (m_listeningTimer > 0.0f) {
            m_listeningTimer -= deltaTime;
            if (m_listeningTimer < 0.0f) m_listeningTimer = 0.0f;
        }
        // Window closing does not advance the state. With nothing searched there
        // is nothing to advance to, and pretending to play would be a lie.
    } else if (m_state == MusicState::SELECTING_TRACK) {
        m_listeningTimer -= deltaTime;
        if (m_listeningTimer <= 0.0f) {
            m_listeningTimer = 0.0f;
            // Selection window expired: commit the top hit, which is the one the
            // user is looking at highlighted.
            if (m_resultCount > 0) selectTrack(0);
        }
    }
    // PLAYING/PAUSED progress arrives via onPlaybackProgress().
}

void MusicApp::onRender(render::GfxCanvas& canvas) {
    canvas.fillScreen(core::Color565::DARK_BG);

    renderHeader(canvas);

    switch (m_state) {
        case MusicState::IDLE_LISTENING:
            renderListeningState(canvas);
            break;
        case MusicState::SEARCHING:
            renderSearchingState(canvas);
            break;
        case MusicState::SELECTING_TRACK:
            renderTrackSelectionState(canvas);
            break;
        case MusicState::PLAYING:
        case MusicState::PAUSED:
            renderPlayerState(canvas);
            break;
    }

    renderKeyHint(canvas);
}

// The ring says whether audio is flowing, so the panel does not have to. See
// apps/radio/app_radio.h for why the on-screen spectrum bars went away: they
// were procedural sine waves with no connection to the audio, and they cost a
// quarter of a 128x128 panel to say something a green light says better.
void MusicApp::updateRing(float deltaTime) {
    switch (m_state) {
        case MusicState::IDLE_LISTENING:
            if (m_listeningTimer > 0.0f) {
                // The window draining is the one thing the user needs to know
                // here, and a ring emptying from 8 LEDs to 0 reads faster than
                // a countdown in the corner of the panel.
                m_ring.setPattern(core::LedPattern::LEVEL, core::LedPalette::AMBER);
                m_ring.setLevel(m_listeningTimer / core::MUSIC_LISTEN_WINDOW_S);
            } else {
                m_ring.setPattern(core::LedPattern::BREATHE,
                                  core::LedPalette::AMBER.scaled(0.3f), 0.4f);
            }
            break;
        case MusicState::SEARCHING:
            m_ring.setPattern(core::LedPattern::CHASE, core::LedPalette::BLUE, 1.5f);
            break;
        case MusicState::SELECTING_TRACK:
            m_ring.setPattern(core::LedPattern::LEVEL, core::LedPalette::PURPLE);
            m_ring.setLevel(m_listeningTimer / core::MUSIC_LISTEN_WINDOW_S);
            break;
        case MusicState::PLAYING:
            // Track progress, not a spectrum: unlike the radio this app has a
            // real number to show, and "how far through am I" is worth more
            // than a dancing meter.
            m_ring.setPattern(core::LedPattern::LEVEL, core::LedPalette::GREEN);
            m_ring.setLevel(m_playbackProgress);
            break;
        case MusicState::PAUSED:
        default:
            if (m_error != MusicError::NONE) {
                m_ring.setPattern(core::LedPattern::BLINK, core::LedPalette::RED, 1.5f);
            } else {
                m_ring.setPattern(core::LedPattern::SOLID,
                                  core::LedPalette::AMBER.scaled(0.35f));
            }
            break;
    }
    m_ring.update(deltaTime);
}

// Every coordinate below is in the shared 240x240 design space and goes through
// canvas.vp(), like the other sub-apps: the Cardputer panel is 240x135, so
// drawing raw design pixels would put most of this card off the screen.

void MusicApp::renderHeader(render::GfxCanvas& canvas) {
    const auto& vp = canvas.vp();

    canvas.fillRect(vp.x(0.0f), vp.y(0.0f), vp.px(240.0f), vp.px(core::MUSIC_HEADER_H),
                    core::Color565::CARD_BG);
    canvas.drawLine(vp.x(0.0f), vp.y(core::MUSIC_HEADER_H),
                    vp.x(240.0f), vp.y(core::MUSIC_HEADER_H), core::Color565::CARD_BORDER);

    canvas.text(10.0f, 6.0f, "MUSIC", core::Color565::CYBER_BLUE, 1);

    char buf[16];
    switch (m_state) {
        case MusicState::IDLE_LISTENING:
            std::snprintf(buf, sizeof(buf), "MIC: %.1fs", m_listeningTimer);
            canvas.textRight(230.0f, 6.0f, buf, m_listeningTimer > 0.0f
                             ? core::Color565::CYBER_ORANGE : core::Color565::TEXT_MUTED, 1);
            break;
        case MusicState::SEARCHING:
            canvas.textRight(230.0f, 6.0f, "SEARCHING", core::Color565::CYBER_BLUE, 1);
            break;
        case MusicState::SELECTING_TRACK:
            std::snprintf(buf, sizeof(buf), "SELECT: %.1fs", m_listeningTimer);
            canvas.textRight(230.0f, 6.0f, buf, core::Color565::CYBER_PURPLE, 1);
            break;
        case MusicState::PLAYING:
            canvas.textRight(230.0f, 6.0f, "[PLAYING]", core::Color565::CYBER_GREEN, 1);
            break;
        case MusicState::PAUSED:
            canvas.textRight(230.0f, 6.0f, "[PAUSED]", core::Color565::TEXT_MUTED, 1);
            break;
    }
}

void MusicApp::renderListeningState(render::GfxCanvas& canvas) {
    const auto& vp = canvas.vp();
    const float centerX = 120.0f;
    const float centerY = 104.0f;

    const float pulse = std::sin(m_animTime * 6.0f) * 6.0f;
    const float radius = 36.0f + pulse;

    const int16_t cx = vp.x(centerX);
    const int16_t cy = vp.y(centerY);

    canvas.drawCircle(cx, cy, vp.px(radius + 8.0f), core::Color565::CYBER_PURPLE);
    canvas.drawCircle(cx, cy, vp.px(radius), core::Color565::CYBER_BLUE);
    canvas.fillCircle(cx, cy, vp.px(radius - 4.0f), core::Color565::CARD_BG);

    canvas.textCentered(centerX, centerY - 6.0f, "VOICE",
                        core::Color565::WHITE, 1);

    if (m_listeningTimer > 0.0f) {
        char countBuf[32];
        std::snprintf(countBuf, sizeof(countBuf), "Listening... %d s",
                      static_cast<int>(m_listeningTimer + 0.99f));
        canvas.textCentered(centerX, centerY + 50.0f, countBuf,
                            core::Color565::CYBER_ORANGE, 1);
        canvas.textCentered(centerX, centerY + 64.0f, "Say title / artist",
                        core::Color565::TEXT_MUTED, 1);
    } else {
        canvas.textCentered(centerX, centerY + 50.0f, "Tap [MIC] to retry",
                        core::Color565::TEXT_MUTED, 1);
    }

    // Why the last attempt produced nothing, rather than a silent return to an
    // idle screen that looks identical to a fresh start.
    if (m_error != MusicError::NONE) {
        canvas.textCentered(centerX, centerY + 78.0f, core::musicErrorText(m_error),
                        core::Color565::CYBER_RED, 1);
    }
}

void MusicApp::renderSearchingState(render::GfxCanvas& canvas) {
    const auto& vp = canvas.vp();

    canvas.textCentered(120.0f, 90.0f, "Searching...", core::Color565::CYBER_BLUE, 1);

    if (m_query[0]) {
        canvas.textCentered(120.0f, 116.0f, m_query, core::Color565::WHITE, 1);
    }

    canvas.textCentered(120.0f, 146.0f, "Backend search",
                    core::Color565::TEXT_MUTED, 1);
}

void MusicApp::renderTrackSelectionState(render::GfxCanvas& canvas) {
    const auto& vp = canvas.vp();

    float y = core::MUSIC_HEADER_H + 8.0f;
    canvas.text(12.0f, y, "SAY A NUMBER:", core::Color565::CYBER_ORANGE, 1);
    y += vp.charH(1) + 6.0f;

    // Row geometry from the glyph height, not from MUSIC_ROW_H. A two-line row
    // fixed at 34 design units holds two 8px glyphs comfortably at scale 1.0 and
    // not at all at 0.533, which is why the title and artist lines printed into
    // each other on the 128x128 panel.
    //
    // Whether the row gets a second line for the artist is a property of the
    // panel, not of the design: at 40 columns both fit and the extra context is
    // free, at 21 columns the artist only steals width from the title and both
    // end up cut. Dropping it is what lets the title be readable at all here â€”
    // the artist is on the player screen a moment later either way.
    const bool  twoLine   = (vp.columns(1) >= 30);
    const float linePitch = vp.charH(1) + 2.0f;
    const float rowH      = (twoLine ? 2.0f * linePitch : linePitch) + 6.0f;
    const float rowStep   = rowH + 3.0f;

    const int16_t rowX = vp.x(10.0f);
    const int16_t rowW = vp.px(220.0f);

    // The index column has to be as wide as the glyphs actually are, or the
    // title starts on top of the number next to it. Two cells: one digit and
    // one space â€” the trailing "." cost a whole character column to say nothing
    // the highlight does not already say.
    const float idxX   = 14.0f;
    const float titleX = idxX + vp.textWidthDesign(2, 1);

    for (size_t i = 0; i < m_resultCount; i++) {
        const float rowDesignY = y + static_cast<float>(i) * rowStep;
        if (rowDesignY + rowH > 240.0f - 8.0f - vp.charH(1)) break; // keep clear of the hint row

        const int16_t rowY = vp.y(rowDesignY);
        const bool selected = (i == m_selectedIndex);

        canvas.fillRect(rowX, rowY, rowW, vp.px(rowH),
                        selected ? 0x1A25 : core::Color565::CARD_BG);
        canvas.drawRect(rowX, rowY, rowW, vp.px(rowH),
                        selected ? core::Color565::CYBER_GREEN : core::Color565::CARD_BORDER);

        char idxStr[4];
        std::snprintf(idxStr, sizeof(idxStr), "%d", static_cast<int>(i + 1));
        canvas.text(idxX, rowDesignY + 3.0f, idxStr,
                        selected ? core::Color565::CYBER_GREEN : core::Color565::CYBER_BLUE, 1);

        canvas.text(titleX, rowDesignY + 3.0f, m_results[i].title,
                        core::Color565::WHITE, 1);
        if (twoLine) {
            canvas.text(titleX, rowDesignY + 3.0f + linePitch, m_results[i].artist,
                            core::Color565::TEXT_MUTED, 1);
        }
    }
}

void MusicApp::renderPlayerState(render::GfxCanvas& canvas) {
    const auto& vp = canvas.vp();

    float y = core::MUSIC_HEADER_H + 10.0f;
    const float linePitch = vp.charH(1) + 4.0f;

    // Title gets the large font where the panel can afford it; on 128x128
    // GfxCanvas steps it back down to size 1 and fittedSize() tells the cursor
    // which height was really used.
    const char* title = m_currentTitle[0] ? m_currentTitle : "--";
    const uint8_t titleSize = canvas.fittedSize(20.0f, title, 2);
    canvas.text(20.0f, y, title, core::Color565::WHITE, 2);
    y += vp.charH(titleSize) + 4.0f;

    canvas.text(20.0f, y, m_currentArtist, core::Color565::CYBER_BLUE, 1);
    y += linePitch;

    if (m_error != MusicError::NONE) {
        canvas.text(20.0f, y, core::musicErrorText(m_error), core::Color565::CYBER_RED, 1);
        y += linePitch;
    } else if (m_state == MusicState::PAUSED) {
        // PLAYING says nothing here on purpose: the ring is already green and
        // filling. PAUSED is worth a word because it is a state the user has to
        // do something about.
        canvas.text(20.0f, y, "PAUSED", core::Color565::CYBER_ORANGE, 1);
        y += linePitch;
    }
    y += 6.0f;

    // Progress stays on the panel as well as on the ring: the ring gives the
    // glanceable fraction, the bar and the timecode give the precise position,
    // and 8 LEDs cannot resolve "2:41 of 4:03".
    const int16_t barX = vp.x(20.0f), barY = vp.y(y);
    const int16_t barW = vp.px(200.0f), barH = vp.px(6.0f);
    canvas.fillRect(barX, barY, barW, barH, core::Color565::CARD_BG);
    const int16_t fillW = vp.px(200.0f * m_playbackProgress);
    if (fillW > 0) {
        canvas.fillRect(barX, barY, fillW, barH, core::Color565::CYBER_GREEN);
    }
    y += 6.0f + 5.0f;

    // A stream with no known duration shows --:-- rather than a made-up total.
    char timeBuf[32];
    if (m_durationSec > 0) {
        std::snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d / %02d:%02d",
                      m_currentSec / 60, m_currentSec % 60,
                      m_durationSec / 60, m_durationSec % 60);
    } else {
        std::snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d / --:--",
                      m_currentSec / 60, m_currentSec % 60);
    }
    canvas.text(20.0f, y, timeBuf, core::Color565::TEXT_MUTED, 1);
}

// One muted row naming the physical keys, in place of the old [MIC]/[PAUSE]/
// [EXIT] bar.
//
// That bar was drawn as three buttons across three touch zones, and no target
// in this repo delivers a positioned tap â€” env:waveshare configures no touch
// driver, the Cardputer's TAP is the ENTER key with x/y at 0, and the LCD-0.85
// has three buttons and no panel. So it was chrome inviting a press that could
// not land, and it cost 40 design units (21px, a sixth of the panel) to do it.
// Naming the real keys costs one row and is true on every board.
void MusicApp::renderKeyHint(render::GfxCanvas& canvas) {
    const auto& vp = canvas.vp();
    const float y = 240.0f - 8.0f - vp.charH(1);

    const char* hint = "PWR:TALK  KEY:PICK";
    if (m_state == MusicState::PLAYING || m_state == MusicState::PAUSED) {
        hint = "PWR:TALK  BOOT:EXIT";
    }
    canvas.text(10.0f, y, hint, core::Color565::TEXT_MUTED, 1);
}

// --- Input ---

void MusicApp::onIntent(const core::Intent& intent) {
    switch (intent.type) {
        // No target delivers a positioned tap, so TAP is the Cardputer's ENTER
        // key and means "confirm", exactly like BUTTON_CLICK. The old
        // coordinate hit-test behind this case could never run.
        case core::IntentType::TAP:
        case core::IntentType::BUTTON_CLICK:
            contextAction();
            break;

        // SWIPE_DOWN is the LCD-0.85's KEY button â€” the only in-app key that
        // board has. Without it this app was unreachable there except through
        // the microphone: the track list could be shown but never navigated.
        case core::IntentType::SWIPE_DOWN:
        case core::IntentType::SWIPE_LEFT:
            stepSelection(1);
            break;
        case core::IntentType::SWIPE_UP:
        case core::IntentType::SWIPE_RIGHT:
            stepSelection(-1);
            break;

        case core::IntentType::VOICE_WAKE:
            startActiveListening();
            break;
        default:
            break;
    }
}

// What the confirm key does depends on where we are. Kept in one place so every
// input path that means "confirm" cannot disagree.
void MusicApp::contextAction() {
    switch (m_state) {
        case MusicState::SELECTING_TRACK:
            selectTrack(m_selectedIndex);
            break;
        case MusicState::PLAYING:
            m_state = MusicState::PAUSED;
            break;
        case MusicState::PAUSED:
            // Only resumable if something was actually chosen.
            if (m_hasTrack) m_state = MusicState::PLAYING;
            break;
        case MusicState::IDLE_LISTENING:
        case MusicState::SEARCHING:
            break;
    }
}

void MusicApp::stepSelection(int delta) {
    if (m_state != MusicState::SELECTING_TRACK || m_resultCount == 0) return;
    const int n = static_cast<int>(m_resultCount);
    int next = static_cast<int>(m_selectedIndex) + delta;
    while (next < 0) next += n;
    m_selectedIndex = static_cast<size_t>(next % n);
}

} // namespace apps
