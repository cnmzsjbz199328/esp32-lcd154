#include "apps/voice_assistant/app_voice_assistant.h"
#include <cmath>
#include <cstdio>

namespace apps {

void VoiceAssistantApp::onEnter() {
    m_wavePhase = 0.0f;
    m_engine.setState(core::VoiceState::IDLE);
}

void VoiceAssistantApp::onUpdate(float deltaTime) {
    m_wavePhase += deltaTime * 4.0f;
    updateRing(deltaTime);
}

void VoiceAssistantApp::onExit() {
    m_ring.off();
}

// The ring is this app's primary output while the user is not looking at the
// screen — which is most of the time, because they are holding the device up
// and talking to it. Each state gets a shape a user can learn in one session:
// a level meter that answers "is it hearing me", a chase that answers "is it
// still working", a pulse that answers "is it still talking".
void VoiceAssistantApp::updateRing(float deltaTime) {
    switch (m_engine.getState()) {
        case core::VoiceState::LISTENING:
            m_ring.setPattern(core::LedPattern::LEVEL, core::LedPalette::GREEN);
            m_ring.setLevel(m_micLevel);
            break;
        case core::VoiceState::THINKING:
            m_ring.setPattern(core::LedPattern::CHASE, core::LedPalette::PURPLE, 1.8f);
            break;
        case core::VoiceState::SPEAKING:
            m_ring.setPattern(core::LedPattern::BREATHE, core::LedPalette::AMBER, 1.2f);
            break;
        case core::VoiceState::IDLE:
        default:
            // A slow, dim blue breath: the device is awake and waiting for the
            // PWR key. Off would be indistinguishable from crashed.
            m_ring.setPattern(core::LedPattern::BREATHE, core::LedPalette::BLUE.scaled(0.25f), 0.25f);
            break;
    }
    m_ring.update(deltaTime);
}

void VoiceAssistantApp::onIntent(const core::Intent& intent) {
    if (intent.type == core::IntentType::VOICE_WAKE) {
        m_engine.setState(core::VoiceState::LISTENING);
    } else if (intent.type == core::IntentType::VOICE_END) {
        m_engine.setState(core::VoiceState::THINKING);
    } else if (intent.type == core::IntentType::TAP || intent.type == core::IntentType::BUTTON_CLICK) {
        // Cycle states IDLE -> LISTENING -> THINKING -> SPEAKING -> IDLE
        auto nextState = static_cast<core::VoiceState>((static_cast<int>(m_engine.getState()) + 1) % 4);
        m_engine.setState(nextState);
    }
}

void VoiceAssistantApp::onRender(render::GfxCanvas& canvas) {
    const render::Viewport& vp = canvas.vp();

    canvas.fillScreen(core::Color565::DARK_BG);

    // Header Card
    uint16_t stateColor = core::Color565::CYBER_BLUE;
    if (m_engine.getState() == core::VoiceState::LISTENING) stateColor = core::Color565::CYBER_GREEN;
    else if (m_engine.getState() == core::VoiceState::THINKING) stateColor = core::Color565::CYBER_PURPLE;
    else if (m_engine.getState() == core::VoiceState::SPEAKING) stateColor = core::Color565::CYBER_ORANGE;

    canvas.drawCyberCard(12, 10, 216, 220,
                         canvas.compactUi() ? "VOICE" : "VOICE ASSISTANT",
                         stateColor);

    // State Badge
    canvas.text(24,42, m_engine.getStateStr(), stateColor, 1);

    if (canvas.compactUi()) {
        const int16_t barX = vp.x(24.0f);
        const int16_t barY = vp.y(76.0f);
        const int16_t barW = vp.px(192.0f);
        const int16_t barH = vp.px(6.0f);
        canvas.fillRect(barX, barY, barW, barH, core::Color565::CARD_BG);
        float level = (m_engine.getState() == core::VoiceState::LISTENING) ? m_micLevel : 0.0f;
        if (m_engine.getState() == core::VoiceState::THINKING) level = 0.45f;
        if (m_engine.getState() == core::VoiceState::SPEAKING) level = 0.75f;
        canvas.fillRect(barX, barY, vp.px(192.0f * level), barH, stateColor);
    } else {
        // Dynamic Waveform Visualizer. Stepped in design space so the sample
        // spacing scales with the panel instead of thinning out on a small screen.
        int16_t waveY = vp.y(85);
        for (float dx = 24.0f; dx < 216.0f; dx += 4.0f) {
            float wave = std::sin(m_wavePhase + dx * 0.08f) * 12.0f;
            if (m_engine.getState() == core::VoiceState::IDLE) wave *= 0.2f;
            else if (m_engine.getState() == core::VoiceState::LISTENING) wave *= 1.5f;

            int16_t px = vp.x(dx);
            canvas.drawLine(px, waveY, px, waveY + vp.px(wave), stateColor);
        }
    }

    // Dialog Cards — drawn from fixed ring buffer (no heap access).
    // Show the two MOST RECENT messages, oldest of the pair on top so the
    // exchange reads top-to-bottom. Drawing getDialog(0..1) would instead pin
    // the view to the oldest retained messages and never update.
    uint8_t count = m_engine.getDialogCount();
    uint8_t drawCount = count < 2 ? count : 2;
    uint8_t firstVisible = static_cast<uint8_t>(count - drawCount);

    // A dialog card is two text rows, so its height and its internal spacing
    // are derived from the glyph height rather than fixed at 38/46 design
    // units. Those constants held on 240x240 and failed on 128x128: geometry
    // scaled to 0.533 while the glyphs stayed 8px, so the 14-unit gap between
    // the sender and the text became narrower than one line and the two rows
    // printed into each other.
    const float cardPad   = 4.0f;
    const float rowPitch  = vp.charH(1) + 2.0f;
    const float cardH     = 2.0f * cardPad + 2.0f * rowPitch;
    const float cardPitch = cardH + 6.0f;

    for (uint8_t i = 0; i < drawCount; ++i) {
        const core::DialogMessage& dlg = m_engine.getDialog(static_cast<uint8_t>(firstVisible + i));
        float dy = (canvas.compactUi() ? 96.0f : 115.0f) + static_cast<float>(i) * cardPitch;
        int16_t y = vp.y(dy);
        int16_t w = vp.px(200.0f);
        int16_t h = vp.px(cardH);
        int16_t r = vp.px(4.0f);
        if (canvas.compactUi()) {
            canvas.fillRect(vp.x(20), y, w, h, core::Color565::CARD_BG);
            canvas.drawRect(vp.x(20), y, w, h, core::Color565::CARD_BORDER);
        } else {
            canvas.fillRoundRect(vp.x(20), y, w, h, r, core::Color565::CARD_BG);
            canvas.drawRoundRect(vp.x(20), y, w, h, r, core::Color565::CARD_BORDER);
        }

        // D-1 Decision: Detect non-ASCII and render summary line instead of garbled CJK glyphs
        // Chinese response is spoken via speaker, terminal receives UTF-8 text via serial dump.
        bool hasNonAscii = false;
        size_t codePointCount = 0;
        for (const char* p = dlg.text; *p != '\0'; ) {
            uint8_t c = static_cast<uint8_t>(*p);
            if (c > 0x7F) hasNonAscii = true;
            codePointCount++;
            if ((c & 0x80) == 0) p += 1;
            else if ((c & 0xE0) == 0xC0) p += 2;
            else if ((c & 0xF0) == 0xE0) p += 3;
            else if ((c & 0xF8) == 0xF0) p += 4;
            else p += 1;
        }

        uint16_t senderColor = (dlg.sender[0] == 'A') // "AI" vs "USER"
                               ? core::Color565::CYBER_BLUE
                               : core::Color565::CYBER_GREEN;
        canvas.text(26, dy + cardPad, dlg.sender, senderColor, 1);

        const float textY = dy + cardPad + rowPitch;
        if (hasNonAscii) {
            char summaryBuf[32];
            snprintf(summaryBuf, sizeof(summaryBuf), "[ZH] %u chars", (unsigned int)codePointCount);
            canvas.text(26, textY, summaryBuf, core::Color565::TEXT_MUTED, 1);
        } else {
            canvas.text(26, textY, dlg.text, core::Color565::WHITE, 1);
        }
    }

    // Pinned to the bottom edge rather than to design y=212, which on a short
    // panel lands inside the second dialog card.
    canvas.text(24, 240.0f - 8.0f - vp.charH(1),
                canvas.compactUi() ? "PWR TALK" : "[PWR: TALK]",
                core::Color565::TEXT_MUTED, 1);
}

} // namespace apps
