# ESP32 system-embedded migration baseline

Recorded 2026-08-20 before the first migration diff.

## Repository snapshots

| Repository | Branch | HEAD | Working tree decision |
|---|---|---|---|
| `esp32-lcd154` | `master` | `8941a19b5d78fb01618a5a95500e947f6a3f95fb` | Preserve all existing changes; this migration document is new work |
| `esp32-system-embedded` | `master` | `1d6a020fcffe4bdb1200b3839fae424942978217` | Use the current working-tree snapshot for the explicitly confirmed Pet addition; use committed HEAD for all other source files unless a later stage says otherwise |

Target working-tree changes observed before migration:

```text
 M boards/touch_lcd_154/CHANGELOG.md
 M boards/touch_lcd_154/interactive_test.cpp
 M boards/touch_lcd_154/xiaozhi_activation.cpp
 M boards/touch_lcd_154/xiaozhi_ws_session.cpp
?? docs/ESP32_SYSTEM_EMBEDDED_MIGRATION_PLAN.md
?? docs/XIAOZHI_PHASE1_HARDWARE_VERIFICATION_REPORT.md
```

Source working-tree changes observed before migration:

```text
 M apps/app_router.h
 M platform/lcd154/input_lcd154.h
 M server/src/index.js
 M src/main.cpp
 M test/test_main.cpp
 M tools/layout_probe.cpp
?? apps/pet/
```

The source changes above are treated as user-owned. The source working tree is
read-only for this migration.

## Baseline verification

| Check | Result |
|---|---|
| Target `pio run -e touch_lcd_154` | PASS; Flash 1,325,973 B, RAM 62,432 B |
| Source `pio run -e lcd154` | PASS; Flash 1,180,785 B, RAM 77,800 B |
| Source `pio test -e native` | PASS; 150/150 |

## Pet decision

`apps/pet/` is an uncommitted source working-tree addition and is included in
the migration scope. It remains deferred until stage 7, after the shared
application stack has landed and the source snapshot can be compared again.

## Helix MP3 licensing decision

The source repository's `platform/lcd154/libhelix/` files carry the RealNetworks
Public Source License / Community Source License headers and include `RPSL.txt`
and `RCSL.txt`.

This migration follows the RPSL 1.0 path only:

- retain every original copyright and license notice;
- ship the complete RPSL text with the decoder source;
- add file-level change notices for modified decoder files;
- keep the decoder source available with any externally deployed firmware and
  include the RPSL object-code notice and source-location instructions in the
  firmware documentation;
- do not claim the RCSL commercial-use path, which requires an executed
  commercial-use attachment with RealNetworks.

No Helix decoder file is copied before these repository notices are added.
This is an engineering compliance record, not legal advice; commercial
distribution should still be reviewed by the project owner.

## Feature-to-target mapping

| Source capability | Target destination | Reuse boundary |
|---|---|---|
| `core/*` pure state, math, time, reminders, VAD, audio arbitration | `lib/companion_core/` | No Arduino, Wi-Fi, BLE, or board headers |
| `render/*` viewport and canvas contract | `lib/companion_render/` | Hardware-neutral drawing interface |
| `apps/*` application lifecycle and UI | `lib/companion_apps/` | Receives intents and a canvas; no direct hardware access |
| `audio/*` buffers and analyzer | `lib/companion_core/` initially; service ownership later | Fixed-capacity data path; no UI-loop blocking |
| `net/*` HTTP/protocol services | `lib/companion_services/` | Board networking is adapted separately through BSP/settings |
| `platform/lcd154/input_lcd154.h` | Not copied | Use target `bsp_touch_read()` and BSP button APIs |
| Source LCD154 BSP/SD/audio initialization | Not copied | Target board implementation remains authoritative |
| Source `apps/pet/` | `lib/companion_apps/apps/pet/` in stage 7 | Only the confirmed current workspace snapshot |
| Source `server/` | Not copied in this migration | Preserve API contract; no external deployment/change |
| Source `libhelix/` | Deferred to stage 4 | Only after RPSL notices and source-availability path are in place |
