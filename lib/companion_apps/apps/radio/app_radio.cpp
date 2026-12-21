#include "apps/radio/app_radio.h"
#include <cstdio>
#include <cstring>

namespace apps {
namespace {
constexpr float MARGIN = 8.0f;
constexpr float LIST_TOP = 32.0f;
constexpr float PLAYER_TOP = 206.0f;
}

const char* RadioApp::categoryName(uint8_t category)
{
    static const char* names[] = {"NEWS", "PODCAST", "MUSIC"};
    return names[category % 3];
}

uint8_t RadioApp::firstInCategory(uint8_t category)
{
    for (uint8_t i = 0; i < core::RADIO_PRESET_COUNT; ++i) {
        if (static_cast<uint8_t>(core::RADIO_PRESETS[i].category) == category) return i;
    }
    return 0;
}

uint16_t RadioApp::statusColorFor(core::RadioPlaybackState state)
{
    switch (state) {
        case core::RadioPlaybackState::PLAYING: return core::Color565::CYBER_GREEN;
        case core::RadioPlaybackState::CONNECTING: return core::Color565::CYBER_BLUE;
        case core::RadioPlaybackState::PAUSED: return core::Color565::CYBER_ORANGE;
        case core::RadioPlaybackState::ERROR_STATE: return core::Color565::CYBER_RED;
        default: return core::Color565::TEXT_MUTED;
    }
}

const char* RadioApp::statusText() const
{
    switch (m_radioMgr.getPlaybackState()) {
        case core::RadioPlaybackState::PLAYING: return "PLAYING";
        case core::RadioPlaybackState::CONNECTING: return "CONNECTING";
        case core::RadioPlaybackState::PAUSED: return "PAUSED";
        case core::RadioPlaybackState::ERROR_STATE: return core::radioErrorText(m_radioMgr.getLastError());
        default: return "STOPPED";
    }
}

void RadioApp::onEnter()
{
    m_browseLeft = 0;
    m_audio = RadioAudioInfo{};
    m_episodeTitle[0] = 0;
    m_cursor = m_radioMgr.getActiveIndex();
    m_category = static_cast<uint8_t>(m_radioMgr.getActivePreset().category);
    m_hasSelection = m_autoCommit;
    m_radioMgr.stop();
    m_radioMgr.setView(m_autoCommit ? core::RadioView::NOW_PLAYING : core::RadioView::STATION_LIST);
    if (m_autoCommit) m_radioMgr.beginConnect();
}

void RadioApp::onExit()
{
    m_browseLeft = 0;
    m_radioMgr.stop();
    m_ring.off();
}

void RadioApp::onUpdate(float deltaTime)
{
    m_radioMgr.update(deltaTime);
    if (m_autoCommit && m_browseLeft > 0) {
        m_browseLeft -= deltaTime;
        if (m_browseLeft <= 0) commitBrowse();
    }
    updateRing(deltaTime);
}

bool RadioApp::onBack()
{
    if (browsing()) return false;
    m_radioMgr.setView(core::RadioView::STATION_LIST);
    m_cursor = m_radioMgr.getActiveIndex();
    m_category = static_cast<uint8_t>(m_radioMgr.getActivePreset().category);
    m_browseLeft = 0;
    return true;
}

void RadioApp::changeCategory(int delta)
{
    m_category = static_cast<uint8_t>((m_category + delta + 3) % 3);
    m_cursor = firstInCategory(m_category);
    m_browseLeft = 0;
}

void RadioApp::stepBrowse(int delta)
{
    // Physical BOOT can reach every category using only down + confirm.
    m_cursor = static_cast<uint8_t>((m_cursor + delta + core::RADIO_PRESET_COUNT) % core::RADIO_PRESET_COUNT);
    m_category = static_cast<uint8_t>(core::RADIO_PRESETS[m_cursor].category);
    if (m_autoCommit) m_browseLeft = BROWSE_COMMIT_S;
}

void RadioApp::stepPlaying(int delta)
{
    const uint8_t category = static_cast<uint8_t>(m_radioMgr.getActivePreset().category);
    uint8_t next = m_radioMgr.getActiveIndex();
    do {
        next = static_cast<uint8_t>((next + delta + core::RADIO_PRESET_COUNT) % core::RADIO_PRESET_COUNT);
    } while (static_cast<uint8_t>(core::RADIO_PRESETS[next].category) != category);
    m_cursor = next;
    m_category = category;
    if (next != m_radioMgr.getActiveIndex()) commitBrowse();
}

void RadioApp::commitBrowse()
{
    m_browseLeft = 0;
    m_audio = RadioAudioInfo{};
    m_episodeTitle[0] = 0;
    m_hasSelection = true;
    m_radioMgr.selectPreset(m_cursor);
}

void RadioApp::contextAction()
{
    if (browsing()) {
        if (!m_hasSelection || m_cursor != m_radioMgr.getActiveIndex()) commitBrowse();
        else {
            m_browseLeft = 0;
            m_radioMgr.setView(core::RadioView::NOW_PLAYING);
        }
    } else m_radioMgr.togglePlayPause();
}

void RadioApp::onIntent(const core::Intent& intent)
{
    switch (intent.type) {
        case core::IntentType::APP_NEXT:
        case core::IntentType::SWIPE_LEFT:
            if (browsing()) changeCategory(1); else stepPlaying(1);
            break;
        case core::IntentType::APP_PREV:
        case core::IntentType::SWIPE_RIGHT:
            if (browsing()) changeCategory(-1); else stepPlaying(-1);
            break;
        case core::IntentType::SWIPE_DOWN:
        case core::IntentType::SWIPE_UP: {
            const int delta = intent.type == core::IntentType::SWIPE_DOWN ? 1 : -1;
            if (!browsing() && m_autoCommit) onBack();
            if (browsing()) stepBrowse(delta); else stepPlaying(delta);
            break;
        }
        case core::IntentType::TAP:
        case core::IntentType::BUTTON_CLICK:
            if (!intent.hasPoint) { contextAction(); break; }
            if (intent.x < 0 || intent.x >= 240 || intent.y < 0 || intent.y >= 240) break;
            if (!browsing()) {
                if (intent.y < 28 && intent.x < 48) onBack();
                else contextAction();
            } else if (intent.y < 28) {
                float start = MARGIN;
                for (uint8_t cat = 0; cat < 3; ++cat) {
                    if (intent.x >= start && intent.x < m_tabEnds[cat]) {
                        m_category = cat;
                        m_cursor = firstInCategory(cat);
                        m_browseLeft = 0;
                        break;
                    }
                    start = m_tabEnds[cat];
                }
            } else if (intent.y >= PLAYER_TOP) {
                if (m_hasSelection) m_radioMgr.setView(core::RadioView::NOW_PLAYING);
            } else if (intent.y >= LIST_TOP) {
                const int hit = static_cast<int>((intent.y - LIST_TOP) / m_rowPitch);
                int row = 0;
                for (uint8_t i = 0; i < core::RADIO_PRESET_COUNT; ++i) {
                    if (static_cast<uint8_t>(core::RADIO_PRESETS[i].category) != m_category) continue;
                    if (row++ == hit + m_firstRow) { m_cursor = i; contextAction(); break; }
                }
            }
            break;
        default: break;
    }
}

void RadioApp::setEpisodeTitle(const char* title)
{
    size_t n = 0;
    if (title) for (; title[n] && n + 1 < sizeof(m_episodeTitle); ++n) {
        const unsigned char c = static_cast<unsigned char>(title[n]);
        m_episodeTitle[n] = c >= 32 && c <= 126 ? static_cast<char>(c) : ' ';
    }
    m_episodeTitle[n] = 0;
}

void RadioApp::textFit(render::GfxCanvas& canvas, float x, float y, float width,
                       const char* text, uint16_t color, uint8_t size)
{
    char out[96];
    std::snprintf(out, sizeof(out), "%s", text ? text : "");
    const auto& vp = canvas.vp();
    const int room = vp.px(width);
    size_t n = std::strlen(out);
    if (canvas.textWidth(out, size) > room) {
        while (n > 0 && canvas.textWidth(out, size) + canvas.textWidth("...", size) > room) out[--n] = 0;
        if (canvas.textWidth("...", size) <= room) std::strcat(out, "...");
    }
    canvas.drawText(vp.x(x), vp.y(y), out, color, size);
}

void RadioApp::onRender(render::GfxCanvas& canvas)
{
    canvas.fillScreen(core::Color565::DARK_BG);
    if (browsing()) renderBrowse(canvas); else renderPlaying(canvas);
}

void RadioApp::renderBrowse(render::GfxCanvas& canvas)
{
    const auto& vp = canvas.vp();
    float x = MARGIN;
    for (uint8_t cat = 0; cat < 3; ++cat) {
        const float width = vp.textWidthDesign(static_cast<int>(std::strlen(categoryName(cat))), 1) + 12;
        m_tabEnds[cat] = x + width;
        canvas.text(x + 4, 10, categoryName(cat), cat == m_category ? core::Color565::CYBER_BLUE : core::Color565::TEXT_MUTED);
        if (cat == m_category) canvas.fillRect(vp.x(x), vp.y(25), vp.px(width - 4), vp.px(2), core::Color565::CYBER_BLUE);
        x += width;
    }
    // Space after MUSIC is reserved for later categories; it has no hit target.
    canvas.drawLine(vp.x(MARGIN), vp.y(28), vp.x(232), vp.y(28), core::Color565::CARD_BORDER);
    m_rowPitch = vp.charH() + 20;
    uint8_t count = 0, selected = 0;
    for (uint8_t i = 0; i < core::RADIO_PRESET_COUNT; ++i) {
        if (static_cast<uint8_t>(core::RADIO_PRESETS[i].category) == m_category) {
            if (i == m_cursor) selected = count;
            ++count;
        }
    }
    const int rows = static_cast<int>((PLAYER_TOP - LIST_TOP) / m_rowPitch);
    m_firstRow = selected >= rows ? static_cast<uint8_t>(selected - rows + 1) : 0;
    int row = 0;
    for (uint8_t i = 0; i < core::RADIO_PRESET_COUNT; ++i) {
        const auto& preset = core::RADIO_PRESETS[i];
        if (static_cast<uint8_t>(preset.category) != m_category) continue;
        const int visible = row++ - m_firstRow;
        if (visible < 0 || visible >= rows) continue;
        const float y = LIST_TOP + visible * m_rowPitch;
        if (i == m_cursor) {
            canvas.fillRect(vp.x(MARGIN), vp.y(y), vp.px(224), vp.px(m_rowPitch - 2), core::Color565::CARD_BG);
            canvas.fillRect(vp.x(MARGIN), vp.y(y), vp.px(3), vp.px(m_rowPitch - 2), core::Color565::CYBER_BLUE);
        }
        char bitrate[12];
        std::snprintf(bitrate, sizeof(bitrate), "%uk", preset.bitrateKbps);
        const float reserved = vp.textWidthDesign(static_cast<int>(std::strlen(bitrate)), 1) + 8;
        textFit(canvas, 16, y + 8, 216 - reserved, preset.name,
                i == m_cursor ? core::Color565::WHITE : core::Color565::TEXT_MUTED);
        canvas.textRight(230, y + 8, bitrate, core::Color565::TEXT_MUTED);
    }
    if (count > rows) canvas.fillRect(vp.x(235), vp.y(LIST_TOP + m_firstRow * 4), vp.px(2), vp.px(18), core::Color565::CYBER_BLUE);
    canvas.drawLine(vp.x(8), vp.y(PLAYER_TOP), vp.x(232), vp.y(PLAYER_TOP), core::Color565::CARD_BORDER);
    textFit(canvas, 8, 212, 208, statusText(), statusColorFor(m_radioMgr.getPlaybackState()));
    textFit(canvas, 8, 226, 208, m_hasSelection ? m_radioMgr.getActivePreset().name : "Select a station", core::Color565::WHITE);
    if (m_hasSelection) canvas.text(224, 218, ">", core::Color565::CYBER_BLUE);
}

void RadioApp::renderPlaying(render::GfxCanvas& canvas)
{
    const auto& vp = canvas.vp();
    const uint8_t category = static_cast<uint8_t>(m_radioMgr.getActivePreset().category);
    char line[96];
    std::snprintf(line, sizeof(line), "< %s", categoryName(category));
    canvas.text(8, 10, line, core::Color565::CYBER_BLUE);
    canvas.drawLine(vp.x(8), vp.y(28), vp.x(232), vp.y(28), core::Color565::CARD_BORDER);
    const uint8_t size = vp.getWidth() >= 200 ? 2 : 1;
    textFit(canvas, 8, 40, 224, m_radioMgr.getActivePreset().name, core::Color565::WHITE, size);
    if (m_audio.sampleRate && m_audio.channels) {
        std::snprintf(line, sizeof(line), "MP3 %uk %lu.%lukHz", m_audio.bitrateKbps,
                      static_cast<unsigned long>(m_audio.sampleRate / 1000),
                      static_cast<unsigned long>((m_audio.sampleRate % 1000) / 100));
        textFit(canvas, 8, 68, 224, line, core::Color565::TEXT_MUTED);
        canvas.text(8, 82, m_audio.channels == 2 ? "stereo" : "mono", core::Color565::TEXT_MUTED);
    } else canvas.text(8, 68, "Audio info pending", core::Color565::TEXT_MUTED);
    if (m_episodeTitle[0]) {
        const size_t columns = static_cast<size_t>(224 / vp.charW());
        char first[96];
        std::snprintf(first, sizeof(first), "%.*s", static_cast<int>(columns), m_episodeTitle);
        textFit(canvas, 8, 104, 224, first, core::Color565::WHITE);
        if (std::strlen(m_episodeTitle) > columns) textFit(canvas, 8, 118, 224, m_episodeTitle + columns, core::Color565::WHITE);
    }
    const uint8_t percent = m_audio.bufferPercent > 100 ? 100 : m_audio.bufferPercent;
    for (int i = 0; i < 8; ++i) {
        canvas.fillRect(vp.x(8 + i * 28), vp.y(144), vp.px(25), vp.px(8), core::Color565::CARD_BORDER);
        const int filled = static_cast<int>(percent) * 8 - i * 100;
        if (filled > 0) canvas.fillRect(vp.x(8 + i * 28), vp.y(144), vp.px(25 * (filled > 100 ? 100 : filled) / 100.0f), vp.px(8), core::Color565::CYBER_BLUE);
    }
    std::snprintf(line, sizeof(line), "BUFFER %u%%  WAITS %lu", percent, static_cast<unsigned long>(m_audio.starves));
    textFit(canvas, 8, 158, 224, line, core::Color565::TEXT_MUTED);
    textFit(canvas, 8, 176, 224, statusText(), statusColorFor(m_radioMgr.getPlaybackState()));
    if (m_radioMgr.getPlaybackState() == core::RadioPlaybackState::ERROR_STATE) {
        const auto error = m_radioMgr.getLastError();
        const char* hint = error == core::RadioError::NO_NETWORK ? "Open Settings > WiFi" :
            error == core::RadioError::DECODE_FAILED ? "Codec/format not playable" :
            error == core::RadioError::STATION_OFFLINE || error == core::RadioError::CONNECT_FAILED ? "Try another station" : "";
        textFit(canvas, 8, 190, 224, hint, core::Color565::TEXT_MUTED);
        std::snprintf(line, sizeof(line), "Retry in %us", static_cast<unsigned>(std::ceil(m_radioMgr.retryRemainingSeconds())));
        textFit(canvas, 8, 204, 224, line, core::Color565::TEXT_MUTED);
    }
    canvas.drawLine(vp.x(8), vp.y(222), vp.x(232), vp.y(222), core::Color565::CARD_BORDER);
    textFit(canvas, 8, 240 - vp.charH() - 2, 224, "ENTER: PAUSE  BACK: LIST", core::Color565::TEXT_MUTED);
}

void RadioApp::updateRing(float deltaTime)
{
    switch (m_radioMgr.getPlaybackState()) {
        case core::RadioPlaybackState::CONNECTING:
            m_ring.setPattern(core::LedPattern::CHASE, core::LedPalette::BLUE, 1.5f); break;
        case core::RadioPlaybackState::PLAYING:
            m_ring.setPattern(core::LedPattern::METER, core::LedPalette::GREEN);
            for (uint8_t i = 0; i < core::LED_RING_COUNT && i < core::SPECTRUM_BANDS; ++i) m_ring.setBand(i, m_radioMgr.getSpectrumBand(i));
            break;
        case core::RadioPlaybackState::PAUSED:
            m_ring.setPattern(core::LedPattern::SOLID, core::LedPalette::AMBER.scaled(0.35f)); break;
        case core::RadioPlaybackState::ERROR_STATE:
            m_ring.setPattern(core::LedPattern::BLINK, core::LedPalette::RED, 1.5f); break;
        default: m_ring.off(); break;
    }
    m_ring.update(deltaTime);
}
} // namespace apps
