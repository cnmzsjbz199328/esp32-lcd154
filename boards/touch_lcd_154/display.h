#pragma once
#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include "bsp_pins.h"
#include "bsp.h"

class BspLGFX : public lgfx::LGFX_Device {
    lgfx::Panel_ST7789 _panel;
    lgfx::Bus_SPI      _bus;
public:
    BspLGFX() {
        {
            auto cfg = _bus.config();
            cfg.spi_host   = BSP_LCD_SPI_HOST;
            cfg.spi_mode   = 0;
            cfg.freq_write = BSP_LCD_SPI_FREQ;
            cfg.pin_sclk   = BSP_PIN_LCD_SCLK;
            cfg.pin_mosi   = BSP_PIN_LCD_MOSI;
            cfg.pin_miso   = BSP_PIN_LCD_MISO;
            cfg.pin_dc     = BSP_PIN_LCD_DC;
            _bus.config(cfg);
            _panel.setBus(&_bus);
        }
        {
            auto cfg = _panel.config();
            cfg.pin_cs        = BSP_PIN_LCD_CS;
            cfg.pin_rst       = BSP_PIN_LCD_RST;
            cfg.memory_width  = BSP_LCD_MEM_W;
            cfg.memory_height = BSP_LCD_MEM_H;
            cfg.panel_width   = BSP_LCD_W;
            cfg.panel_height  = BSP_LCD_H;
            cfg.offset_x      = BSP_LCD_OFFSET_X;
            cfg.offset_y      = BSP_LCD_OFFSET_Y;
            cfg.invert        = BSP_LCD_INVERT;
            cfg.rgb_order     = BSP_LCD_RGB_ORDER;
            _panel.config(cfg);
        }
        setPanel(&_panel);
    }
};

extern BspLGFX lcd;

void bsp_display_init(uint8_t rotation = 0);
void bsp_display_calibration_pattern(void);
/* Backlight in percent, read back from the LEDC duty (board.cpp); -1 before
 * bsp_display_set_brightness() was first called. */
extern "C" int bsp_display_get_brightness(void);
