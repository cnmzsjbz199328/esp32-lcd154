# Music AAC-in-MP4 Playback — Phase 1B Implementation Plan

> Status: Phases 1-5 complete and hardware-verified (commits `77d6810`,
> `3a18325`, `5ab0f25`). Music AAC-in-MP4 playback works end-to-end through
> the real UI; Radio (MP3) confirmed unaffected.
>
> **Phase 6 steps 1 and 3 done and hardware-verified** (commit `db6b8e0`):
> AAC read-ahead ring buffer + splitting network reads onto a separate
> feeder task from decode/I2S-write, for both `bsp_aac.cpp` and
> `bsp_mp3.cpp`. Confirmed on hardware: choppy/segmented Music playback is
> gone, and exit-during-playback stayed fast (step 2's extra cancellation
> check was confirmed moot per the plan's own conditional and skipped).
> Steps 4-6 (DMA buffer size, APLL, ES8311 slave-mode) remain open — Radio
> still has audible background noise. **Phase 7 (below) is implemented and
> builds clean, not yet hardware-verified**: a real-hardware crash found
> while testing Phase 6 — Radio started right after exiting Music sometimes
> plays no audio and later hangs/resets — traced to a cross-backend race in
> the audio arbiter's priority preemption, not something Phase 6's steps
> cover. Needs the repeated-trial hardware verification described in
> Phase 7's own Verification section before it can be called done.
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

1. ~~**AAC read-ahead buffer**~~ — done. `Mp4FrameSource` gained a 64KB PSRAM
   ring, filled ahead of what the decoder consumes instead of one
   synchronous fetch per frame.
2. ~~**Cancellation responsiveness**~~ — skipped per its own condition: exit
   stayed fast after step 1 landed, so the extra `read_frame()`-internal
   stop check was never added.
3. ~~**Task topology**~~ — done for both backends: each now runs a feeder
   task (owns all source reads, stays on core 0 with WiFi/BT) and a
   decode+I2S-write task (moved to core 1), connected by the new
   `SpscByteRing` (`spsc_byte_ring.h`). Hardware-confirmed: Music no longer
   sounds segmented.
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

## Phase 7 — Cross-backend audio-arbiter race (Radio preempting mid-teardown Music)

Found on hardware while re-testing Phase 6: exit Music, immediately start
Radio → sometimes no audio plays, and the device hangs/resets after a
delay of a few to tens of seconds (not instantly, consistent with a
corrupted driver/DMA state rather than an immediate fault). Root-caused by
reading, not guessed:

- [`core::AudioArbiter::acquire()`](../lib/companion_core/core/audio_arbiter.h#L23-L48)
  lets a higher-priority owner (`RADIO` > `MUSIC`) preempt **immediately**,
  without waiting for the current owner to actually finish tearing down.
- `bsp_aac_stop()` only sets `s_stop_requested`; the AAC decode task keeps
  running until it next checks that flag (once per frame), then — as of
  Phase 6 step 3 — waits for its feeder task to go idle, *then* calls
  `bsp_audio_amp(false)` and `bsp_audio_set_sample_rate(previous_rate)`
  unconditionally
  ([bsp_aac.cpp](../boards/touch_lcd_154/bsp_aac.cpp), tail of `decode()`).
- None of [`audio.cpp`](../boards/touch_lcd_154/audio.cpp)'s hardware
  entry points (`bsp_audio_write_stereo/mono`, `bsp_audio_set_sample_rate`
  → `i2s_set_clk()`, `bsp_audio_amp`) take any lock or check who currently
  holds the arbiter — they'll run for whichever task calls them.
- So if Radio's `acquire(RADIO)` succeeds while AAC's decode task is still
  in that teardown tail, both tasks touch the same I2S peripheral at once:
  AAC's `bsp_audio_amp(false)` can land after Radio's `bsp_audio_amp(true)`
  (silencing audio that's actually decoding fine — matches "no audio
  played"), and AAC's `i2s_set_clk(previous_rate)` can race Radio's own
  `i2s_set_clk(radio_rate)` on the same non-reentrant driver state
  (plausible cause of the delayed hang/reset).
- This race predates Phase 6 — it's inherent to the arbiter's asymmetric
  priority-preemption design — but Phase 6 step 3's feeder-idle wait
  widened the teardown window, making it noticeably easier to hit.

### Fix

1. **Make arbiter reads lock-free and race-safe**: change
   `AudioArbiter::m_current`/`m_suspended` from plain enums to
   `std::atomic<AudioOwner>`. `acquire()`/`release()` keep being called
   only under `bsp_audio_owner_mutex()` as today (no change to existing
   call sites' locking) — this only makes it safe to *read* `holds()`
   from a decode loop without taking that mutex, so the hot per-frame path
   doesn't gain a new lock.
2. **Notice preemption immediately in the decode loop**: in both
   `bsp_aac.cpp`'s per-frame loop and `bsp_mp3.cpp`'s per-frame loop,
   change the stop check from `if (s_stop_requested.load(...)) break;` to
   also break when `!s_arbiter.holds(owner)` — so losing arbitration stops
   playback even if something preempts without calling `bsp_*_stop()`
   first (not just the exit-then-Radio path this phase found).
3. **Guard the teardown hardware calls**: before `decode()` calls
   `bsp_audio_amp(false)` / `bsp_audio_set_sample_rate(previous_rate)` at
   its tail, take `bsp_audio_owner_mutex()` and check
   `s_arbiter.holds(owner)` (mirroring the check `release_owner_if_current()`
   already does). Only run those two hardware calls if still true — if
   we've been preempted, the new owner is already configuring the hardware
   for itself, and our restore calls would stomp on it. Apply to both
   `bsp_mp3.cpp` and `bsp_aac.cpp`.

### Verification

- Reproduce the original sequence (play Music, exit, immediately start
  Radio) repeatedly on hardware before the fix to confirm the failure rate,
  then repeat the same count after, rather than declaring it fixed from
  one clean run.
- Also test the reverse direction (Radio playing, switch to Music) and
  rapid back-to-back switches, since the arbiter's preemption rule is
  symmetric in code even though only Radio-over-Music was observed
  failing so far.
- Confirm Radio's background noise (Phase 6 steps 4-6, still open) isn't
  conflated with this race in future testing — they're different bugs;
  don't fix one and assume the other is gone too.

### Phase 7 follow-up — same-owner source reuse race (Radio channel switch)

Found on hardware while re-testing Phase 7 above: Music → Radio now plays
fine (confirming the cross-backend fix), but switching Radio *channel*
while Radio is already playing still reset the device. Different bug, same
family: a **same-owner** reacquire (`RADIO` → `RADIO`) never releases the
arbiter between switches (`AudioArbiter::acquire()`'s same-owner branch
returns `true` immediately, by design, for exactly this "change stations
without losing priority" case), so `RadioManager::selectPreset()` /
`beginConnect()` flips state straight to `CONNECTING` with no
`bsp_mp3_stop()` in between
([radio_preset.h](../lib/companion_core/core/radio_preset.h#L158-L162)).
When the async resolve for the new station completed,
[companion_ui.cpp](../boards/touch_lcd_154/companion_ui.cpp)'s
`update_radio()` called `m_radio_source.reset(result.stream_url)` directly
on the single `HttpMp3Source` member still owned by the *old* station's
decode/feeder tasks — mutating (and closing) the live
`net::HttpStreamClient` out from under a task that might be mid-`read()`
on it. `bsp_mp3.h`'s own doc comment on `Mp3Source` says a source "must
remain alive until playback reaches a terminal state" — this call site
didn't honor that. `update_music()`'s track-switch path had the identical
shape against `m_music_source` (Music's MP3-routed tracks only; the AAC
path allocates a fresh `Mp4FrameSource` per `decode()` call and was never
exposed).

**Fix**: replaced each single reused `HttpMp3Source` member with a
2-element ping-pong array (`m_radio_sources[2]` / `m_music_sources[2]`,
plus an index that flips on every successful switch). Each switch resets
and plays the *other* slot, never the one the previous switch handed to
the decoder — by the time that slot is reused two switches later, the
decode task has had a full user-input (and, for Radio, an async resolve)
round trip to finish tearing it down, well past the single-frame window
its stop check needs. `bsp_mp3_play_source()`'s own internal handoff
(new-pointer request under the owner mutex, sequential single decode
task) was already safe for cross-object switches — the bug was reusing
one object in place, not the arbiter or the decode task's own logic.

Builds clean; superseded in practice by follow-up #3 below before it could
be hardware-verified on its own — the ping-pong buffering is still correct
and kept, but it wasn't the whole story.

### Phase 7 follow-up #3 — stopped Radio source never actually closes its connection

Found immediately after follow-up #2 above: on hardware, switching Radio
channel still reset the device, now specifically while the *previous*
channel was still audibly playing, before the next one ever started.
Root-caused by reading, not guessed:

- [`decode(Mp3Source*, owner)`](../boards/touch_lcd_154/bsp_mp3.cpp) never
  called anything to close the network connection underneath a stopped
  `Mp3Source` — only the SD-card path got an explicit `.close()`, and only
  from `task_entry`, *after* `decode()` returned, not from inside it.
- So `bsp_mp3_stop(RADIO)` only ever set a flag; the decode task noticed it
  and stopped reading, but the `HttpMp3Source`'s underlying
  `net::HttpStreamClient` — an HTTPS/TLS connection to
  `esp32-cyber-backend...workers.dev` — stayed open until that ping-pong
  slot was `reset()` for reuse two switches later (follow-up #2's fix).
- Meanwhile `update_radio()` never called `bsp_mp3_stop()` on a channel
  switch at all — it let the old station keep streaming (old TLS session
  open) for the entire duration of the new preset's async resolve, which
  itself opens a second HTTPS/TLS connection to the same backend
  (`RadioTask::resolve_once()`), and then the new stream opens a third once
  resolve completes. Stacking 2-3 concurrent mbedTLS sessions on an
  ESP32-S3 is the same TLS memory-pressure failure mode
  `http_mp3_source.h`'s own comment already documents from an earlier,
  different bug (the removed Content-Type-probe double-connection design) —
  not something Phase 6/7's arbiter work touches at all.

**Fix**:
1. [`bsp_mp3.h`](../boards/touch_lcd_154/bsp_mp3.h)'s `Mp3Source` interface
   gained a `virtual void close() {}` hook (default no-op, so nothing else
   implementing it needs to change). `decode()` now calls `source->close()`
   right after confirming the feeder task is idle and before returning —
   the same point in the sequence that was already the "only this task
   touches `source` now" guarantee the feed-idle wait exists for.
2. [`http_mp3_source.h`](../boards/touch_lcd_154/http_mp3_source.h)'s
   `HttpMp3Source::close()` closes `m_stream` and resets state, so a
   stopped Radio/Music stream's TLS session actually drops within a frame
   or two of the stop request, not whenever it's next reused.
   `SdFileSource::close()` already had the matching signature and is now
   picked up as the override automatically; its redundant explicit
   `task_entry`-side close after `decode()` returns was removed.
3. [`companion_ui.cpp`](../boards/touch_lcd_154/companion_ui.cpp)'s
   `update_radio()` now calls `bsp_mp3_stop(RADIO)` (if Radio currently
   owns the channel) at the moment it detects a genuinely new preset
   selection, immediately before requesting the resolve — cutting the old
   station right away instead of leaving it running through the whole
   resolve+reconnect window. At most one Radio-owned connection should
   exist at a time now.

Builds clean; **not yet hardware-verified** — needs the same repeated
Radio channel-hopping trial on real hardware that reproduced both this and
follow-up #2 before either can be called done.
