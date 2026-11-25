# DT Track Redesign Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** DT Track without picture views, with its own knobs, abstract page backgrounds and a new MAIN, and with any set of Overbridge sources per instance, summed.

**Architecture:** The source set is 21 appended bool parameters with pure rules in a new `source_set.h`; the legacy Source writes through on change. `StreamReader` gets one summing `process()` (a source mask per output pair, per-source fades). The skin is generated directly (no gen_ui) by a rewritten `tools/make_skin.py` from pure-Python art (`raster.py`, `dt_art.py`) with text baked in through CoreText (`text_masks.swift`).

**Tech Stack:** C++17 (MPC Plugin SDK framework), Python 3 standard library, Swift/CoreText (skin text only, macOS), Titillium Web (SIL OFL).

**Spec:** `docs/superpowers/specs/2026-11-25-dttrack-redesign-design.md` (approved by Dima 2026-11-25). Spike code to reuse: branch `spike/dttrack-redesign` (`tools/raster.py`, `tools/dt_art.py`, `tools/text_masks.swift`, `tools/fonts/`, `tools/spike_skin.py`, the spike's `DTTrack.cpp` diff).

## Global Constraints

- Parameter order append-only: 0-41 keep ids and places; new: 42 `src_main`, 43-58 `src_t1`..`src_t16`, 59 `src_delay`, 60 `src_reverb`, 61 `src_chorus`, 62 `src_input`, 63 `midi`; test-build `invert` stays last.
- Toggle `42 + s` is Overbridge pair `s` (0 Main, 1-16 tracks, 17 Delay, 18 Reverb, 19 Chorus, 20 Input).
- Manufacturer "Shostak", uid "SnVB" never change. Never lower Overbridge blocks per transfer below 24.
- Realtime: no allocation, locks, logging or I/O in `process()` or `parameterChanged`; at most 24 notifications per block (`kMaxNotifications`).
- Display texts at most 31 bytes, ASCII.
- Skin component entries version 2; no `Label` of type `Text`; no `Label` overlapping a `Button`; backgrounds 1280 x 628.
- Code, comments, commits, docs in English. Commits end with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.
- Checks: `plugins/DTTrack/tests/run.sh`, `python3 tools/test_skin.py`, host_sim seeds 1-5, `validate.py` (via build.py), `tools/check_undefined.sh`.
- MPC: install only with `mpc_remote.py <ip> add plugins/DTTrack --drive 1 --yes --no-color`; `restart --yes` only after Dima's yes; hands-on steps in AskUserQuestion with done/skip, one at a time.

## Review Focus

1. A project saved with several sources, reloaded: the MPC writes the loaded values again (stale legacy Source) → the set must survive (Task 3 test `replay_keeps_set`).
2. Main tapped on while another thread runs `process()` → never an empty set (Task 3 test `main_tap_race`).
3. A sweep of the MIDI Q-Link through 18 values, or pad taps under Auto → no SysEx sample read (Task 3 test `no_read_on_midi_change`).
4. All 21 sources on at once (the C-instance case plus Main off) → no NaN, level = plain sum, no clicks on toggling (Task 2 test `sum_all_sources`).
5. Two instances that double a pair (same Track, or Main vs Track) → the status line says so within 31 bytes and redraws when it changes (Task 4 tests).

---

### Task 1: Retire the pictures in the plugin

**Files:**
- Delete: `plugins/DTTrack/src/views.h`, `plugins/DTTrack/tests/test_views.cpp`
- Modify: `plugins/DTTrack/src/DTTrack.cpp` (frame computation and notification, `shownFrame_`, `#include "views.h"`), `plugins/DTTrack/tests/run.sh` (drop test_views), `plugins/DTTrack/tests/test_plugin.cpp` (frame tests)

**Interfaces:**
- Produces: params 36-41 unchanged ids/names (`d_src`/SrcView .. `d_lfo3`/Lfo3View), ranges kept as literal frame counts {256,128,144,189,189,189}, not automatable, never set or notified, `formatValue` → `" "`. `kFirstFrame == 36`, `kAfterFrames == 42`.

- [ ] **Step 1:** In `test_plugin.cpp` replace the frame-moving tests with `frames_inert`: after `setPlain(freq, 10, 127)` and 2 blocks, `g_automate[36..41] == 0` and each frame param's value is unchanged; keep `frame params: ... not automatable` and `frame_text_blank`. Remove `#include "views.h"`.
- [ ] **Step 2:** Run `plugins/DTTrack/tests/run.sh` → FAIL (`frames_inert`).
- [ ] **Step 3:** In `DTTrack.cpp` remove `views.h`, the frame block in `process()`, `shownFrame_`; declare the six params with the literal ranges above; drop `test_views` from `run.sh`; delete the two files.
- [ ] **Step 4:** Run `run.sh` → all pass; `python3 deps/mpc-plugin-sdk/tools/build.py plugins/DTTrack` → 0 errors (the committed skin still references 36-41: fine).
- [ ] **Step 5:** Commit `refactor(dttrack): retire the picture frames (params 36-41 kept inert)`.

### Task 2: Summing reader

**Files:**
- Modify: `plugins/DTTrack/src/reader.h`, `plugins/DTTrack/tests/test_reader.cpp`, `plugins/DTMulti/src/DTMulti.cpp`

**Interfaces:**
- Produces (replaces today's multi-pair `process`):
  ```cpp
  // One stereo output: the sum of the pairs whose bit is set in `mask` (bit s = Overbridge pair s),
  // each fading in/out over kFadeFrames when its bit changes. outL/outR already zeroed.
  bool process(InstanceStats* slot, uint32_t mask, float* outL, float* outR, int n,
               float extraMs, float* gain, float targetGain);
  ```
  `kMaxPairs` goes; sources up to `kNumSources` (21). An empty mask returns false (silence) without touching the timeline cursor's steadiness.
- DT Multi: two `StreamReader`s (one per output pair), each `process(slot, 1u << source, ...)`.

- [ ] **Step 1:** Change `Rig::play(int source)` to take a mask (`1u << source` at old call sites); add tests:
  - `sum_two_sources`: noise in pairs 1 and 2; after the start fade, mask {1,2} output equals output(mask {1}) + output(mask {2}) from fresh rigs with the same timeline steps, within 1e-6 per sample.
  - `toggle_on_fades`: DC +1 in pair 1 and pair 3; play {1} 6 blocks, then {1,3}: step between consecutive samples ≤ 1.5/kFadeFrames, ends at 2.0 ± 1e-3.
  - `toggle_off_fades`: then {3}: same step bound, ends at 1.0 ± 1e-3.
  - `sum_all_sources`: every pair DC 0.05; mask = all 21 bits; ends at 1.05 ± 1e-3, all finite.
  - `empty_mask_silent`: mask 0 → returns false, output zero; then {1} fades in from silence.
  - keep every existing test (source change = mask change {1} → {2} must still pass its crossfade bound).
- [ ] **Step 2:** `run.sh` → FAIL (compile: new signature).
- [ ] **Step 3:** Implement in `reader.h`: per-source weight `w_[21]` ramping toward 0/1 by `1/kFadeFrames` per frame, only while some weight moves; per block an active list (bits set or weight > 0); per frame accumulate the four taps of each active source's L and R weighted by `w_`, then one Hermite per side; the resync crossfade (`xPos_`) applies the same weights to the old position; `fade_` (start from silence) multiplies the sum as now; `slot->...` stats as now. Remove `prevSources_`/`xSources_`.
- [ ] **Step 4:** `run.sh` → all pass. Update `DTMulti.cpp` to two readers; `python3 deps/mpc-plugin-sdk/tools/build.py plugins/DTMulti` → builds. (DTTrack.cpp: call with `1u << source` for now so it builds.)
- [ ] **Step 5:** Commit `feat(dttrack): reader sums a source mask with per-source fades`.

### Task 3: Source set parameters, rules and MIDI track

**Files:**
- Create: `plugins/DTTrack/src/source_set.h`, `plugins/DTTrack/tests/test_sources.cpp`
- Modify: `plugins/DTTrack/src/DTTrack.cpp`, `plugins/DTTrack/src/bridge.h` (`InstanceStats::source` → `std::atomic<uint32_t> sourceMask`), `plugins/DTTrack/src/bridge.cpp` (status file prints the mask), `plugins/DTMulti/src/DTMulti.cpp` (stores its mask), `plugins/DTTrack/tests/run.sh`, `plugins/DTTrack/tests/test_plugin.cpp`

**Interfaces:**
- Produces in `source_set.h` (namespace `dtb::sources`, pure functions):
  ```cpp
  constexpr uint32_t kMain = 1u;                      // bit 0
  constexpr uint32_t kTracks = 0x1fffeu;              // bits 1..16
  constexpr uint32_t kAll = (1u << kNumSources) - 1;  // 21 bits
  uint32_t turnOn(uint32_t mask, int s);    // Main on -> {Main}; other on -> mask | bit, Main cleared
  uint32_t turnOff(uint32_t mask, int s);
  uint32_t sanitize(uint32_t mask);         // Main and others -> others
  int midiTrack(uint32_t mask, int midiChoice);  // choice 0 Auto, 1 Off, 2..17 Track 1..16; returns 0..15 or -1
  ```
- DTTrack.cpp: `enum` gains `kFirstSrc = 42`, `kAfterSrc = 63`, `kMidi = 63`; `static_assert(kFirstFrame == 36 && kFirstSrc == 42 && kMidi == 63)`. Members: `std::atomic<int> editing_`, `int lastLegacySource_` (starts 1), `int toldSrc_[21]` (-1 = never told), `uint32_t mask()` reading the 21 params. `midi` choice param, automatable, default Auto. Programs unchanged (they write Source).
- Produces for Task 4: `uint32_t currentMask() const`, `int currentMidiTrack() const` (UI-thread safe, atomics only).

- [ ] **Step 1:** `test_sources.cpp` (add to `run.sh`): `turnOn(0b110, 0) == 1`; `turnOn(1, 5) == 1u<<5`; `turnOn(0b10, 3) == 0b1010`; `turnOff(0b1010, 1) == 0b1000`; `sanitize(0b11) == 0b10`; `sanitize(1) == 1`; `midiTrack(1u<<5, 0) == 4`; `midiTrack((1u<<5)|(1u<<17), 0) == 4` (returns don't count); `midiTrack((1u<<5)|(1u<<6), 0) == -1`; `midiTrack(1u<<5, 1) == -1`; `midiTrack(0, 2+9) == 9`; `midiTrack(1, 0) == -1`.
- [ ] **Step 2:** In `test_plugin.cpp` add (index constants 42..63):
  - `new_params`: names "Src Main", "Src 1".."Src 16", "Src Delay", "Src Reverb", "Src Chorus", "Src Input", "MIDI" at 42..63 (prefixed: "Delay" is already the FX send's name); 42..62 not automatable; 63 automatable; default set = {Track 1}.
  - `old_chunk_track3`: `oldChunk` (generalised to keep the first 42 ids) with Source = 3 → after load and 400 blocks, toggles = {Track 3}; `old_chunk_main`: Source = 0 → {Main}.
  - `new_chunk_roundtrip`: set {Track 2, Track 7, Delay} by setParameter on 44, 49, 59 (Track 1 off), save, load into a fresh instance → same set.
  - `replay_keeps_set`: after that load, `setParameter(1, saved Source normalised)` again → set unchanged.
  - `legacy_change_collapses`: then Source := 9 → {Track 9}.
  - `main_exclusive`: from {Track 2, Track 7}, Main on → {Main}; then Track 4 on → {Track 4}.
  - `pads_redraw`: after Main on and one block, `g_automate[43..62]` counts one notification for each toggle that changed and none for unchanged ones.
  - `main_tap_race`: a thread does 2000 × (Main on, Track 3 on) via setParameter while the main thread processes blocks; after join and 2 blocks, the set is non-empty and has no Main+other.
  - `midi_follows_track`: set {Track 5}, MIDI Auto: a note-on is sent on channel 4; set {Track 5, Track 6}: no note sent; MIDI = Track 6 (choice 7): sent on channel 5.
  - `no_read_on_midi_change`: `g_requests` after 400 blocks, then MIDI swept 0..17 and pads toggled, 10 blocks → `g_requests` unchanged; Read toggled → +1.
- [ ] **Step 3:** `run.sh` → FAIL.
- [ ] **Step 4:** Implement `source_set.h`; in `DTTrack.cpp` add the params, `parameterChanged` (raise `editing_`; legacy Source: if value != `lastLegacySource_` → write the 21 toggles to that one source, then update `lastLegacySource_`; toggle turned on → apply `turnOn` by `set()` on the toggles that differ; lower `editing_`); in `process()`: if `editing_ == 0`, `sanitize`; mask → `reader_.process(slot_, mask, ...)`; `slot_->sourceMask`; channel = `midiTrack(mask, getInt(kMidi))`; `requestSamples()` only when Read changes; notify toggles whose value differs from `toldSrc_` within the shared budget (after the CC notifications), re-notify all after `displayHold_` expires; when the mask has exactly one bit s and s != Source, set Source quietly (store `lastLegacySource_ = s` first so the write-through sees no change). Remove the spike-only `scratch_`.
- [ ] **Step 5:** `run.sh` → all pass; host_sim seeds 1-5 → no FAIL (the state round-trip WARN about the re-saved chunk is acceptable only if the text round trip passes); `tools/check_undefined.sh` clean.
- [ ] **Step 6:** Commit `feat(dttrack): source sets (21 toggles, Main exclusive) and the MIDI track choice`.

### Task 4: Status lines and duplicate warning

**Files:**
- Create: `plugins/DTTrack/src/status_text.h`, `plugins/DTTrack/tests/test_status.cpp`
- Modify: `plugins/DTTrack/src/bridge.h` (`InstanceStats`: `std::atomic<uint32_t> othersMask`), `plugins/DTTrack/src/bridge.cpp` (manager walk: live = `blocks` advanced since the last walk; publish each used slot's OR of other live slots' masks; clear a slot's masks on release), `plugins/DTTrack/src/DTTrack.cpp` (`d_status` range, `formatValue`, `reset()` clears `sourceMask`), `run.sh`, `test_plugin.cpp`

**Interfaces:**
- Produces in `status_text.h` (namespace `dtb::status`):
  ```cpp
  enum Msg : int { kStopped, kSearching, kStarting, kUsbError, kConnected, kNoMidiPort, kNoSource,
                   kAlsoOnOther, kAlsoInMain, kMainDoubles, kNumMsg };
  struct Status { Msg msg; int pair; };   // pair: the doubled pair for the three warnings, else 0
  Status compute(int bridgeState, bool midiPortUp, int midiTrack, uint32_t mask, uint32_t others);
  int code(Status s);            // msg * 32 + pair; d_status range 0 .. kNumMsg * 32 - 1
  Status decode(int code);
  std::string text(Status s);    // <= 31 bytes ASCII
  std::string sampleLine(int midiChoice, uint32_t mask, int midiTrack, const char* name);
  ```
  Texts (exact): "Not running", "Looking for the Digitakt (USB)", "Starting Overbridge...", "USB error: replug the Digitakt", "Connected", "Connected, MIDI port not found", "No source on", "<Pair> also on another DT", "<Pair> also in a Main DT", "Main doubles <Pair>"; `<Pair>` = "Track 5", "Delay", "Reverb", "Chorus", "Input". Warnings only when connected; doubled = lowest pair p with `mask & others` bit p, else (this has Main and `others & (kTracks|returns)`) → kMainDoubles with the lowest such pair, else (`others & kMain` and `mask & (kTracks|returns)`) → kAlsoInMain. Sample line: midiTrack ≥ 0 and name → "T5: " + name cut to 27 bytes; Auto with ≥ 2 Tracks → "MIDI off: several tracks"; Off → "MIDI off"; else " ". "Connected (audio only)" goes (the sample line says why).

- [ ] **Step 1:** `test_status.cpp`: every `text()` of every Msg × pair 0..20 is ≤ 31 bytes and ASCII; `compute(streaming, true, 4, 1u<<5, 1u<<5)` → {kAlsoOnOther, 5}, text "Track 5 also on another DT"; mask {Main}, others {Track 3} → "Main doubles Track 3"; mask {Track 3}, others {Main} → "Track 3 also in a Main DT"; mask 0 → "No source on"; `decode(code(s)) == s`; sampleLine cases above incl. a 40-byte name cut to 31 bytes total.
- [ ] **Step 2:** In `test_plugin.cpp`, `status_warns`: set the desktop stub slot's `othersMask` to {Track 1} with set {Track 1}; after 2 blocks `effGetParamDisplay(kStatus)` = "Track 1 also on another DT" and `g_automate[kStatus]` ≥ 1; change others to 0 → text back to the plain state and notified again. (The desktop stub reports state kStopped: give the stub a test hook `void dtb::testSetState(State)` in the `!__linux__` branch of `bridge.cpp`.)
- [ ] **Step 3:** `run.sh` → FAIL.
- [ ] **Step 4:** Implement `status_text.h`; wire `DTTrack.cpp` (`statusCode` → `status::code(status::compute(...))`, `formatValue` for kStatus/kSample from `decode`/`sampleLine` using `currentMask()`/`currentMidiTrack()`); `sampleKey` includes the sample-line state; bridge walk publishes `othersMask`.
- [ ] **Step 5:** `run.sh`, host_sim seeds 1-5, `check_undefined.sh` → pass.
- [ ] **Step 6:** Commit `feat(dttrack): status line warns about doubled sources; MIDI-off reasons on the sample line`.

### Task 5: Device check A — migration (with Dima)

**Files:** none (results go to `docs/feasibility.md` in Task 8).

- [ ] **Step 1:** Ask Dima (AskUserQuestion) for the go-ahead; install `main`'s build (`git worktree`/checkout of `main` into the scratchpad, `build.py`, `mpc_remote.py add`), `restart --yes` after his yes.
- [ ] **Step 2:** Dima saves project "DTT-old": instance 1 Source = Track 3, instance 2 Source = Main (AskUserQuestion step, done/skip).
- [ ] **Step 3:** Build this branch (old committed skin, new parameters), install, restart (his yes). Dima loads DTT-old: instance 1 plays Track 3 only, instance 2 Main only (check MPC screen through the remote viewer: Source text and `/tmp/dttrack-status.txt` masks over SSH, read only).
- [ ] **Step 4:** The old skin cannot reach 42+: put the spike's skin into this build's output (`git show spike/dttrack-redesign:tools/spike_skin.py` into the scratchpad, `first_src = idx["Src Main"]`, OUT = `plugins/DTTrack/build/Shostak - VST - DT Track/Plugin Skins`, plus the spike's `raster.py`/`dt_art.py`/fonts on its path), install, reload the plugin. On instance 1 set {Track 2, Track 7, Delay}, save as "DTT-new", restart the app (his yes), reload: same set (pads and status file mask), same sound.
- [ ] **Step 5:** Write the outcome into the session notes file; if the set collapses, stop and redesign the legacy write-through with the advisor before Task 6.

### Task 6: Art and text tools

**Files:**
- Create (from `spike/dttrack-redesign`, then tidied): `tools/raster.py`, `tools/dt_art.py`, `tools/text_masks.swift`, `tools/fonts/{OFL.txt,TitilliumWeb-Regular.ttf,TitilliumWeb-SemiBold.ttf,TitilliumWeb-Bold.ttf}`, `tools/test_art.py`

**Interfaces:**
- Produces (`raster.py`): `Canvas(w, h, bg=None)` with `circle`, `ring`, `rect(..., angle, radius)`, `polygon`, `half_disc`, `segment`, `curve`, `concentric`, `paste`, `rgba_bytes`; `write_png(path, w, h, rgba, alpha=True)`, `write_strip(path, frames, alpha=True)`, `text_masks(specs) -> {(text, weight, size): Mask}`, `draw_mask(canvas, mask, x, y, colour, alpha=1.0, anchor="left")`.
- Produces (`dt_art.py`): `PAGES` = ordered list of `(tab, family, accent_hex)` per the spec table; `background(tab, masks) -> Canvas(1280, 628)` (title, page name, "by Shostak" baked in); `ring_frames(size, n, bi, acc) -> [Canvas]` (n = 16 unipolar, 15 bipolar); `cap_image(size) -> Canvas`; `pad(w, h, on, acc, caption_mask) -> Canvas`; `KNOB = 96`.
- Text specs used: ("DT Track","Bold",48), (tab,"SemiBold",22), ("by Shostak","Regular",18), captions ("1".."16" SemiBold 28; "MAIN","DELAY","REVERB","CHORUS","INPUT","MUTE","READ" SemiBold 22).

- [ ] **Step 1:** `tools/test_art.py`: `write_png` of a 3 x 2 canvas round-trips through a minimal PNG reader in the test (IHDR size, 8-bit RGBA); `ring_frames(96, 16, False, acc)`: frame k has exactly k lit dots (count pixels at the 15 dot centres ≈ accent); `ring_frames(96, 15, True, acc)` frame 7 has only the centre dot lit; `background(t)` is 1280 x 628 for every tab in `PAGES` and has non-background pixels in the title area; `text_masks([("DT Track","Bold",48)])` returns a mask wider than 100 px with nonzero coverage (skipped with a message when `swift` is missing).
- [ ] **Step 2:** Run `python3 tools/test_art.py` → FAIL (modules missing).
- [ ] **Step 3:** Bring the files from the spike (`git show spike/dttrack-redesign:<path>`); add `PAGES`, `background()` for all eight tabs (compositions from the spec table; shapes in y < 440, fading toward the knob row), the bipolar ring with 15 frames, captioned `pad()`.
- [ ] **Step 4:** `python3 tools/test_art.py` → pass.
- [ ] **Step 5:** Commit `feat(tools): pure-Python art and CoreText text masks for the DT Track skin` (font licence included).

### Task 7: Skin generator and the new skin

**Files:**
- Rewrite: `tools/make_skin.py`, `tools/test_skin.py`
- Delete: `tools/make_views.py`, `tools/test_make_views.py`, `plugins/DTTrack/ui.json` (if no longer read; README and CLAUDE.md lines about gen_ui/ui.json updated), every `plugins/DTTrack/skins/*` regenerated
- Modify: `CLAUDE.md` (skin line), `plugins/DTTrack/README.md` (Pages section)

**Interfaces:**
- Consumes: Task 6's `dt_art`/`raster` API; `build/params.json` names: "Volume", "Extra", "Transpose", "MIDI", "Mute", "Read", "Status", "Sample", "Src Main", "Src 1".."Src 16", "Src Delay", "Src Reverb", "Src Chorus", "Src Input", and the section knobs by name (Tune, Start, Length, Level; Freq, Reso, Env Depth, F.Decay; Attack, Decay, Pan, Amp Vol; Delay, Reverb, Chorus, Drive; LFOn Spd/Dep/Dst/Wav). `make_skin.py` fails if a name is missing or not unique.
- Layout (1280 x 628 tab coordinates): background `0 0 1280 628`; MAIN pads x 44 + c·124, y 136 / 208, 112 x 60; buses y 288, 186 x 60, x 44 + i·198; MUTE/READ x 1048, y 136 / 208, 120 x 60; Status `340 14 820 40` (26 px white), Sample `340 56 820 34` (22 px grey); knob slots 278 x 158 at y 462, x = 1, 281, 561, 841 on MAIN and 23, 343, 663, 983 on section pages; `qlinkBoundsData` last row `8 458 1264 166`.
- Q-Links: one bank (Q-Link 1-4) per tab; Program Mode as today with Q-Link 2 → 63.

- [ ] **Step 1:** Rewrite `test_skin.py` checks (spec "Skin generator" list): 8 tabs MAIN, SRC, FLTR, AMP, FX, LFO1, LFO2, LFO3 in order; all entries version 2; every `Parameter N` < number of params; MAIN has 23 Buttons bound to 42..62, Mute, Read; each tab's 4 knob slots bound to the right params by id; no `"type": "Text"`; no Label bounds intersecting a Button's; every referenced image exists and backgrounds are 1280 x 628 (read the PNG header); one Q-Link bank of four per tab and Program Q-Link 2 = 63; `replacementStrings` exist for MIDI, the three LFO Dest/Wave pairs and Source; decoded image memory (w·h·4 summed over files) < 45 MB.
- [ ] **Step 2:** `python3 tools/test_skin.py` against the old skin → FAIL.
- [ ] **Step 3:** Rewrite `make_skin.py` (structure of the spike's `spike_skin.py`: knob slot custom components per accent and polarity with ring `Image` FilmStrip + `RotatingImage` cap, Name/Value labels; overlay definitions copied as text from a reference file committed as `tools/skin_overlays.json.txt` taken from today's TUI.json); `--into-build` adds an Invert pad on MAIN for the test build. Run it; delete `make_views.py`, `test_make_views.py`; build.
- [ ] **Step 4:** `python3 tools/test_skin.py` → pass; `build.py` → 0 errors, 0 warnings; host_sim seeds 1-5; `check_undefined.sh`.
- [ ] **Step 5:** Commit `feat(dttrack): new skin - own knobs, abstract backgrounds, MAIN with source pads`.

### Task 8: Device check B, docs, review, merge offer

**Files:** `docs/feasibility.md` (step 11: spike findings and Task 5/8 results), `plugins/DTTrack/README.md`, session notes file.

- [ ] **Step 1:** Install, reload the plugin on its track (skin) or restart (binary; Dima's yes). With Dima, one AskUserQuestion step each: every tab's look; pads and Main exclusivity; sum and toggling while playing; MIDI Auto with one and two Tracks, MIDI = Track N; Q-Links on all 8 tabs; two instances doubling Track 1 → warning; DTT-old and DTT-new load right; `Shmem` (read-only SSH `grep Shmem /proc/meminfo`) in a fresh app session before and after loading DT Track (target < 45 MB growth).
- [ ] **Step 2:** CPU: `probes/dthost` with one instance, mask = 20 sources, 2 × 15 s at block 128 → record process() time; bound: ≤ the cost of 20 single-source instances.
- [ ] **Step 3:** Write feasibility step 11 and README (pages, source set, MIDI choice, status texts); remove `tools/spike_skin.py` if it was brought over.
- [ ] **Step 4:** Ask the advisor to review the whole branch (`git diff main...HEAD`); fix what holds up; all Mac checks again.
- [ ] **Step 5:** Commit; offer Dima the merge into `main` (not without his yes); Tasker: task to `review`.
