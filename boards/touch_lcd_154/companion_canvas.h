#pragma once

#include <LovyanGFX.hpp>

#include "render/gfx_canvas.h"

// Board adapter for the hardware-neutral companion renderer. The adapter owns
// one 240x240 RGB565 sprite when PSRAM is available and otherwise draws directly
// to the already-initialised LCD. Allocation is performed once on page entry;
// app update/render paths never allocate.
class TouchLcdCompanionCanvas final : public render::GfxCanvas {
public:
    explicit TouchLcdCompanionCanvas(lgfx::LovyanGFX& display);
    ~TouchLcdCompanionCanvas() override;

    bool begin();
    void present();
    bool buffered() const { return m_buffered; }

    void fillScreen(uint16_t color) override;
    void drawPixel(int16_t x, int16_t y, uint16_t color) override;
    void drawLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint16_t color) override;
    void drawRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) override;
    void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) override;
    void drawRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color) override;
    void fillRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color) override;
    void drawCircle(int16_t x, int16_t y, int16_t r, uint16_t color) override;
    void fillCircle(int16_t x, int16_t y, int16_t r, uint16_t color) override;
    void drawText(int16_t x, int16_t y, const char* text, uint16_t color, uint8_t size) override;

private:
    lgfx::LovyanGFX& target() { return *m_target; }

    lgfx::LovyanGFX& m_display;
    lgfx::LGFX_Sprite m_sprite;
    lgfx::LovyanGFX* m_target{nullptr};
    bool m_buffered{false};
};
