#include "companion_canvas.h"

#include <Arduino.h>

#include "display.h"

TouchLcdCompanionCanvas::TouchLcdCompanionCanvas(lgfx::LovyanGFX& display)
    : m_display(display), m_sprite(&display), m_target(&display) {}

TouchLcdCompanionCanvas::~TouchLcdCompanionCanvas() {
    m_sprite.deleteSprite();
}

bool TouchLcdCompanionCanvas::begin() {
    setScreenSize(m_display.width(), m_display.height());
    m_sprite.setColorDepth(16);
    m_sprite.setPsram(true);
    m_buffered = m_sprite.createSprite(m_display.width(), m_display.height()) != nullptr;
    m_target = m_buffered ? static_cast<lgfx::LovyanGFX*>(&m_sprite) : &m_display;

    if (!m_buffered) {
        Serial.println("[companion] frame buffer unavailable; using direct LCD rendering");
    } else {
        Serial.println("[companion] 240x240 RGB565 frame buffer allocated in PSRAM");
    }
    return true;
}

void TouchLcdCompanionCanvas::present() {
    if (m_buffered) m_sprite.pushSprite(0, 0);
}

void TouchLcdCompanionCanvas::fillScreen(uint16_t color) { target().fillScreen(color); }
void TouchLcdCompanionCanvas::drawPixel(int16_t x, int16_t y, uint16_t color) { target().drawPixel(x, y, color); }
void TouchLcdCompanionCanvas::drawLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint16_t color) { target().drawLine(x0, y0, x1, y1, color); }
void TouchLcdCompanionCanvas::drawRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) { target().drawRect(x, y, w, h, color); }
void TouchLcdCompanionCanvas::fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) { target().fillRect(x, y, w, h, color); }
void TouchLcdCompanionCanvas::drawRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color) { target().drawRoundRect(x, y, w, h, r, color); }
void TouchLcdCompanionCanvas::fillRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color) { target().fillRoundRect(x, y, w, h, r, color); }
void TouchLcdCompanionCanvas::drawCircle(int16_t x, int16_t y, int16_t r, uint16_t color) { target().drawCircle(x, y, r, color); }
void TouchLcdCompanionCanvas::fillCircle(int16_t x, int16_t y, int16_t r, uint16_t color) { target().fillCircle(x, y, r, color); }

void TouchLcdCompanionCanvas::drawText(int16_t x, int16_t y, const char* text,
                                       uint16_t color, uint8_t size) {
    if (text == nullptr) return;
    target().setTextSize(size < 1 ? 1 : size);
    target().setTextColor(color);
    target().setTextWrap(false);
    target().setCursor(x, y);
    target().print(text);
}
