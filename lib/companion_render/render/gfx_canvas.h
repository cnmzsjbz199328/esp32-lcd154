#ifndef RENDER_GFX_CANVAS_H
#define RENDER_GFX_CANVAS_H

#include <cstddef>

#include "core/types.h"
#include "render/viewport.h"

namespace render {

// Hardware-agnostic graphics canvas interface.
//
// Carries the Viewport that maps the shared 240x240 design space onto whatever
// panel this canvas draws to. Platform adapters call setScreenSize() once the
// display is initialised (panel dimensions are not reliable before init()).
class GfxCanvas {
public:
    virtual ~GfxCanvas() = default;

    const Viewport& vp() const { return m_viewport; }

    void setScreenSize(int16_t screenW, int16_t screenH) {
        m_viewport = Viewport(screenW, screenH);
    }

    virtual void fillScreen(uint16_t color) = 0;
    virtual void drawPixel(int16_t x, int16_t y, uint16_t color) = 0;
    virtual void drawLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint16_t color) = 0;
    virtual void drawRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) = 0;
    virtual void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) = 0;
    virtual void drawRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color) = 0;
    virtual void fillRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color) = 0;
    virtual void drawCircle(int16_t x, int16_t y, int16_t r, uint16_t color) = 0;
    virtual void fillCircle(int16_t x, int16_t y, int16_t r, uint16_t color) = 0;
    virtual void drawText(int16_t x, int16_t y, const char* text, uint16_t color, uint8_t size = 1) = 0;

    virtual bool compactUi() const { return false; }
    virtual int16_t textWidth(const char* text, uint8_t size = 1) const {
        return text ? m_viewport.textWidthPx(static_cast<int>(strLen(text)), size) : 0;
    }

    // --- Text ---
    //
    // Apps should call these rather than drawText() directly. drawText() is the
    // raw hardware call: it takes physical pixels, a font multiplier it will not
    // question, and will happily run a long string off the side of the panel.
    // These wrap it with the three things every call site needs:
    //
    //   1. design-space -> pixel mapping via the Viewport
    //   2. a font multiplier that fits â€” the requested size where there is room
    //      for it, stepped down toward 1 where there is not
    //   3. clipping, so a string that still does not fit at size 1 is truncated
    //      instead of spilling past the right edge
    //
    // Clipping matters because glyphs do not scale fractionally. On the 128x128
    // LCD-0.85 panel geometry shrinks to 0.53 but a size-1 glyph is still 6px
    // wide, so only 21 characters fit across a screen the layouts were authored
    // for at 40. tools/layout_probe.cpp reports which strings hit that limit.

    // Text anchored at its top-left corner, in design space.
    void text(float dx, float dy, const char* str, uint16_t color, uint8_t designSize = 1) {
        textPx(m_viewport.x(dx), m_viewport.y(dy), str, color, designSize);
    }

    // Text anchored so its RIGHT edge sits at dx. Use for values pinned to the
    // right of a bar (battery percentage, elapsed time): a fixed left anchor
    // chosen against a 240px screen lands far too close to the edge on a 128px
    // one, and the string then gets clipped.
    void textRight(float dx, float dy, const char* str, uint16_t color, uint8_t designSize = 1) {
        if (!str) return;
        const int16_t right = m_viewport.x(dx);
        const uint8_t fs = chooseSize(right, strLen(str), designSize);
        const int16_t w  = m_viewport.textWidthPx(static_cast<int>(strLen(str)), fs);
        textPxScaled(static_cast<int16_t>(right - w), m_viewport.y(dy), str, color, fs);
    }

    // Text centred horizontally on dx.
    void textCentered(float dx, float dy, const char* str, uint16_t color, uint8_t designSize = 1) {
        if (!str) return;
        const int16_t cx = m_viewport.x(dx);
        // Room is whichever side of the centre runs out first.
        const int16_t room = static_cast<int16_t>(
            2 * ((cx < m_viewport.getWidth() - cx) ? cx : (m_viewport.getWidth() - cx)));
        const uint8_t fs = chooseSize(room, strLen(str), designSize);
        const int16_t w  = m_viewport.textWidthPx(static_cast<int>(strLen(str)), fs);
        textPxScaled(static_cast<int16_t>(cx - w / 2), m_viewport.y(dy), str, color, fs);
    }

    // The font multiplier text() would actually use for this string at this
    // anchor â€” which is not always the one requested, because chooseSize()
    // steps down until the string fits.
    //
    // A layout that stacks rows has to know this: asking for size 2 and getting
    // size 1 changes the row's height by 8px, and advancing the cursor by the
    // requested height instead of the real one is how the next row ends up
    // painted on top of this one. Reserve with charH(fittedSize(...)).
    uint8_t fittedSize(float dx, const char* str, uint8_t designSize = 1) const {
        if (!str) return (designSize < 1) ? 1 : designSize;
        return chooseSize(static_cast<int16_t>(m_viewport.getWidth() - m_viewport.x(dx)),
                          strLen(str), designSize);
    }

    // Physical-pixel anchor, design-space font size. For the few call sites that
    // already have a pixel coordinate in hand.
    void textPx(int16_t x, int16_t y, const char* str, uint16_t color, uint8_t designSize = 1) {
        if (!str) return;
        textPxScaled(x, y, str, color,
                     chooseSize(static_cast<int16_t>(m_viewport.getWidth() - x),
                                strLen(str), designSize));
    }

    // High-level Cyberpunk UI Primitives.
    // Arguments are in 240x240 DESIGN space; the Viewport maps them to pixels.

    virtual void drawCyberBackground(float uptime) {
        (void)uptime;
        fillScreen(core::Color565::DARK_BG);
        // Grid lines every 1u, spanning the whole physical panel so the
        // letterbox bars on a non-square screen are not left bare.
        uint16_t gridColor = 0x08A4; // Very faint dark teal
        int16_t step = m_viewport.u2px(1.0f);
        if (step < 1) step = 1;
        for (int16_t px = 0; px < m_viewport.getWidth(); px += step) {
            drawLine(px, 0, px, m_viewport.getHeight(), gridColor);
        }
        for (int16_t py = 0; py < m_viewport.getHeight(); py += step) {
            drawLine(0, py, m_viewport.getWidth(), py, gridColor);
        }
    }

    virtual void drawCyberCard(float dx, float dy, float dw, float dh, const char* title, uint16_t accentColor) {
        int16_t x = m_viewport.x(dx);
        int16_t y = m_viewport.y(dy);
        int16_t w = m_viewport.px(dw);
        int16_t h = m_viewport.px(dh);
        int16_t r = m_viewport.px(8.0f);

        fillRoundRect(x, y, w, h, r, core::Color565::CARD_BG);
        drawRoundRect(x, y, w, h, r, core::Color565::CARD_BORDER);

        // Neon Top Accent Line
        int16_t inset = m_viewport.px(12.0f);
        drawLine(x + inset, y, x + w - inset, y, accentColor);

        // Header Title
        if (title && title[0] != '\0') {
            textPx(static_cast<int16_t>(x + inset),
                   static_cast<int16_t>(y + m_viewport.px(10.0f)), title, accentColor, 1);
        }
    }

protected:
    // Reports a string that had to be cut to fit the panel. Clipping stops text
    // spilling off the edge, but a truncated label is still a layout bug â€” it is
    // just a quiet one. tools/layout_probe.cpp overrides this to name them.
    // Only reached on the truncation path, so it costs nothing per frame once a
    // layout fits.
    virtual void onTextTruncated(const char* full, size_t shownChars) {
        (void)full; (void)shownChars;
    }

    Viewport m_viewport;

private:
    // <cstring> is deliberately not pulled into this header, which every app
    // includes; a length walk is two lines.
    static size_t strLen(const char* s) {
        size_t n = 0;
        while (s[n] != '\0') ++n;
        return n;
    }

    // Largest multiplier up to `designSize` whose glyphs still fit `available`
    // pixels. Never returns 0: at size 1 the string is clipped instead.
    static uint8_t chooseSize(int16_t available, size_t len, uint8_t designSize) {
        uint8_t s = (designSize < 1) ? 1 : designSize;
        while (s > 1 &&
               static_cast<int32_t>(len) * Viewport::GLYPH_W * s > available) {
            --s;
        }
        return s;
    }

    void textPxScaled(int16_t x, int16_t y, const char* str, uint16_t color, uint8_t physSize) {
        if (!str || str[0] == '\0') return;

        const int16_t cell = static_cast<int16_t>(Viewport::GLYPH_W * physSize);
        const int16_t room = static_cast<int16_t>(m_viewport.getWidth() - x);
        if (room < cell) return; // not even one glyph fits; drawing would spill

        const size_t len = strLen(str);
        const size_t fits = static_cast<size_t>(room / cell);
        if (len <= fits) {
            drawText(x, y, str, color, physSize);
            return;
        }

        // Truncate into a stack buffer: CLAUDE.md forbids heap allocation in the
        // render loop, and this runs every frame.
        char buf[64];
        size_t n = fits;
        if (n > sizeof(buf) - 1) n = sizeof(buf) - 1;
        // Dialog text is UTF-8 and a CJK codepoint is three bytes, so cutting at
        // a byte count can slice one in half and leave a mojibake glyph on
        // screen. Back off to the last codepoint boundary â€” continuation bytes
        // match 0b10xxxxxx. core::VoiceAssistantEngine::copyUtf8 does the same
        // for the buffers it fills; this is the drawing side of it.
        while (n > 0 && (static_cast<unsigned char>(str[n]) & 0xC0) == 0x80) --n;
        for (size_t i = 0; i < n; ++i) buf[i] = str[i];
        buf[n] = '\0';
        onTextTruncated(str, n);
        drawText(x, y, buf, color, physSize);
    }
};

} // namespace render

#endif // RENDER_GFX_CANVAS_H
