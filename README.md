# esp32-lcd154

Firmware for the Waveshare **ESP32-S3-Touch-LCD-1.54** board: a standalone
device (touchscreen + IMU + audio in/out + SD + battery) that also accepts
remote input over BLE from a Cardputer controller, using a shared
input-equivalence protocol — any UI reachable from the Cardputer must be
equally reachable from the board's own touch/buttons.

This is the formal development workspace for that board. It was
bootstrapped from a larger 5-board reference monorepo (`../esp32_test`) and
trimmed down to just this one board's code; that repo and the Cardputer
controller firmware (`../cardputer-adv`) remain useful as read-only
reference, but are no longer edited from here — see `CLAUDE.md` for the
full split.

## Hardware

- ESP32-S3R8 (16MB flash / 8MB PSRAM)
- 240x240 SPI LCD (ST7789) with CST816S capacitive touch
- QMI8658C 6-axis IMU (accel + gyro)
- ES8311 (audio out) + ES7210 (dual-mic audio in), shared I2S
- microSD (SD_MMC 4-bit)
- Battery + charge-status monitoring

## Build

Requires [PlatformIO](https://platformio.org/).

```bash
pio run -e touch_lcd_154              # build
pio run -e touch_lcd_154 -t upload    # build + flash over USB
pio device monitor                    # serial monitor, 115200 baud
```

WiFi credentials (optional, only needed for the on-device WiFi setup flow):
copy `boards/touch_lcd_154/wifi_secret.h.example` to `wifi_secret.h` in the
same directory and fill in real values. That file is gitignored.

## Status

The board boots into an on-screen Home launcher (Settings, Gravity Ball
Demo, Dashboard) driven identically by local touch/buttons or by BLE remote
input from a Cardputer. The Home entry that used to be XiaoZhi is now the
Gemini Agent voice/text assistant (Gemini Live API over verified TLS); see
`docs/GEMINI_AGENT_PORT_PLAN.md` for its design, what has been verified and
what has not yet been tested on hardware. API keys are written to the board
over USB with `tools/gemini/provision_key.py`, never built into firmware.

See `CLAUDE.md` for architecture details (BSP abstraction layer, BLE
protocol, dependency rules) aimed at whoever — human or agent — is about to
modify this code.
