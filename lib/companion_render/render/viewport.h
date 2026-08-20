#ifndef RENDER_VIEWPORT_H
#define RENDER_VIEWPORT_H

#include "core/types.h"

namespace render {

/**
 * @brief Maps the fixed design space every app is authored in onto the real panel.
 *
 * All sub-app layouts are written against a 240x240 design grid. A Viewport
 * turns those design coordinates into physical pixels for whatever panel is
 * actually attached (Waveshare 240x240, Cardputer 240x135, ...).
 *
 * The transform is a UNIFORM scale plus centering, never an independent x/y
 * stretch: the science lab draws planet orbits, pendulum bobs and status dots
 * as circles, and a non-uniform scale would turn every one of them into an
 * ellipse. On a non-square panel the short axis is filled and the long axis is
 * letterboxed.
 *
 *   240x240 -> scale 1.0,    no letterboxing
 *   240x135 -> scale 0.5625, 135x135 of content centred with 52px bars
 *
 * Text is the one exception: drawText takes an integer font multiplier, so
 * glyphs cannot be scaled fractionally and a size-1 glyph stays 6x8 px however
 * small the panel is. On a 128x128 screen that leaves room for 21 characters
 * across, against the 40 the layouts were authored for. That is a layout
 * problem, not a rounding problem, and it has two halves:
 *
 *   - a single string running off the edge â€” handled by GfxCanvas::text(),
 *     which fits the font size and clips;
 *   - two strings that each fit landing on top of each other â€” NOT handled by
 *     clipping, because clipping is per-string and blind to what is already on
 *     the panel. Reserve horizontal space with charW()/textWidthDesign() below
 *     rather than with a hardcoded design-unit constant, and check the result
 *     with tools/layout_probe.cpp, which reports both.
 */
class Viewport {
public:
    // Design space all app layouts are expressed in.
    static constexpr int16_t DESIGN_WIDTH  = 240;
    static constexpr int16_t DESIGN_HEIGHT = 240;

    // Default font cell of both LovyanGFX and M5GFX: a 5x7 glyph in a 6x8 box,
    // multiplied by the size argument to drawText.
    static constexpr int16_t GLYPH_W = 6;
    static constexpr int16_t GLYPH_H = 8;

    static constexpr int16_t BASE_WIDTH  = DESIGN_WIDTH;
    static constexpr int16_t BASE_HEIGHT = DESIGN_HEIGHT;
    static constexpr float   GRID_DIVISIONS = 10.0f; // 10 units across the short axis

    Viewport(int16_t screenW = DESIGN_WIDTH, int16_t screenH = DESIGN_HEIGHT)
        : m_width(screenW), m_height(screenH) {
        float sx = static_cast<float>(screenW) / static_cast<float>(DESIGN_WIDTH);
        float sy = static_cast<float>(screenH) / static_cast<float>(DESIGN_HEIGHT);
        m_scale = (sx < sy) ? sx : sy;

        // Centre the scaled design area inside the physical panel.
        m_originX = static_cast<int16_t>((static_cast<float>(screenW) - DESIGN_WIDTH  * m_scale) * 0.5f);
        m_originY = static_cast<int16_t>((static_cast<float>(screenH) - DESIGN_HEIGHT * m_scale) * 0.5f);

        float minDim = (screenW < screenH) ? static_cast<float>(screenW) : static_cast<float>(screenH);
        m_u = minDim / GRID_DIVISIONS;
    }

    // --- Design space -> physical pixels ---

    // Scale a length (radius, width, height, spacing).
    int16_t px(float designLen) const { return roundToI16(designLen * m_scale); }

    // Map a design coordinate, including the centering offset.
    int16_t x(float designX) const { return static_cast<int16_t>(m_originX + px(designX)); }
    int16_t y(float designY) const { return static_cast<int16_t>(m_originY + px(designY)); }

    // Inverse map: physical pixel -> design coordinate. Used to translate touch
    // input back into the space the layouts were authored in.
    float toDesignX(int16_t physX) const {
        return (static_cast<float>(physX) - static_cast<float>(m_originX)) / m_scale;
    }
    float toDesignY(int16_t physY) const {
        return (static_cast<float>(physY) - static_cast<float>(m_originY)) / m_scale;
    }

    // --- Text metrics ---
    //
    // There is no Viewport::fontSize(): scaling a font multiplier by m_scale
    // sounds right but reads badly. On the 128x128 panel it rounds 2 down to 1,
    // so a heading loses its emphasis even when the shorter string it holds
    // would have fitted at size 2. GfxCanvas picks the size by fitting instead â€”
    // largest multiplier up to the requested one that still fits the space.

    // Width in pixels of `chars` glyphs at a font size.
    int16_t textWidthPx(int chars, uint8_t physSize) const {
        return static_cast<int16_t>(chars * GLYPH_W * physSize);
    }
    int16_t textHeightPx(uint8_t physSize) const {
        return static_cast<int16_t>(GLYPH_H * physSize);
    }

    // --- Text metrics in DESIGN units ---
    //
    // This is the pair of numbers a layout actually needs, and the reason the
    // 128x128 panel garbled text for so long.
    //
    // Geometry scales by m_scale; glyphs do not. So a character that costs 6
    // design units on the 240x240 grid costs 6/0.533 = 11.25 design units on the
    // 128x128 panel â€” every string is 1.875x wider *relative to the layout* than
    // it was authored, while every gap between elements shrank with the scale.
    // A layout that reserves space with a hardcoded design-unit constant is
    // therefore correct on exactly one panel size and overlaps on every smaller
    // one. tools/layout_probe.cpp reports those collisions.
    //
    // The fix is to reserve space with these instead of with a constant:
    //
    //     const float valueX = labelX + vp.textWidthDesign(strlen(label), 1)
    //                        + vp.charW();          // one space column
    //
    // charW()/charH() are the width and height of one glyph cell expressed in
    // design units, so they grow as the panel shrinks â€” which is exactly the
    // behaviour a text-adjacent layout wants.
    float charW(uint8_t physSize = 1) const {
        return static_cast<float>(GLYPH_W * physSize) / m_scale;
    }
    float charH(uint8_t physSize = 1) const {
        return static_cast<float>(GLYPH_H * physSize) / m_scale;
    }
    float textWidthDesign(size_t chars, uint8_t physSize = 1) const {
        return static_cast<float>(chars) * charW(physSize);
    }

    // How many size-`physSize` characters fit across the whole panel. On the
    // 128x128 board this is 21 at size 1 and 10 at size 2 â€” useful for deciding
    // whether a heading can afford the larger font before asking for it.
    int columns(uint8_t physSize = 1) const {
        const int16_t cell = static_cast<int16_t>(GLYPH_W * (physSize < 1 ? 1 : physSize));
        return m_width / cell;
    }
    int rows(uint8_t physSize = 1) const {
        const int16_t cell = static_cast<int16_t>(GLYPH_H * (physSize < 1 ? 1 : physSize));
        return m_height / cell;
    }

    // --- Grid unit "u" (1u = one tenth of the short axis) ---
    int16_t u2px(float units) const { return roundToI16(units * m_u); }
    float   getUnit() const { return m_u; }

    int16_t getWidth()   const { return m_width; }
    int16_t getHeight()  const { return m_height; }
    float   getScale()   const { return m_scale; }
    int16_t getOriginX() const { return m_originX; }
    int16_t getOriginY() const { return m_originY; }

private:
    static int16_t roundToI16(float v) {
        return static_cast<int16_t>((v < 0.0f) ? (v - 0.5f) : (v + 0.5f));
    }

    int16_t m_width{DESIGN_WIDTH};
    int16_t m_height{DESIGN_HEIGHT};
    float   m_scale{1.0f};
    int16_t m_originX{0};
    int16_t m_originY{0};
    float   m_u{24.0f}; // 1 unit in pixels
};

} // namespace render

#endif // RENDER_VIEWPORT_H
