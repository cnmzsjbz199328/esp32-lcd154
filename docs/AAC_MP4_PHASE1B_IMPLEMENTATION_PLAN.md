# Music AAC-in-MP4 Playback — Phase 1B Implementation Plan

> Status: ready to implement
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

## Phase 1 — Vendor the two libraries, no wiring yet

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

## Phase 2 — MP4 demux proven against the real stream (log-only, no audio yet)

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

## Phase 3 — AAC decode task (`bsp_aac.h/.cpp`)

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

## Phase 4 — Wire into Content-Type routing and `companion_ui.cpp`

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

## Phase 5 — Cleanup pass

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
