# Repository Guidelines

## Project Structure & Module Organization

- `src/main.cpp` contains the board-agnostic application lifecycle.
- `boards/touch_lcd_154/` contains board pins, capability flags, peripheral
  drivers, UI pages, demos, and board self-tests. Keep hardware-specific code
  here.
- `lib/bsp_api/` defines the shared BSP C interface; `lib/bsp_core/` provides
  shared UI, state, and self-test implementations. `lib/ecosystem_protocol/`
  is dependency-free protocol data, while `lib/ecosystem_ble/` implements BLE
  transport. `lib/nvs_settings/` owns persisted settings.
- `docs/` holds project plans; board reference material and Wokwi assets live
  under `boards/touch_lcd_154/docs/` and `boards/touch_lcd_154/wokwi/`.

## Build, Test, and Development Commands

Requires PlatformIO:

```bash
pio run -e touch_lcd_154                 # build
pio run -e touch_lcd_154 -t upload        # build and flash over USB
pio device monitor                       # serial monitor at 115200 baud
pio run -e touch_lcd_154 -t clean         # remove build artifacts
```

There is no automated test suite. A change is verified only after a clean
build and, for hardware-facing behavior, a flash followed by serial and/or
visual inspection of the board self-test and UI. Record meaningful hardware
results in the board changelog or relevant documentation.

## Coding Style & Naming Conventions

Use the surrounding C++ style: four-space indentation, braces on the next
line for functions, `snake_case` filenames/functions, `BSP_*` capability
macros, and `bsp_*` API functions. No formatter or linter is configured, so
keep diffs focused and consistent with nearby code. Avoid adding dependencies
unless `platformio.ini` and the architecture documentation are updated.

## Architecture and Safety Rules

Keep shared layers generic: `ecosystem_protocol` must have no library
dependencies, `bsp_core` must not include BLE code, and BLE code must access
hardware only through `bsp.h`, never board pin headers. Route local and BLE
input through the same UI dispatch path. Keep BLE state payloads within the
existing 256-byte message limit.

## Configuration, Commits, and Pull Requests

Copy `boards/touch_lcd_154/wifi_secret.h.example` to `wifi_secret.h` for local
credentials; never commit the generated file or other secrets. The history
currently contains only an initial commit, so use short imperative subjects
(for example, `Add touch calibration diagnostics`) and explain hardware
verification in the body. Pull requests should describe affected peripherals
or UI behavior, include the build command and device-test evidence, link an
issue when applicable, and attach screenshots or serial logs for visible or
hardware changes.
