#include "display.h"
#include "bsp.h"

void bsp_backlight(bool on);

BspLGFX lcd;

void bsp_display_init(uint8_t rotation)
{
    lcd.init();
    lcd.setRotation(rotation);
    lcd.fillScreen(TFT_BLACK);
    /* 先清屏再开背光：ST7789 上电 GRAM 是随机的，先亮会闪一屏雪花 */
    // Start the same PWM path used by Settings and Gemini. A GPIO-only boot
    // left the brightness getter unavailable until the first manual change.
    bsp_display_set_brightness(100);
}

void bsp_display_calibration_pattern(void)
{
    static const uint16_t ruler[4] = { TFT_RED, TFT_GREEN, TFT_BLUE, TFT_YELLOW };

    lcd.fillScreen(TFT_BLACK);

    const int w = lcd.width();
    const int h = lcd.height();
    const int len = w - 48;

    for (int i = 0; i < 4; i++) {
        lcd.drawFastHLine(24,         i, len, ruler[i]);
        lcd.drawFastHLine(24, h - 1 - i, len, ruler[i]);
        lcd.drawFastVLine(i,         24, len, ruler[i]);
        lcd.drawFastVLine(w - 1 - i, 24, len, ruler[i]);
    }

    lcd.fillRect(8, 8, 10, 10, TFT_WHITE);
    lcd.drawFastHLine(0, h / 2, w, TFT_WHITE);
    lcd.drawFastVLine(w / 2, 0, h, TFT_WHITE);
}

/* ── UI 接口在 1.54 板级上的基础实现 ───────── */

void bsp_ui_init(void)
{
    bsp_display_init(0);
    bsp_ui_clear();
}

void bsp_ui_clear(void)
{
    lcd.fillScreen(TFT_BLACK);
    lcd.setCursor(0, 0);
    /* 必须是 1 倍：2 倍时 240x240 只剩 15 行，自检 6 项加换行就把末行
     * "N PASS / M WARN / K FAIL" 挤出屏幕 —— 那行是 EVALUATION.md B2 的判读锚点。
     * v0.2.0 实机烧录就踩了这个坑。 */
    lcd.setTextSize(1);
    lcd.setTextColor(TFT_WHITE, TFT_BLACK);
}

void bsp_ui_printf(const char* fmt, ...)
{
    char buf[128];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    lcd.print(buf);
    /* 同时打到串口。此前只写 LCD，于是自检 11 行与末行
     * "N PASS / M WARN / K FAIL" 只能用眼睛看 240x240 的屏 ——
     * 而 EVALUATION.md B2/B3 要求的正是「烧录后读串口」并与基线 diff。
     * 判读锚点抓不下来，实机验证的结论就没法留档、更没法回归比对。
     * 只镜像 bsp_ui_printf：bsp_ui_status() 是 500ms 一次的刷新行，
     * 镜像它会把日志淹掉，那条本来就是给屏幕看的。 */
    Serial.print(buf);
}

void bsp_ui_status(int line, const char* fmt, ...)
{
    char buf[128];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    const int y = line * 8;
    lcd.fillRect(0, y, lcd.width(), 8, TFT_BLACK);
    lcd.setCursor(0, y);
    lcd.print(buf);
}

void bsp_ui_bar(int slot, uint16_t value, uint16_t max)
{
    const int y = 200 + slot * 12;
    int w = (int)((float)value / max * (lcd.width() - 20));
    if (w < 0) w = 0;
    if (w > lcd.width() - 20) w = lcd.width() - 20;

    lcd.fillRect(10, y, lcd.width() - 20, 10, TFT_DARKGREY);
    lcd.fillRect(10, y, w, 10, TFT_GREEN);
}

void bsp_ui_flush(void)
{
    // LCD 实时刷新，空实现
}

uint16_t bsp_ui_cols(void)
{
    return lcd.width() / 6;
}

uint16_t bsp_ui_rows(void)
{
    return lcd.height() / 8;
}
