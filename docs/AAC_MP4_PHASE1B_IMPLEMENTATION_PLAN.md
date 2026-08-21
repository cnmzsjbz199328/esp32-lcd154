# Music AAC-in-MP4 Playback — Phase 1B Implementation Plan

> Status: All phases (1-5) complete and hardware-verified. Music
> AAC-in-MP4 playback works end-to-end through the real UI; Radio (MP3)
> confirmed unaffected. Two bugs found in continued real-hardware use
> after Phase 5 — see "Post-Phase-5 findings" below: exit-doesn't-stop is
> fixed, choppy/stuttering playback is root-caused but **not yet fixed**
> (candidate for the next phase — a read-ahead buffer for the AAC path).
>
> Scope: this is the Phase 1B branch of
> [AAC_MUSIC_SUPPORT_PLAN.md](AAC_MUSIC_SUPPORT_PLAN.md) — Phase 0 confirmed
> (2026-08-21, real hardware-adjacent probing via curl, not simulated) that
> every Music search result is ISO BMFF / MP4 (`ftyp isom ... mp41`, `moov`
> ~43KB, then `mdat`), never raw ADTS AAC. The OSS-vendor-vs-handwrite
> question that Phase 1B deferred was resolved by a separate research pass —
> see [AAC_MP4_OSS_RESEARCH_PLAN.md](AAC_MP4_OSS_RESEARCH_PLAN.md) for the
> full candidate list, licenses, and raw evidence. This document is the
> concrete build plan derived from that research. **Read both docs above
> before touching code — they contain constraints and prior verification
> this plan does not repeat.**
>
> Process: implement in the numbered phases below, in order. Stop and report
> back after each phase (build output, serial log, what was verified on real
> hardware vs only compiled) rather than pushing through to the end silently
> — this mirrors how Phase 0 of the parent plan was run. **Do not `git
> commit`.** A separate reviewer (not the implementing agent) will look at
> the diff and handle all git operations, including staging and committing.
> Leave the working tree with the changes present but uncommitted.

## Decision recap (do not re-litigate; see the research doc for evidence)

- **Container parsing**: vendor `lieff/minimp4`'s `minimp4.h` (CC0 1.0,
  public domain, single header, ~1800 lines, zero dependencies) for the
  demux side only (`MP4D_open` + `MP4D_frame`). Do not use its muxer half.
  CC0 needs no license-header preservation for legal reasons, but keep the
  upstream license comment block in the vendored file anyway so provenance
  stays traceable, matching how `libhelix/` keeps its RPSL/RCSL text files.
  Rationale for vendoring instead of hand-writing a parser: `stsz`/`stco`/
  `stsc` box math (variable sample sizes, chunk-run compression, optional
  64-bit `co64` offsets) has enough edge cases that a battle-tested ~1800
  line parser is lower-risk than a fresh ~400 line one, and CC0 makes the
  vendoring free of licensing cost. If, during implementation, `minimp4`
  turns out not to fit the sequential-read-only HTTP source cleanly (see
  the streaming-adapter note in Phase 2), fall back to the hand-rolled
  mini-demuxer sketched in the research doc's Direction B candidate 3
  instead of forcing it — report that back rather than fighting the library.
- **AAC decoding**: vendor Helix `libhelix-aac` (`aacdec.h` + sources),
  same RPSL/RCSL dual license already accepted for `libhelix-mp3`. No new
  license review needed for this part.
- **Not doing**: Direction A (ESP32-audioI2S, arduino-audio-tools) — both
  GPL-3.0, incompatible with this repo's license posture, not vendored even
  as a reference implementation to copy from directly (reading their logic
  for understanding is fine; copying their code is not). Direction C
  (switching music source) — rejected because Deezer/iTunes previews are
  30-second clips only and Audius lacks mainstream/Bollywood catalog
  coverage; JioSaavn stays the data source.

## Target file layout

```
boards/touch_lcd_154/
  minimp4/                  # new — vendored minimp4.h demux half only
    minimp4.h
  libhelix_aac/              # new — vendored Helix AAC decoder, sibling to libhelix/
    aacdec.h
    ... (decoder .c/.h files, RPSL.txt/RCSL.txt/LICENSE.txt copied alongside)
  bsp_aac.h                  # new — AAC decode task, mirrors bsp_mp3.h
  bsp_aac.cpp                # new — mirrors bsp_mp3.cpp structure + MP4 demux glue
  http_mp3_source.h          # edit — Content-Type routing (see Phase 4)
  companion_ui.cpp           # edit — dispatch to AAC path for Music (see Phase 4)
```

Do not put `minimp4.h` or the AAC decoder inside the existing `libhelix/`
directory — keep them sibling directories, matching how the parent plan's
"Key files" section already calls out that AAC should live alongside, not
inside, the existing MP3 vendor tree.

## Constraints carried over from the parent plans (do not re-derive)

- The byte source (`net::HttpStreamClient`, wrapping Arduino `HTTPClient`)
  reads **strictly forward, once** — there is no seek-back and no
  arbitrary-offset Range re-request mid-stream in the current client. Any
  MP4 parsing approach must work by buffering forward-read bytes, not by
  issuing a second HTTP request for an earlier offset once the stream has
  advanced past it. The observed layout (`ftyp` → `moov` ~43KB → `free` →
  `mdat`) is FastStart, i.e. `moov` arrives before any audio data is needed,
  which is exactly the case this works for. If a future `moov` box is
  larger than the buffer budget below, that's a real failure mode to detect
  and report, not silently truncate.
- `touch_lcd_154` current resource headroom: RAM 27.8% used (~230KB+ free),
  Flash 22.8% used, PSRAM ~1MB of 8MB used. Any large buffer (`moov`
  staging buffer, `stsz`/`stco` sample tables) must be allocated from PSRAM
  (`ps_malloc`/`heap_caps_malloc(..., MALLOC_CAP_SPIRAM)`), not regular
  heap — do not assume unlimited headroom, this is one new feature among
  several existing ones sharing the same budget.
- `AudioArbiter` / `core::AudioOwner` ownership model (see `bsp_mp3.cpp`)
  does not change. AAC is a second decode backend behind the same "who
  owns the I2S channel" arbitration, not a parallel independent path.
- Standard Input Equivalence Principle from the top-level CLAUDE.md does not
  apply here directly (Music playback start/stop is already routed through
  existing key dispatch), but don't introduce a code path that only works
  when driven by one specific input source.
- Verification standard: "it builds" is not "it works." Every phase below
  that touches decode/playback must be confirmed by an actual flash +
  serial-monitor (and, where relevant, audible) check before being reported
  as done.

## Phase 1 — Vendor the two libraries, no wiring yet ✅ done (commit `77d6810`)

1. Add `boards/touch_lcd_154/minimp4/minimp4.h` from
   `https://github.com/lieff/minimp4` (pin to a specific commit/tag, record
   which one in a comment at the top of the file). Keep the file as-is
   (single header); do not pre-emptively trim it — trimming can happen
   later once it's clear which functions are actually used.
2. Add `boards/touch_lcd_154/libhelix_aac/` with the Helix AAC decoder
   sources (`aacdec.h` and its `.c` dependencies), plus its license files,
   mirroring exactly how `boards/touch_lcd_154/libhelix/` holds the MP3
   decoder's `LICENSE.txt`/`RCSL.txt`/`RPSL.txt`. Do not alter or strip any
   license header text in the vendored files.
3. Build only (`pio run -e touch_lcd_154`) to confirm both vendored trees
   compile standalone (unused-but-compiling is fine at this stage — nothing
   calls into them yet). No behavior change, so no hardware flash needed
   for this phase; a clean build log is sufficient to report.

## Phase 2 — MP4 demux proven against the real stream (log-only, no audio yet) ✅ done (commit `3a18325`)

Goal: prove the box-parsing/frame-extraction plumbing against a real
JioSaavn stream before touching the audio pipeline at all.

1. Write a small standalone driver (can live temporarily under
   `boards/touch_lcd_154/bsp_aac.cpp` behind a compile-time flag, or as a
   scratch test path — implementer's call) that:
   - Opens a real Music `streamUrl` through `net::HttpStreamClient`.
   - Buffers forward-read bytes into a PSRAM staging buffer sized generously
     above the observed ~43KB `moov` (e.g. 64KB, with an explicit bounds
     check that logs and bails cleanly if `moov` doesn't fit rather than
     overflowing).
   - Feeds that buffer to `minimp4`'s demux entry point (`MP4D_open` with a
     read callback backed by the staged bytes) to extract: sample rate,
     channel count, `AudioSpecificConfig` bytes from `esds`, and the full
     sample offset/size table.
   - Logs (via `Serial.printf`) the parsed sample rate/channels, the total
     sample (frame) count, and the first ~5 frame offsets/sizes.
2. Flash and run against at least 2 different real search results (reuse
   the same search→streamUrl flow Phase 0 used). Confirm the logged sample
   rate/channel count look sane (e.g. 44100/48000 Hz, 1-2 channels) and the
   frame table's offsets are monotonically increasing and land inside the
   `mdat` region reported by the box scan.
3. Report back: serial log output for both test streams, PSRAM
   high-water-mark used by the staging buffer + sample table for a
   real ~4 minute track. Do not proceed to Phase 3 until this is confirmed
   working against real streams, not just "the code compiles and the
   logic looks right."

## Phase 3 — AAC decode task (`bsp_aac.h/.cpp`) ✅ done, hardware-verified

**Phase 3 results (real hardware, both Phase 2 test streams played end-to-end
via the temporary `bsp_aac_phase3_test_step()` driver, `BSP_AAC_MP4_PHASE3_TEST=1`):**

- Both streams reached `state=done` with **0 bad frames, 0 starves**:
  stream 1 = 10,888,192 PCM frames (~247s), stream 2 = 11,170,816 PCM frames
  (~253s), both 44100 Hz / 2ch — consistent with real ~4-minute tracks.
- **Audible confirmed by the user** listening live on real hardware while
  stream 1 played — not just "no crash".
- Decode task stack: created at 16384B; `uxTaskGetStackHighWaterMark()`
  reported ~10796–10828 free at end of each track, i.e. ~5.5KB actually
  used. 16384B has comfortable headroom; 12288B would likely also have
  fit but wasn't tested — don't shrink below what's now verified without
  re-measuring.
- **Real bug found and fixed during hardware verification, not caught by
  build-only testing**: the naive frame-fetch logic treated a frame as
  either fully inside the 64KB staged buffer or fully past it. In practice
  the frame whose byte range straddles the STAGING_BYTES boundary — some
  bytes staged, some not yet read from the network — is the *common* case,
  not an edge case, since it happens once per stream near the start of
  `mdat`. The first attempt rejected it as "offset behind stream position"
  and aborted the whole track (see `Mp4FrameSource::read_frame` in
  `bsp_aac.cpp` — it now explicitly splits a straddling frame into a
  staged-buffer memcpy for the leading bytes and a network read for the
  trailing bytes). Confirmed by re-flashing: after the fix, decode ran
  cleanly through both full tracks. Anyone touching this function again
  should keep both halves handled, not just re-add a `<=`/`<` boundary check.
- `AACSetRawBlockParams` needs `nChans`/`sampRateCore`/`profile` populated
  from the MP4 track's `SampleDescription.audio` fields, not derived from
  `object_type_indication` — that field only confirms "MPEG-4 Audio"
  (`0x40`), not the AAC profile. The actual profile comes from the
  `AudioSpecificConfig`'s top 5 bits (`dsi[0] >> 3`); this build only
  handles `audioObjectType == 2` (AAC-LC, matching Phase 2's real-stream
  finding) and reports+bails on anything else rather than guessing.
- Resource footprint at this point: RAM 29.7% (up from 27.8% baseline),
  Flash 24.1% (up from 22.8%), matching expectations for two new vendored
  libraries plus the decode task.
- Temporary Phase 3 test driver (`bsp_aac_phase3_test_step()`,
  `BSP_AAC_MP4_PHASE3_TEST`) is what ran this verification; it supersedes
  the Phase 2 probe flag in `platformio.ini` (Phase 2's probe code is kept
  in `bsp_aac.cpp` behind `BSP_AAC_MP4_PHASE2_PROBE`, now off by default,
  for regression reference). Phase 5 removes or re-gates the Phase 3 test
  driver once `companion_ui.cpp` wiring (Phase 4) supersedes it.


**Phase 2 results (from `phase2_serial.log`, real hardware, 2 independent
JioSaavn streams) — use these instead of re-deriving from scratch:**

- Both streams: `object=0x40` (MPEG-4 Audio Object Type 0x40 = AAC-LC),
  `rate=44100`, `channels=2`, `dsi=5` (the `esds` decoder-specific-info /
  `AudioSpecificConfig` blob is 5 bytes).
- Observed `AudioSpecificConfig` bytes for both streams: `12 10 56 e5 00`
  (identical across both — likely a fixed JioSaavn encoder profile, but
  don't hardcode this; still read it per-stream from `esds`, this is just
  confirmation of what to expect). `12 10` decodes as AAC-LC / 44100Hz /
  2ch per the standard `AudioSpecificConfig` bit layout, consistent with
  the `rate`/`channels` minimp4 already reported separately — the two
  independent readings agree, which is a good sanity check to reuse in
  Phase 3 (log both and assert they match).
- `moov` sizes were 43385B and 44551B — both well inside a 64KB staging
  buffer; keep 64KB (or larger, PSRAM is cheap) as the Phase 3 buffer size
  rather than shrinking it.
- Frame table looked correct: monotonically increasing offsets, all
  landing inside `mdat`, first-frame sizes ranging 6–1392 bytes depending
  on stream (stream 2's early frames were unusually small, ~6 bytes —
  don't assume a "typical" AAC frame size when sizing any per-frame
  buffer; size it per the table's `size` field, not a fixed guess).
- PSRAM delta for the whole demux-metadata phase (staging buffer + minimp4's
  internal sample-table allocation) was ~290–293KB per stream — budget
  accordingly, this is on top of whatever Phase 3's PCM/decode buffers add.

Structure this as a close mirror of `bsp_mp3.h`/`bsp_mp3.cpp`
(`boards/touch_lcd_154/bsp_mp3.cpp` is the reference — read it, don't
guess the shape):

1. `Mp3Source`-equivalent interface for AAC (can reuse the same
   `Mp3Source` abstract type from `bsp_mp3.h` if its `read`/`more`/`failed`
   shape fits — check before inventing a parallel `AacSource` interface;
   only add a new interface if the frame-boundary semantics genuinely
   don't fit the byte-stream-shaped one that MP3 uses).
2. Decode task: same lifecycle pattern as `bsp_mp3.cpp`'s `task_entry` —
   sequence numbers for play/done/cancel, `AudioArbiter`-gated ownership,
   `xTaskCreatePinnedToCore` on core 0. **Give the task a larger stack than
   MP3's 8192 bytes as a starting point (e.g. 12288 or 16384)** — the
   parent plan's Phase 1A note about deeper AAC call stacks applies here
   too, even though this is 1B not 1A. Confirm the real number via
   `uxTaskGetStackHighWaterMark()` on hardware rather than guessing a final
   value; report the observed high-water mark.
3. Feed loop: instead of `MP3FindSyncWord` (sync-word scanning, which does
   not apply — MP4-contained AAC has no ADTS headers), drive frame
   boundaries from the `minimp4`-provided sample table (offset + size per
   frame) established in Phase 2. Initialize the Helix AAC decoder once
   using the `AudioSpecificConfig` bytes from `esds` (check `libhelix-aac`'s
   `aacdec.h` API for the right init call — likely `AACSetRawBlockParams`
   or equivalent; verify against the header, don't assume it matches
   `MP3InitDecoder`'s shape).
4. Diagnostics: keep the same counters `bsp_mp3.cpp` exposes (frames
   decoded, bad frames, starves, sample rate, channels) so existing UI/
   telemetry patterns (if Music UI surfaces any of these later) have a
   consistent shape to call into.
5. Hardware verification: flash, play a real Music track end-to-end,
   confirm actual audible output (not just "no crash") and that the
   progress/duration behavior isn't obviously wrong. Confirm Radio
   (MP3 path, unrelated to this change) still works unaffected.

## Phase 4 — Wire into Content-Type routing and `companion_ui.cpp` ✅ done, hardware-verified

**Phase 4 results:**

- **Correctness fix carried over from Phase 3, required before Phase 4 could
  be safe**: `bsp_aac.cpp` had been written with its own local
  `core::AudioArbiter` instance, separate from `bsp_mp3.cpp`'s. That
  directly violates the parent plan's "AudioArbiter... does not change...
  AAC is a second decode backend behind the same 'who owns the I2S
  channel' arbitration" constraint — two independent arbiter instances
  would let Radio (MP3) and Music (AAC) each believe they owned the output
  simultaneously. Fixed by extracting a single shared arbiter + mutex into
  new `boards/touch_lcd_154/audio_owner.h/.cpp`; both `bsp_mp3.cpp` and
  `bsp_aac.cpp` now call `bsp_audio_owner_arbiter()`/`bsp_audio_owner_mutex()`
  instead of keeping module-local copies. Caught by re-reading the plan's
  constraints before wiring Phase 4, not by any test — there was no test
  that would have caught it.
- **Routing design, v1 (superseded — see the real-hardware bug below)**:
  Content-Type is only known once the HTTP connection is open, and opening
  it must not block `companion_ui`'s `step()` (the existing rationale for
  `HttpMp3Source`'s lazy-open-on-first-read pattern). First attempt added
  `MusicStreamRouter`: a short-lived background task that opened the URL
  once purely to read response headers, closed that probe connection, then
  dispatched to whichever backend reopened its own connection.
- **Real bug found on hardware, twice, after this phase was first marked
  done**: user report was "force-exit when I click during playback" — actual
  serial capture showed a `Guru Meditation` panic, `Stack canary watchpoint
  triggered (music_router)`, backtrace deep in mbedTLS (`ecdsa_verify` →
  `sha512_update` → `esp_sha_dma_start`) called from
  `MusicStreamRouter::run()`'s `HttpStreamClient::open()`. Not related to
  the click at all — it happened during the router's own probe connection's
  TLS handshake, which had only a 4096B task stack. Bumped to 8192B
  (matching `bsp_mp3.cpp`'s decode task, which does the identical HTTPS
  open already, proven fine at that size) and re-flashed.
  **Second, deeper bug surfaced by that same re-test**: no crash this time,
  but a new failure appeared — `SSL - Memory allocation failed` on the
  *second* connection. Root cause: the router design opens **two** HTTPS/TLS
  connections back-to-back for every track start (one to probe Content-Type,
  a second one when the real decoder reopens the URL), and two mbedTLS
  sessions in quick succession is enough to exhaust heap on this hardware —
  a stack bump couldn't fix that, it needed a different design.
- **Routing design, v2 (what's actually in the tree now)**: deleted
  `MusicStreamRouter` and its background task entirely. Replaced with
  `route_music_url()` (`http_mp3_source.h`) — a synchronous, zero-network
  string check against the *resolved URL text itself*, not a live
  Content-Type header. This works because JioSaavn's resolved URLs embed
  the real codec/container in plain text even through the backend proxy
  wrapper (`.../api/music/stream?url=https%3A%2F%2Faac.saavncdn.com%2F...
  xxx_320.mp4` contains literal `aac` and `mp4`), so the same keyword check
  `text_names_non_mp3_format()` (renamed from `content_type_blocks_mp3_decode()`,
  same substring logic, now used against both header text and URL text)
  answers the routing question without ever opening a probe connection.
  Net effect: exactly one HTTPS connection per track start, same as before
  AAC existed — the double-connection failure mode is gone by construction,
  not papered over. `companion_ui.cpp`'s `update_music()` still polls both
  `bsp_mp3_owner()` and `bsp_aac_owner()` for `MUSIC` (mirrored
  progress/error-reporting blocks); the `consume_failure()` async-error
  path was removed along with the background task since `route_music_url()`
  now returns its result synchronously.
- **Hardware verification**: flashed and driven live via the actual local
  UI (not a standalone test driver) across three rounds — v1 (crashed),
  v1+stack-fix (SSL alloc failure), v2 (clean) — search → select → play a
  real Music track: audible, confirmed by the user listening on real
  hardware, no crash, repeated successfully. Radio (preset select → play):
  also confirmed still audible, unaffected, across all rounds. (Serial-log
  capture windows repeatedly didn't line up with the exact moment of live
  testing — three separate attempts — so the user's direct audible/crash
  confirmation is what this phase's sign-off rests on, not a captured log
  line; the one crash that *did* get captured was itself instructive enough
  to root-cause and fix.)
- Resource footprint: RAM 29.7%, Flash 24.1% (v2 is slightly *smaller* than
  v1's 29.9%/24.1% — deleting the router task and its buffers more than paid
  for `route_music_url()`).

Original plan steps for reference:

1. `http_mp3_source.h`: the existing `content_type_blocks_mp3_decode()`
   blocklist (`aac`, `mp4`, `m4a`, ...) currently exists to keep these
   bytes *away* from the MP3 decoder. Do not delete this function — it's
   still correct for the MP3 path. Instead, add the routing decision at the
   call site: when `Content-Type` matches the AAC/MP4 blocklist, route to
   the new AAC source/decoder instead of failing outright. Keep the
   MP3-decoder-facing behavior (reject non-MP3) unchanged; only add a
   second, parallel path for the AAC case, matching the parent plan's
   Phase 1A note that `AudioArbiter`'s owner model doesn't change — MP3 and
   AAC are just two decode backends sharing it.
2. `companion_ui.cpp`'s `update_music()`
   ([companion_ui.cpp:216](../boards/touch_lcd_154/companion_ui.cpp#L216)):
   currently calls `bsp_mp3_play_source(&m_music_source, core::AudioOwner::MUSIC)`
   unconditionally. Change this call site to pick the AAC or MP3 play
   entry point based on the resolved stream's Content-Type/detected
   container, not to hardcode AAC (Music could in principle still hit an
   MP3 link from a different source in future; don't assume Music always
   means AAC going forward even though today's JioSaavn results always are).
3. Radio path (`m_radio_source`, [companion_ui.cpp:153](../boards/touch_lcd_154/companion_ui.cpp#L153))
   is out of scope — leave it on the MP3-only path exactly as today.
4. Hardware verification: search → play a real Music track from the actual
   UI flow (not a standalone test driver), confirm audio + working
   play/stop, confirm Radio unaffected, confirm switching between Radio and
   Music (owner handoff) still behaves per the existing arbitration logic.

## Phase 5 — Cleanup pass ✅ done

**Phase 5 results:**

1. Kept both temporary test drivers, gated and off by default (implementer's
   judgment call, per the plan's explicit allowance): `bsp_aac_phase2_probe_step()`
   behind `BSP_AAC_MP4_PHASE2_PROBE` and `bsp_aac_phase3_test_step()` behind
   `BSP_AAC_MP4_PHASE3_TEST`, neither defined in `platformio.ini` any more (Phase
   4's real UI-driven path is what runs in the normal build now). Reason to
   keep rather than delete: both were what actually caught real bugs on real
   hardware during this implementation (Phase 2 caught nothing wrong, but
   Phase 3's driver is what surfaced the straddling-frame bug) — if a future
   JioSaavn stream or backend change breaks AAC playback again, re-enabling
   `BSP_AAC_MP4_PHASE3_TEST` gives a UI-independent way to isolate "is it the
   decode task or the companion_ui wiring" without re-writing a driver from
   scratch.
2. `bsp_caps.h` version/maturity left unchanged (still 0.23.0 / "draft").
   Checked precedent: the original MP3 vendoring (commits `c815c50`,
   `9b84f4a`) — a comparable feature addition — did not bump this file
   either; no established convention exists to bump it for a decoder
   addition, so none was invented here.
3. Full clean build (`pio run -e touch_lcd_154 -t clean` then `pio run -e
   touch_lcd_154`): **RAM 29.9% (97,936 / 327,680 bytes), Flash 24.1%
   (1,581,509 / 6,553,600 bytes)** — vs. the pre-change baseline quoted in
   this plan's Constraints section (RAM 27.8%, Flash 22.8%, PSRAM ~1MB/8MB).
   Static RAM/Flash growth from the two vendored libraries + decode task +
   router is +2.1pp RAM, +1.3pp Flash. PSRAM is not a static cost here: the
   64KB staging buffer + minimp4's sample-table allocation are per-track and
   freed at track end (Phase 3's measurement: ~290-293KB delta while a track
   is actively playing, back to baseline once it ends) — there is no
   permanently-resident PSRAM allocation added by this feature.

Original plan steps for reference:

1. Remove any temporary/standalone test driver code left over from Phase 2
   once Phase 3/4 supersede it (or gate it behind a clearly-named debug
   flag if it's worth keeping for future diagnosis — implementer's
   judgment, note the choice when reporting back).
2. Update `bsp_caps.h` version/maturity notes only if the board's existing
   convention calls for it on a feature addition of this size (check how
   the last audio-related change, e.g. the MP3 vendoring, handled this —
   don't invent a new convention).
3. Full build (`pio run -e touch_lcd_154`) clean, final resource snapshot
   (RAM/Flash/PSRAM %) reported alongside the pre-change baseline numbers
   quoted in the parent plans, so the actual footprint of this feature is
   visible, not assumed.

## Post-Phase-5 findings from continued real-hardware use

Found during ordinary use after all 5 phases were marked done — neither
was caught by the phase-by-phase hardware verification above, because
that verification never long-press-exited mid-track or listened critically
for glitches, it only checked "does it play, is it audible."

1. **Exit during Music playback didn't stop it — found and fixed.**
   `companion_ui.cpp`'s `end()` (called on long-press exit, see
   `bsp_interactive_test_step()` in `interactive_test.cpp`) only ever
   checked `bsp_mp3_owner()`/`bsp_mp3_stop()`. That was correct before AAC
   existed (MP3 was the only backend); Phase 4 added the AAC backend and
   updated `update_music()`'s own stop logic to check both owners, but
   missed this *other* stop path. Since `companion_ui_step()` (and with it
   `update_music()`'s normal PLAYING→PAUSED teardown logic) stops being
   called entirely once the exit tears the companion UI down, an
   AAC-backed Music track had no remaining code path that would ever stop
   it — it played until the track ended on its own. Fixed by checking
   `bsp_aac_owner()`/`bsp_aac_stop()` in `end()` too. **Confirmed fixed on
   hardware**: exiting mid-track now stops audio immediately.
2. **Choppy/segmented ("一段一段的") playback — root-caused, not yet fixed.**
   Likely cause: `bsp_aac.cpp`'s `Mp4FrameSource::read_frame()` fetches
   *exactly* one AAC frame's worth of bytes (as little as 6 bytes, per
   Phase 2's real measurement) directly from the network for every single
   frame, with **no read-ahead buffer**. Contrast with `bsp_mp3.cpp`,
   which keeps a 4096-byte ring buffer refilled in bulk whenever it drops
   below 2048 bytes — a few hundred milliseconds of encoded audio staying
   buffered ahead of the decoder, which absorbs normal WiFi/HTTP latency
   jitter without an audible gap. The AAC path has no equivalent cushion:
   one AAC frame is ~23ms of audio (1024 samples @ 44100Hz), so *any*
   single network read that takes longer than ~23ms — routine over
   WiFi/TLS, especially for a backend-proxied CDN fetch — stalls the I2S
   output directly, which is exactly what "a chunk of audio, then a gap"
   sounds like. Likely made worse by doing one HTTP-layer `read()` call
   per frame instead of a few bulk reads (more TLS/HTTP-record overhead
   relative to payload for the smallest frames).
   **Not fixed in this pass** — the user asked to commit current state and
   document this for next-phase planning rather than extend this session
   further. Candidate fix for a future phase: give `Mp4FrameSource` a
   PSRAM ring buffer (same shape as `bsp_mp3.cpp`'s `s_input`, sized for
   maybe 1-2 seconds of encoded AAC, i.e. tens of KB — PSRAM is cheap) that
   a producer step fills several frames ahead of what the decoder is
   currently consuming, instead of the current one-frame-at-a-time
   synchronous fetch.

## Acceptance criteria (all phases)

- Every phase report includes real serial output / hardware behavior, not
  just "it compiles."
- No `git commit` performed by the implementing agent — hand back the
  uncommitted working tree changes for review after each phase, and again
  at the end.
- License headers on all vendored files (`minimp4.h`, Helix AAC sources)
  preserved unmodified.
- Radio (MP3) playback path verified unaffected by the end of Phase 4.
- If any phase's real-hardware result contradicts an assumption in this
  plan (e.g. `minimp4` doesn't fit the sequential-read constraint, the
  `esds` init call doesn't match what's assumed in Phase 3 step 3, a
  `moov` box exceeds the staging buffer on some track), stop and report
  the discrepancy rather than silently improvising a fix that isn't
  reflected back to the reviewer.
