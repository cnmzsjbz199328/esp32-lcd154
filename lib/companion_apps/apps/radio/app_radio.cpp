#include "apps/radio/app_radio.h"
#include <cstdio>
#include <cstring>

namespace apps {

namespace {

// Layout in the shared 240x240 design space. Only the margins and gaps are
// constants â€” every row's HEIGHT comes from Viewport::charH(), because glyphs
// do not scale with the panel and a hardcoded row pitch is what produced the
// overlapping text on the 128x128 board.
constexpr float MARGIN   = 8.0f;
constexpr float RIGHT    = 240.0f - MARGIN;
constexpr float TOP      = 6.0f;
constexpr float GAP_S    = 3.0f;
constexpr float GAP_M    = 6.0f;
constexpr float MARKER_W = 3.0f;

} // namespace

RadioApp::RadioApp() = default;

// One colour vocabulary for playback state, shared by the status row, the list
// markers and (via LedPalette) the ring, so they cannot drift apart.
uint16_t RadioApp::statusColorFor(core::RadioPlaybackState state) {
    switch (state) {
        case core::RadioPlaybackState::PLAYING:     return core::Color565::CYBER_GREEN;
        case core::RadioPlaybackState::CONNECTING:  return core::Color565::CYBER_BLUE;
        case core::RadioPlaybackState::PAUSED:      return core::Color565::CYBER_ORANGE;
        case core::RadioPlaybackState::ERROR_STATE: return core::Color565::CYBER_RED;
        case core::RadioPlaybackState::STOPPED:
        default:                                    return core::Color565::TEXT_MUTED;
    }
}

const char* RadioApp::screenStatusText() const {
    // Browsing outranks playback state: the name above has already changed to
    // the highlighted station, so saying "ON AIR" here would attach the old
    // stream's state to the new station's name.
    if (m_browseLeft > 0.0f) return "SELECTING";

    switch (m_radioMgr.getPlaybackState()) {
        case core::RadioPlaybackState::CONNECTING:  return "CONNECTING";
        case core::RadioPlaybackState::PAUSED:      return "PAUSED";
        case core::RadioPlaybackState::ERROR_STATE: return core::radioErrorText(m_radioMgr.getLastError());
        case core::RadioPlaybackState::STOPPED:     return "STOPPED";
        case core::RadioPlaybackState::PLAYING:
        default:
            // Nothing. The ring is green and dancing; spending a row to repeat
            // that in words is the row the station list needs.
            return nullptr;
    }
}

void RadioApp::onEnter() {
    m_animUptime = 0.0f;
    m_browseLeft = 0.0f;
    m_radioMgr.setView(core::RadioView::NOW_PLAYING);
    // Entering the app is what starts the stream; nothing is connected before this.
    m_radioMgr.beginConnect();
}

void RadioApp::onUpdate(float deltaTime) {
    m_animUptime += deltaTime;
    m_radioMgr.update(deltaTime);

    // Commit a browsed selection once the user stops pressing.
    if (m_browseLeft > 0.0f) {
        m_browseLeft -= deltaTime;
        if (m_browseLeft <= 0.0f) {
            m_browseLeft = 0.0f;
            commitBrowse();
        }
    }

    updateRing(deltaTime);
}

void RadioApp::onExit() {
    // Leaving the app tears the stream down rather than leaving it buffering in
    // the background against a station nobody is looking at.
    m_browseLeft = 0.0f;
    m_radioMgr.stop();
    m_ring.off();
}

void RadioApp::onIntent(const core::Intent& intent) {
    switch (intent.type) {
        // The LCD-0.85's only in-app key arrives as SWIPE_DOWN. The other
        // directions exist for the keyboard targets and mean the same thing.
        case core::IntentType::SWIPE_DOWN:
        case core::IntentType::SWIPE_LEFT:
            stepBrowse(1);
            break;
        case core::IntentType::SWIPE_RIGHT:
        case core::IntentType::SWIPE_UP:
            stepBrowse(-1);
            break;

        case core::IntentType::TAP:
        case core::IntentType::BUTTON_CLICK:
            // No coordinates are ever supplied (no target wires a touch panel),
            // so this is unambiguously the confirm key rather than a position.
            contextAction();
            break;
        default:
            break;
    }
}

// Move the highlight without touching the stream, and restart the commit timer.
void RadioApp::stepBrowse(int8_t delta) {
    // STATION_LIST is what makes stepPreset() move the selection only; in
    // NOW_PLAYING it would reopen the stream on every single press.
    m_radioMgr.setView(core::RadioView::STATION_LIST);
    m_radioMgr.stepPreset(delta);
    m_browseLeft = BROWSE_COMMIT_S;

    // A one-shot pip on the LED for the station now highlighted, so the ring
    // answers "which one am I on" without the panel needing a badge for it.
    m_ring.flash(static_cast<uint8_t>(m_radioMgr.getActiveIndex() % core::LED_RING_COUNT),
                 core::LedPalette::WHITE, 0.35f);
}

void RadioApp::commitBrowse() {
    // selectPreset() returns the view to NOW_PLAYING and starts connecting.
    m_radioMgr.selectPreset(m_radioMgr.getActiveIndex());
}

// Confirm key, on the boards that have one.
void RadioApp::contextAction() {
    if (m_browseLeft > 0.0f) {
        // Don't make the user wait out the timer they can see running.
        m_browseLeft = 0.0f;
        commitBrowse();
        return;
    }
    m_radioMgr.togglePlayPause();
}

// --- LED ring -------------------------------------------------------------

void RadioApp::updateRing(float deltaTime) {
    if (m_browseLeft > 0.0f) {
        // Amber chase = "I heard you, I'm about to switch". Speed is tied to the
        // remaining time, so the ring visibly winds down to the commit.
        m_ring.setPattern(core::LedPattern::CHASE, core::LedPalette::AMBER, 2.0f);
    } else {
        switch (m_radioMgr.getPlaybackState()) {
            case core::RadioPlaybackState::CONNECTING:
                m_ring.setPattern(core::LedPattern::CHASE, core::LedPalette::BLUE, 1.5f);
                break;
            case core::RadioPlaybackState::PLAYING:
                m_ring.setPattern(core::LedPattern::METER, core::LedPalette::GREEN);
                for (uint8_t i = 0; i < core::LED_RING_COUNT && i < core::SPECTRUM_BANDS; ++i) {
                    m_ring.setBand(i, m_radioMgr.getSpectrumBand(i));
                }
                break;
            case core::RadioPlaybackState::PAUSED:
                m_ring.setPattern(core::LedPattern::SOLID, core::LedPalette::AMBER.scaled(0.35f));
                break;
            case core::RadioPlaybackState::ERROR_STATE:
                m_ring.setPattern(core::LedPattern::BLINK, core::LedPalette::RED, 1.5f);
                break;
            case core::RadioPlaybackState::STOPPED:
            default:
                m_ring.off();
                break;
        }
    }
    m_ring.update(deltaTime);
}

// --- Rendering ------------------------------------------------------------

void RadioApp::onRender(render::GfxCanvas& canvas) {
    canvas.drawCyberBackground(m_animUptime);

    // A single cursor walked down the panel. Every row advances it by the
    // height the text will really occupy, so rows cannot collide by
    // construction â€” which is the whole fix, not a tidier way to write the
    // old one.
    float y = TOP;
    renderHeader(canvas, y);
    renderNowPlaying(canvas, y);
    renderStationList(canvas, y);
}

void RadioApp::renderHeader(render::GfxCanvas& canvas, float& y) {
    const auto& vp = canvas.vp();

    canvas.text(MARGIN, y, "RADIO", core::Color565::CYBER_BLUE, 1);

    // Right-aligned, so it cannot walk into the title as the panel shrinks.
    // The old layout anchored this at a fixed design x and collided with the
    // affordance next to it on anything smaller than 240px.
    char indexBuf[8];
    snprintf(indexBuf, sizeof(indexBuf), "%d/%d",
             m_radioMgr.getActiveIndex() + 1, m_radioMgr.getPresetCount());
    canvas.textRight(RIGHT, y, indexBuf, core::Color565::TEXT_MUTED, 1);

    y += vp.charH(1) + GAP_S;

    const int16_t ruleY = vp.y(y);
    canvas.drawLine(vp.x(MARGIN), ruleY, vp.x(RIGHT), ruleY, core::Color565::CARD_BORDER);
    y += GAP_M;
}

void RadioApp::renderNowPlaying(render::GfxCanvas& canvas, float& y) {
    const auto& vp = canvas.vp();
    const auto& preset = m_radioMgr.getActivePreset();

    // Station name is the one thing on this screen worth a large font. Ask for
    // size 2 and let GfxCanvas step down where there is no room for it (it
    // fits on 240x240, falls back to size 1 on 128x128), then advance the
    // cursor by whichever size it actually chose.
    const uint8_t nameSize = canvas.fittedSize(MARGIN, preset.name, 2);
    canvas.text(MARGIN, y, preset.name, core::Color565::WHITE, 2);
    y += vp.charH(nameSize) + GAP_S;

    // Category, plain muted text. It used to sit in a rounded pill whose height
    // was a design-unit constant; at 0.533 scale that box was 9px tall around
    // an 8px glyph drawn 2px down, so the text bled through its own border and
    // the border landed on the card title above it.
    canvas.text(MARGIN, y, preset.categoryName, core::Color565::CYBER_PURPLE, 1);
    y += vp.charH(1) + GAP_S;

    const char* status = screenStatusText();
    if (status && status[0] != '\0') {
        canvas.text(MARGIN, y, status,
                    m_browseLeft > 0.0f ? core::Color565::CYBER_ORANGE
                                        : statusColorFor(m_radioMgr.getPlaybackState()), 1);
        y += vp.charH(1);
    }
    y += GAP_M;

    const int16_t ruleY = vp.y(y);
    canvas.drawLine(vp.x(MARGIN), ruleY, vp.x(RIGHT), ruleY, core::Color565::CARD_BORDER);
    y += GAP_M;
}

void RadioApp::renderStationList(render::GfxCanvas& canvas, float y) {
    const auto& vp = canvas.vp();

    const float rowPitch = vp.charH(1) + GAP_S + 1.0f;
    const float bottom   = 240.0f - MARGIN;

    // Draw as many stations as the remaining space really holds. On both panel
    // sizes this is currently the whole catalogue; the clamp is here so adding
    // a seventh preset degrades by showing fewer rows rather than by painting
    // off the bottom edge.
    int maxRows = static_cast<int>((bottom - y) / rowPitch);
    if (maxRows < 0) maxRows = 0;

    const uint8_t count  = m_radioMgr.getPresetCount();
    const uint8_t active = m_radioMgr.getActiveIndex();

    // Keep the highlighted row on screen when the list is longer than the space.
    uint8_t first = 0;
    if (maxRows > 0 && count > maxRows && active >= maxRows) {
        first = static_cast<uint8_t>(active - maxRows + 1);
    }

    const float textX = MARGIN + MARKER_W + 4.0f;

    for (int row = 0; row < maxRows; ++row) {
        const uint8_t i = static_cast<uint8_t>(first + row);
        if (i >= count) break;

        const bool isActive = (i == active);
        const float rowY = y + static_cast<float>(row) * rowPitch;

        if (isActive) {
            // A filled bar in the gutter, in the current state's colour. Cheaper
            // to read at a glance than a ">" glyph and it costs no text column.
            canvas.fillRect(vp.x(MARGIN), vp.y(rowY), vp.px(MARKER_W),
                            vp.textHeightPx(1),
                            m_browseLeft > 0.0f
                                ? core::Color565::CYBER_ORANGE
                                : statusColorFor(m_radioMgr.getPlaybackState()));
        }

        canvas.text(textX, rowY, core::RADIO_PRESETS[i].name,
                    isActive ? core::Color565::WHITE : core::Color565::TEXT_MUTED, 1);
    }
}

} // namespace apps
