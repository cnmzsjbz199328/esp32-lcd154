# Music AAC-in-MP4 Playback — Phase 1B Implementation Plan

> Status: Phases 1-5 complete and hardware-verified (commits `77d6810`,
> `3a18325`, `5ab0f25`). Music AAC-in-MP4 playback works end-to-end through
> the real UI; Radio (MP3) confirmed unaffected. **Phase 6 (below) is the
> active plan** — three real-hardware issues found in continued use after
> Phase 5: choppy/stuttering playback, exit-during-playback sometimes not
> stopping audio promptly, and background noise/crackling. Not yet
> implemented.
>
> Scope: this is the Phase 1B branch of
> [AAC_MUSIC_SUPPORT_PLAN.md](AAC_MUSIC_SUPPORT_PLAN.md) — Phase 0 confirmed
> (2026-08-21, real hardware-adjacent probing via curl, not simulated) that
> every Music search result is ISO BMFF / MP4 (`ftyp isom ... mp41`, `moov`
> ~43KB, then `mdat`), never raw ADTS AAC. The OSS-vendor-vs-handwrite
> question that Phase 1B deferred was resolved by a separate research pass —
> see [AAC_MP4_OSS_RESEARCH_PLAN.md](AAC_MP4_OSS_RESEARCH_PLAN.md) for the
> full candidate list, licenses, and raw evidence.
>
> Process: implement in the numbered phases below, in order. Stop and report
> back after each phase (build output, serial log, what was verified on real
> hardware vs only compiled) rather than pushing through to the end silently.
> **Do not `git commit`.** A separate reviewer (not the implementing agent)
> will look at the diff and handle all git operations, including staging and
> committing. Leave the working tree with the changes present but
> uncommitted.

## Decision recap (do not re-litigate; see the research doc for evidence)

- **Container parsing**: vendored `lieff/minimp4`'s `minimp4.h` (CC0 1.0,
  public domain) for demux only (`MP4D_open` + `MP4D_frame`).
- **AAC decoding**: vendored Helix `libhelix-aac` (`aacdec.h` + sources),
  same RPSL/RCSL dual license already accepted for `libhelix-mp3`.
- **Not doing**: Direction A (ESP32-audioI2S, arduino-audio-tools) — GPL-3.0,
  incompatible with this repo's license posture. Direction C (switching
  music source) — rejected, JioSaavn stays the data source.

## Target file layout (as built)

```
boards/touch_lcd_154/
  minimp4/minimp4.h          # vendored, demux half only
  libhelix_aac/               # vendored Helix AAC decoder, sibling to libhelix/
  bsp_aac.h / bsp_aac.cpp     # AAC decode task, mirrors bsp_mp3.h/.cpp
  audio_owner.h / .cpp        # shared AudioArbiter (bsp_mp3.cpp + bsp_aac.cpp both call through this)
  http_mp3_source.h           # route_music_url() — routes MP3 vs AAC by resolved URL text
  companion_ui.cpp            # dispatches to AAC or MP3 path for Music; end() stops both owners
```

## Constraints carried over from the parent plans (do not re-derive)

- The byte source (`net::HttpStreamClient`, wrapping Arduino `HTTPClient`)
  reads **strictly forward, once** — no seek-back, no arbitrary-offset Range
  re-request mid-stream.
- `touch_lcd_154` resource headroom as of Phase 5: RAM 29.9% used, Flash
  24.1% used (baseline before AAC existed: RAM 27.8%, Flash 22.8%). PSRAM is
  not permanently consumed by AAC — the ~290-293KB moov/sample-table
  allocation is per-track, freed at track end. Any new large buffer (e.g. a
  Phase 6 read-ahead ring) must come from PSRAM (`ps_malloc`/
  `heap_caps_malloc(..., MALLOC_CAP_SPIRAM)`), not regular heap.
- `AudioArbiter` / `core::AudioOwner` ownership model does not change. AAC
  is a second decode backend behind the same "who owns the I2S channel"
  arbitration (`boards/touch_lcd_154/audio_owner.h/.cpp`), not a parallel
  independent path.
- Verification standard: "it builds" is not "it works." Every phase that
  touches decode/playback/I2S must be confirmed by an actual flash +
  serial-monitor + audible check before being reported as done.

## Phases 1-5 — done (summary)

Vendored `minimp4` + Helix AAC (Phase 1), proved MP4 demux against real
JioSaavn streams log-only (Phase 2), built the AAC decode task driven by
minimp4's sample table with a straddling-frame bug found and fixed on
hardware (Phase 3, 0 bad frames/starves across two full tracks post-fix),
wired Content-Type-equivalent routing into `companion_ui.cpp` via
`route_music_url()` after an earlier two-TLS-connection probe design caused
a real hardware crash and was replaced (Phase 4), and did a cleanup pass
(Phase 5). Full narrative, real serial logs, and root-cause writeups for
each phase's hardware bugs live in git history (commits `77d6810`,
`3a18325`, `5ab0f25`) — read those commit messages and diffs directly if
the detailed history is needed; it is not repeated here.

Two bugs surfaced by continued real-hardware use after Phase 5 (not caught
by phase-by-phase verification, which never long-press-exited mid-track or
listened critically for glitches):

1. Exit during Music playback didn't stop it — `companion_ui.cpp`'s `end()`
   only checked `bsp_mp3_owner()`. Fixed by also checking
   `bsp_aac_owner()`/`bsp_aac_stop()`. Confirmed fixed on hardware at the
   time — but see Phase 6 below: this fix can still read as "doesn't stop
   promptly" when the decode task is blocked inside a slow network read.
2. Choppy/segmented playback — root-caused to `Mp4FrameSource::read_frame()`
   fetching exactly one AAC frame's worth of bytes (as little as 6 bytes)
   per network read, no read-ahead buffer, unlike MP3's 4096-byte ring
   buffer. Not fixed as of Phase 5.

## Phase 6 — Audio pipeline stability (choppy playback / slow exit / background noise)

Three real-hardware symptoms, tracked as one phase because the first two
share a root cause and the fix order matters (fixing 1-2 changes what step
3-5 are even measuring):

1. **Choppy/segmented AAC playback** (carried over from Phase 5, not yet
   fixed) — no read-ahead buffer on the AAC frame path.
2. **Exit doesn't stop playback promptly** — plausibly not a separate bug
   from #1: `bsp_aac_stop()` sets `s_cancel_seq`/`s_stop_requested`, but
   `task_entry`'s decode loop only checks `s_stop_requested` once per frame
   ([bsp_aac.cpp:444](../boards/touch_lcd_154/bsp_aac.cpp#L444)) — not
   inside `Mp4FrameSource::read_frame()`'s own read loop
   ([bsp_aac.cpp:256-303](../boards/touch_lcd_154/bsp_aac.cpp#L256-L303)).
   If that task is blocked inside a single slow network read (exactly the
   scenario #1 is about), the stop signal isn't observed until that read
   returns. Confirm this hypothesis with real logging before assuming it's
   the whole story — don't skip straight to "adding the buffer fixed it."
3. **Background noise/crackling** — likely I2S DMA underrun, not an AAC-only
   issue (MP3/Radio should be checked too). Contributing factors already
   confirmed in the current code:
   - `dma_buf_count=8, dma_buf_len=256` ([audio.cpp:90-91](../boards/touch_lcd_154/audio.cpp#L90-L91))
     — ~46ms of DMA buffer at 44.1kHz, thin margin for any scheduling delay.
   - `use_apll=false` ([audio.cpp:92](../boards/touch_lcd_154/audio.cpp#L92)),
     with `bsp_audio_set_sample_rate()` calling `i2s_set_clk()` synchronously
     from inside the decode task on every new stream
     ([audio.cpp:180](../boards/touch_lcd_154/audio.cpp#L180),
     [bsp_mp3.cpp:209](../boards/touch_lcd_154/bsp_mp3.cpp#L209)).
   - Both `mp3_decode` and `aac_decode` tasks run at priority 2, pinned to
     core 0 ([bsp_mp3.cpp:351](../boards/touch_lcd_154/bsp_mp3.cpp#L351),
     [bsp_aac.cpp:618](../boards/touch_lcd_154/bsp_aac.cpp#L618)) — same
     core as the WiFi stack, and the same task also does the blocking
     network `read()` that feeds the decoder, so any WiFi-side latency
     stalls PCM supply directly.
   - Open question, not yet checked: whether `es8311_init`
     ([audio.cpp:69](../boards/touch_lcd_154/audio.cpp#L69)) configures the
     ES8311 as I2S slave (required, since the ESP32 side is
     `I2S_MODE_MASTER`) — a master/master mismatch would cause FIFO
     underrun independent of everything else above.

### Fix order (do not reorder — later steps' measurements depend on earlier ones landing first)

1. **AAC read-ahead buffer**: give `Mp4FrameSource` a PSRAM ring buffer
   (same shape as `bsp_mp3.cpp`'s `s_input`), sized for roughly 1-2 seconds
   of encoded AAC (tens of KB), filled several frames ahead of what the
   decoder is consuming instead of one synchronous fetch per frame. This is
   the primary fix for symptom 1.
2. **Cancellation responsiveness**: add an `s_stop_requested` check inside
   `Mp4FrameSource::read_frame()`'s own read loop (not just once per frame
   in the outer loop), so a slow/stalled network read doesn't delay a stop
   request. Re-test symptom 2 after step 1 lands — the read-ahead buffer
   alone may make this moot in practice; only add the extra check if slow
   exits still reproduce.
3. **Task topology**: split network read and PCM-feed/I2S-write into two
   tasks (or at minimum raise decode task priority) so WiFi stack activity
   on core 0 can't stall I2S output directly. Apply to both `bsp_mp3.cpp`
   and `bsp_aac.cpp` for consistency — don't fix only the AAC path if MP3
   shares the same task-topology risk.
4. **DMA buffer size**: only after 1-3 land, re-test symptom 3 and, if still
   present, increase `dma_buf_len` (e.g. 4×512 instead of 8×256). Measure
   before/after — don't tune blind.
5. **APLL A/B test**: only after 1-4, real-hardware listening comparison
   with `use_apll` on vs off. Community reports disagree on whether APLL
   helps or introduces glitches on ESP32 — resolve by listening on this
   board, not by picking whichever a forum post recommends.
6. **ES8311 slave-mode check**: confirm (from the ES8311 datasheet already
   in `SOURCES.md` and the current `es8311_init` call) that the codec is
   configured as I2S slave. Reference against Espressif's
   `peripherals/i2s/i2s_codec/i2s_es8311` example for the expected
   clock-role wiring if the current call site's arguments are ambiguous.
7. **Truncated-frame handling** (separate root cause, verify don't assume):
   `Mp4FrameSource::read_frame()` can hand `AACDecode` a frame with fewer
   bytes than expected when a network read comes up short (partial-frame
   handling in the current buffer logic needs re-checking once step 1's
   ring buffer replaces the direct-fetch path). Confirm on hardware whether
   this — or the DMA/task-topology issues above — is the actual source of
   crackling before changing decoder-input logic; log frame sizes vs
   requested sizes if it doesn't visibly correlate with the DMA-side fixes.

### Verification

- Each numbered step above gets its own real-hardware pass: flash, play a
  full real Music track, listen critically (not just "is it audible"),
  long-press exit mid-track and time the stop, check Radio (MP3) is
  unaffected by any shared change (steps 3-5 touch code both backends use).
- Report frame/starve/bad-frame counters (already exposed by both decode
  tasks) alongside subjective listening notes for each step, not listening
  notes alone.
- Stop and report back after each step rather than pushing through all
  seven silently — some steps may turn out to fully resolve a symptom the
  later steps assumed they'd still need to address.
