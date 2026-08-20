# ESP32 System Embedded Migration Status

Date: 2026-08-20

This status records the result of executing the migration plan in
`ESP32_SYSTEM_EMBEDDED_MIGRATION_PLAN.md`. It intentionally distinguishes
compiled scaffolding from runtime-complete features.

## Implemented foundation

- Phase 0 baseline captured in `ESP32_SYSTEM_EMBEDDED_MIGRATION_BASELINE.md`.
- Phase 1 pure core, renderer, and seven application modules are present under
  `lib/companion_core/`, `lib/companion_render/`, and `lib/companion_apps/`.
- Phase 2 target BSP integration is present under
  `boards/touch_lcd_154/companion_*`; the app carousel and the existing local
  input path dispatch through the same `Intent`/`AppRouter` path.
- Phase 3 contains bounded weather parsing, asynchronous diagnostic probes,
  NVS reminder persistence, Wi-Fi state propagation, and SNTP clock wiring.
- Phase 4 contains the target audio sample-rate and 20 ms microphone frame
  adapters plus bounded stream/audio-analysis primitives.
- Review fixes add a bounded BLE state serializer (including a minimal valid
  JSON fallback and negotiated-MTU send guard), shared key/gesture Intent
  mapping, synchronized Weather/Diag result publication, an independent
  reminder namespace, an explicit 16 kHz microphone guard, and sample-rate
  rollback.

## Verification evidence

- `pio test -e native`: 11/11 tests passed, including BLE budget, input
  equivalence, reminder actions, persistence round-trip, RSSI bars, and
  unverified diagnostic status.
- A temporary clean worktree at the migration-only HEAD passed
  `pio run -e touch_lcd_154`: 66,720 B RAM and 1,371,445 B flash.
- The combined local worktree, which also contained separately owned Home
  carousel and XiaoZhi diagnostics changes, passed clean build at 67,464 B RAM
  and 1,378,917 B flash. That combined firmware was uploaded to the attached
  ESP32-S3 on COM10 and passed esptool hash verification; it is not
  byte-identical to the migration-only commit.
- On that combined firmware, serial startup self-test reported
  `10 PASS / 4 WARN / 0 FAIL`; PSRAM, flash, LCD, I2C, touch interrupt, Wi-Fi
  scan, buttons, battery, SD, and IMU passed. Launcher startup reached the
  interactive UI and initialized the PSRAM double buffer.
- Layering scan found no actual platform, BLE, or pin-header dependency in
  the pure core/render/application layers. Matches in comments only.

## Open gates

- The two-button fallback can enter, confirm, and exit Companion Apps, but it
  currently emits only app-local `SWIPE_DOWN`, `TAP`, and `LONG_PRESS`
  intents. It has no physical gesture for `APP_NEXT`/`APP_PREV`, so local
  buttons cannot yet reach every enabled companion application.
- The one-time reminder migration must check that the `ecp_rem` write
  succeeded before deleting the legacy `ecp_cfg/rem_v1` value.
- Weather/Diag task result publication is synchronized, but a mutex timeout
  still needs an explicit failure result/retry path before the completion
  sequence advances. Audio must also invalidate its ready/rate state if a
  sample-rate rollback itself fails.
- The source Helix MP3 decoder has dual RCSL/RPSL licensing headers. It has not
  been vendored until the applicable distribution/commercial-use permission is
  confirmed or an approved decoder is selected.
- Without an approved decoder, Radio and Music are not runtime-complete:
  there is no verified MP3 decode task, true prebuffered playback, or 30-minute
  playback soak.
- Worker Voice capture/VAD/ASR/TTS integration, end-to-end voice actions, and
  the Pet application have not been migrated.
- HTTPS worker calls still require on-device certificate/trust-store
  validation. No insecure TLS bypass was added.
- Hardware UI traversal, persistence reboot verification, and the plan's
  extended soak/stress matrix remain pending.

The migration is therefore an implemented and build-verified Phase 1-4
foundation, not a completed phase gate or the plan's final acceptance state.
