# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

Firmware for the Waveshare **ESP32-S3-Touch-LCD-1.54** board (`touch_lcd_154`),
running as an independent, standalone device that is *also* remote-controllable
over BLE by a separate Cardputer controller device. This is the formal
development workspace — it is bootstrapped from, but now independent of, two
sibling reference projects:

- `../esp32_test` — a 5-board ecosystem monorepo (this workspace's
  `boards/touch_lcd_154/`, `lib/`, `src/main.cpp`, and `platformio.ini`
  structure were copied from there and then trimmed to this one board). It
  defines the BLE wire protocol and the multi-board architecture patterns
  this workspace follows.
- `../cardputer-adv` — the ESP-IDF firmware for the Cardputer controller
  device that will drive this board over BLE.

**Treat both as read-only reference material, not as part of this build.**
Do not edit files there; port/adapt patterns into this workspace instead.

## Commands

```bash
pio run -e touch_lcd_154              # build
pio run -e touch_lcd_154 -t upload    # build + flash over USB
pio device monitor                    # serial monitor (115200 baud)
pio run -e touch_lcd_154 -t clean     # clean build artifacts
```

There is no automated test suite. The project's own verification standard
(inherited from the reference repo) is: it must build clean, and hardware
behavior claims must be backed by an actual flash + serial/visual read, not
just "it compiles." Don't write "✅ verified" language for something that
was only compiled, not run on hardware.

Only one PlatformIO environment exists (`touch_lcd_154`); `platformio.ini`'s
`[common]` section exists purely so future boards could extend it the same
way the reference repo does — there's currently only the one board using it.

## Architecture

### Dependency firewall (enforced, not just documented)

`lib/bsp_api/dependency_policy.h` defines the allowed dependency DAG and
backs part of it with compile-time `#error` guards:

```
src/main.cpp, boards/touch_lcd_154/board.cpp
        │
        ▼
lib/bsp_api/   (bsp.h — abstract C API, extern "C")
        │
        ▼
lib/bsp_core/  (shared implementations: selftest, UI widgets, app_state)

lib/ecosystem_ble/  ──▶ lib/ecosystem_protocol/ (protocol constants, no deps)
        │            ──▶ lib/bsp_api/ (via bsp.h only)
        └──▶ lib/nvs_settings/ (persisted WiFi/volume/brightness)
```

Rules that matter when adding code:
- `lib/ecosystem_ble/` must never include a board-specific header
  (`bsp_pins.h`, etc.) directly — it only knows the board through `bsp_*()`
  functions declared in `bsp.h`. This is what lets the same BLE transport
  code work across every board type without `#ifdef BOARD_X`.
  `dependency_policy.h` has a compile guard that fires if a board pin macro
  leaks into an ecosystem_ble translation unit.
- `lib/bsp_core/` must never include `lib/ecosystem_ble/`.
- `lib/ecosystem_protocol/` must not depend on any other `lib/`.
- Since this workspace has only one board, "boards/<board>/ must not
  include other boards" is currently moot, but keep board-specific code
  under `boards/touch_lcd_154/` rather than leaking it into `lib/` if more
  boards are ever added back.

### BSP abstraction (`lib/bsp_api/bsp.h`)

Every board implements a fixed C ABI (`bsp_board_init`, `bsp_power_off`,
`bsp_button_pressed`, `bsp_ui_*`, `bsp_selftest_*`, `bsp_led_*`, etc.) in its
`board.cpp`. Upper layers (BLE transport, `src/main.cpp`) call only through
this interface and never touch hardware directly. When adding a new
peripheral capability, add the `bsp_*` function signature to `bsp.h` (or a
board-local header if it's genuinely board-specific, following the existing
pattern of `imu.h`/`touch.h`/`audio.h` next to `board.cpp`) before wiring it
into any consumer.

### Capability macros (`boards/touch_lcd_154/bsp_caps.h`)

A single header declares what this board has (`BSP_HAS_DISPLAY`,
`BSP_HAS_TOUCH`, `BSP_HAS_IMU`, `BSP_HAS_AUDIO_IN/OUT`, `BSP_HAS_SDCARD`,
`BSP_HAS_BATTERY`, ...) and what BLE input/config capabilities it advertises
(`BSP_CAP_INPUT_REMOTE_KEY/TEXT/IMU`, `BSP_CAP_CONFIG_WIFI/VOLUME/BRIGHTNESS`,
`BSP_CAP_UI_NAV`, `BSP_CAP_APP_DEMO`). These gate `#if` blocks throughout
`src/main.cpp` and `lib/ecosystem_ble/ecosystem_ble.cpp` (capability list
advertised over BLE `sys.info`/`device_info`). Setting a `BSP_HAS_X` macro
without providing the corresponding `bsp_x_*` implementation is a real
failure mode the reference repo's tooling checks for — don't declare a
capability macro without backing it.

`bsp_caps.h` also carries the board's version (`BSP_BOARD_VER_MAJOR/MINOR/PATCH`)
and `BSP_BOARD_MATURITY` ("draft" until every capability has been verified
on real hardware, not just compiled).

### BLE remote-control protocol (`lib/ecosystem_ble/`, `lib/ecosystem_protocol/`)

A NimBLE GATT server (`ecosystem_ble.cpp`) implements the wire protocol
defined in `ecosystem_protocol.h`: a JSON command/response characteristic
pair plus a periodic state-notify characteristic, all capped to
`MAX_MESSAGE_BYTES = 256` per message (a real regression bug in the
reference repo was a state payload silently exceeding this and truncating
the notify — keep any new state field small and additive, not descriptive).

Board-specific behavior plugs in via **weak `extern "C"` hooks** the board's
`interactive_test.cpp` overrides:
- `bsp_remote_key_event(key, event, char_val)` — semantic keys (`up`,
  `down`, `left`, `right`, `enter`, `back`, `char`, `backspace`), not raw
  scan codes.
- `bsp_remote_text_event`, `bsp_remote_imu_event`, `bsp_remote_volume_event`
- `bsp_app_state_json(JsonObject&)` — board contributes its own fields to
  `state.get`; keep it minimal, see the 256-byte note above.
- `bsp_text_prompt_state(JsonObject&)` — announces an active on-screen text
  field (e.g. WiFi password entry) so a remote controller knows to route
  keystrokes as `input.text`/`input.key` rather than navigation.

**Standard Input Equivalence Principle**: any UI driven by BLE remote input
must be equally operable from the board's own local buttons/touch. Every
input path — local button, local touch, BLE remote key — funnels through
the same state-transition function (`dispatch_key()` in
`interactive_test.cpp`) rather than having separate logic per input source.
Don't build a feature that only works when a BLE controller is attached.

### Home launcher pattern (`boards/touch_lcd_154/interactive_test.cpp`)

The board boots into an interactive launcher (gated by
`BSP_INTERACTIVE_LAUNCHER` in `bsp_caps.h`) rather than the older
"run self-test, then sit idle" flow. It's a small page-based state machine:

```cpp
enum class Page { Home, Settings, WifiModal, AboutModal, GravityDemo, Dashboard };
```

Each `Page` has a `render_*()` function and a case in `dispatch_key()`. Home
is a list of entries (`HomeItem` enum); adding a new standalone app means:
1. add a `Page` enum value and a `render_*()`,
2. add a `HomeItem` and a row in `render_home()`,
3. handle `enter` into it and `back` out of it in `dispatch_key()`,
4. if the app needs to redraw on a timer (not just on key events) rather
   than only reacting to input, poll that in `bsp_interactive_test_step()`
   — see the `Dashboard` page for the pattern (500ms refresh tick,
   independent of `s_need_redraw` from key events).

`src/main.cpp` is written to run any board in the (now-removed) 5-board
ecosystem — it's gated entirely by `#if BSP_HAS_*` / `#if BSP_INTERACTIVE_LAUNCHER`
macros, not board-name `#ifdef`s. It's shared/generic on purpose; keep it
that way rather than special-casing `touch_lcd_154` there.

### Persistent settings (`lib/nvs_settings/`)

Thin wrapper over Arduino `Preferences` (ESP32 NVS), namespace `ecp_cfg`.
Currently WiFi credentials, volume, brightness. Follow this module's
key-naming and getter/setter shape (`ecp::settings::get_x`/`set_x`) rather
than reaching into `Preferences` directly elsewhere.

### Hardware notes worth knowing before touching board.cpp/imu.cpp/touch.cpp

- CST816S touch, QMI8658C IMU, ES8311 (audio out) + ES7210 (audio in, dual
  mic) all share one I2C bus (`bsp_pins.h`: SDA/SCL). Each driver's `init()`
  is idempotent and safe to call regardless of call order.
- Audio playback and capture share one full-duplex I2S peripheral, installed
  by `bsp_audio_init()`; call it before `bsp_mic_init()`.
- The IMU axis-to-screen-coordinate mapping and the touch coordinate mapping
  were both empirically verified against real hardware (see
  `docs/hardware_config.md` in the reference repo if resurrected here) —
  don't "fix" axis signs or touch coordinate math without re-verifying on
  hardware; the current signs were arrived at by process of elimination,
  not by reading a datasheet.

### WiFi credentials

`boards/touch_lcd_154/wifi_secret.h` is gitignored; copy
`wifi_secret.h.example` to `wifi_secret.h` and fill in real values. Code
that depends on it must degrade to "skip" rather than "fail" when the
macros aren't defined — missing credentials isn't a hardware fault.

## In-flight work

**Gemini Agent** (`docs/GEMINI_AGENT_PORT_PLAN.md`) replaced XiaoZhi in the
Home launcher. Read the plan, especially §9 (keys and model routing) and §11
(flashing rules), before touching any `gemini_*` code:

- `lib/gemini_core/gemini/` is plain C++17 shared with the PC host tests
  (`make -C tests/gemini test`); it must not include Arduino, FreeRTOS or
  board headers. The OS, socket and device are behind `os_port.h`,
  `SessionIo`/`Network` (`live_link.h`) and `DevicePort`.
- Board adapters are `boards/touch_lcd_154/gemini_*.cpp`; the app's
  touch/button/BLE input all go through `gemini_app_key()`/`_touch()`/`_text()`.
- TLS trusts the embedded Mozilla root bundle
  (`boards/touch_lcd_154/certs/`, regenerate with
  `tools/gemini/gen_crt_bundle.py`); Arduino 2.0.17 ships none. Never add
  `setInsecure()` or an empty-CA path.
- Keys live only in NVS namespace `ecp_gemini`, written over USB by
  `tools/gemini/provision_key.py` while Gemini's settings page is open. Never
  put a key in the repo, firmware, logs or a command line; scan with
  `tools/gemini/check_no_keys.py` before handing over an image.
- The firmware build uses `-std=gnu++17`; `env:native` stays C++11.

The old `xiaozhi_*.cpp` files are excluded from the build and kept only for
reference; the board's `xz_cfg` NVS binding is deliberately left untouched.
