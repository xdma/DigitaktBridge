# DT Track views and section pages Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Split DT Track's SOUND/LFO pages into Digitakt-style section pages (SRC, FLTR, AMP, FX, LFO1-3), each with a small picture above its four knobs, and add the Digitakt II's third LFO.

**Architecture:** Knobs still come from `ui.json` through the SDK's `gen_ui.py` (top three grid rows `"empty"`, knobs in the bottom row). `tools/make_skin.py` inserts the pictures into each tab: film-strip Images drawn by `tools/make_views.py`, the native `Envelope` widget, value Labels. Pictures that depend on two or more controls use a hidden frame parameter that the plugin computes in `process()` (functions in a new `src/views.h`, whose constants `make_views.py` also reads).

**Tech Stack:** C++17 (MPC Plugin SDK framework, VST2), Python 3 stdlib only (no PIL), MPC Live III for device checks.

**Spec:** `docs/superpowers/specs/2026-11-25-dttrack-views-design.md`

## Global Constraints

- Branch `feat/dttrack-views`. Chat with Dima in Russian; code, comments, commits, docs in English.
- Parameter order is append-only: indices 0-31 (Volume ... Read) never change; LFO3 then hidden frame parameters go after Read.
- Hidden frame parameters: `displayParam` (int, `automatable = false`), display text `" "`, told with `notifyHostParameterChanged` only on change, within `kMaxNotifications` (24) per block, re-told after `reset()`.
- LFO3 CCs: Speed 78 (LSB 62, HiRes), Depth 86 (LSB 63, HiRes), Destination 28 (Dest), Waveform 29 (Wave); defaults as LFO1/2 (8192, 8192, 0, 0).
- Film strips: vertical, frame 0 on top, native size (no scaling), each at most 16384 px tall unless Task 1 proves taller works.
- TUI component entries are version 2 (version 1 gives a grey screen).
- Never lower Overbridge blocks per transfer below 24; never run `tools/mpc_firmware.py`; MPC app restart only after Dima says yes; install only with `mpc_remote.py ... add plugins/DTTrack --drive 1 --yes --no-color` (MPC IP was 192.168.1.27).
- After every build: `tools/check_undefined.sh`; `python3 deps/mpc-plugin-sdk/tools/validate.py plugins/DTTrack`; `host_sim ... test --seed N` for N in 1..5 all PASS.
- Memory budget: all views together add at most ~100 MB with 16 instances; shrink frames before dropping views.
- Hands-on device steps go to Dima inside AskUserQuestion dialogs, one step per question, with the probe already running in the background.

## Review Focus

- A project saved before this change (32 parameters, no LFO3, no frame parameters) loads: existing values intact, LFO3 at defaults, nothing sent to the Digitakt. → Task 2 test `old_state_loads`.
- Turning a knob on the Digitakt (inbound CC) moves the picture too, not only turning it on the MPC. → Task 4 test `inbound_cc_moves_picture`.
- Many changes in one block (all controls loaded at once, or an encoder burst) exhaust the 24-notification budget; frame parameters must still be told in a later block, never dropped. → Task 4 test `frames_told_after_budget`.
- Bipolar and hi-res centres: LFO Depth 8192 and Env Depth 64 draw a flat line; the extremes hit the first and last levels with the right sign. → Task 3 tests.
- Source = Main or Delay/Reverb (no channel): knobs and pictures still follow each other; nothing is sent. → Task 4 test `pictures_follow_without_channel`.

---

### Task 1: Device check before fixing the design

Throwaway; extends the `DTTRACK_TEST_VIEW` spike only. Answers the spec's five open device questions; the answers pick branches in Tasks 3, 5 and 6.

**Files:**
- Modify: `tools/make_views.py` (RGBA output; a 20480 px tall test strip; a semi-transparent overlay)
- Modify: `tools/make_skin.py` (spike VIEW tab: rows 0-2 `"empty"`, knobs in row 3; add the tall strip and the overlay)
- Modify: `docs/feasibility.md` (new "Step 9")

**Interfaces:**
- Produces (recorded in feasibility.md step 9, read by later tasks): `BANKS` = `Row` or `RowTopDown` for section pages; `MAX_STRIP_PX` = 16384 or the tallest height that rendered; `ALPHA_OK` yes/no; `ENVELOPE_DRAG_OK` yes/no; memory per instance (MB).

- [ ] **Step 1:** `png()` in `make_views.py` gains an RGBA mode (colour type 6); add `test_strips(out)` writing `view_tall.png` (400 x 160 px x 128 frames = 20480 px, frame number drawn as a bar width so frames are distinguishable) and `view_overlay.png` (400 x 120, one frame, RGBA: transparent with a 50 %-alpha white band over x 120-280).
- [ ] **Step 2:** In the spike VIEW tab: page controls `["empty"] * 12 + [Freq, Reso, Attack, Decay]`; components: `view_filter.png` at `23 40 400 120`, `view_overlay.png` (Regular image) on top of it at the same bounds, `view_tall.png` bound to View at `463 40 400 160`, the AD Envelope at `903 40 360 200`.
- [ ] **Step 3:** Build `--define DTTRACK_TEST_VIEW=1`, `make_skin.py --into-build`, validate, `host_sim` seeds 1-5 PASS. Ask Dima for the restart, install, restart.
- [ ] **Step 4:** With Dima (dialogs): open VIEW → which knobs do the Q-Links move before touching the screen (bottom row = `RowTopDown` is wrong for section pages → `Row`)? Is the tall strip drawn and does it change with Freq? Is the filter curve visible through the band? Drag the envelope handles: do Attack and Decay follow? Note each answer.
- [ ] **Step 5:** Memory: `VmRSS` of `MPC` and `free` with 0, 1 and 4 DT Tracks loaded, every tab of each visited. Per-instance MB = (4-instance − 1-instance) / 3.
- [ ] **Step 6:** If `BANKS` is unclear, retry with `Row` set for VIEW in `make_skin.py` and recheck. Write step 9 into `docs/feasibility.md` with all five answers. Commit: `spike(dttrack): device check for section pages (banks, tall strips, alpha, envelope drag, memory)`.

### Task 2: LFO3 controls, parameter indices kept

**Files:**
- Modify: `plugins/DTTrack/src/cc_params.h` (append LFO3 to `kDefs`; `kLegacyCount`)
- Modify: `plugins/DTTrack/src/DTTrack.cpp` (control → parameter index mapping)
- Test: `plugins/DTTrack/tests/test_cc.cpp`, `plugins/DTTrack/tests/test_plugin.cpp`

**Interfaces:**
- Produces: in `cc_params.h`: `constexpr int kLegacyCount = 25;` (controls whose parameters sit right after Transpose); LFO3 defs appended to `kDefs` in this order: `{"l3_speed","LFO3 Spd",78,62,HiRes,8192}`, `{"l3_depth","LFO3 Dep",86,63,HiRes,8192}`, `{"l3_dest","LFO3 Dst",28,-1,Dest,0}`, `{"l3_wave","LFO3 Wav",29,-1,Wave,0}`; `kCount` becomes 29.
- Produces: in `DTTrack.cpp`: `enum ParamIndex { ..., kFirstCc = 4, kStatus = kFirstCc + dtb::cc::kLegacyCount /*29*/, kSample /*30*/, kRead /*31*/, kFirstLfo3 /*32..35*/, kFirstFrame = kFirstLfo3 + 4 /*36*/, ... }` and `static int paramOf(int control)` (control < 25 → 4 + control, else → `kFirstLfo3 + control − 25`); `static int controlOf(int param)` (inverse, −1 if not a control). Every place that used `kFirstCc + i` or `index − kFirstCc` goes through these.

- [ ] **Step 1: failing tests.** `test_cc.cpp`: `lfo3_cc_map` — turning control `l3_depth` to 8492 sends CC 86 = 8492>>7 then CC 63 = 8492&127; `inbound(28, 36, ...)` returns the `l3_dest` index with value 10 (Freq); `inbound(29, 3, ...)` sets `l3_wave` to 3. `test_plugin.cpp`: replace `kFirstCc + dtb::cc::kCount` with a fixed `constexpr int kStatusIdx = 29;` (and the `ccParam` lookup helper with one that maps through the same rule as `paramOf`); new `old_indices_kept` — parameter 31 is named "Read", 28 is "LFO2 Wav", 32-35 are "LFO3 Spd", "LFO3 Dep", "LFO3 Dst", "LFO3 Wav"; new `old_state_loads` — a state saved from a plugin whose params 32+ are absent (build the chunk with only ids up to `read`; use the framework's chunk format as `test_plugin.cpp` already does for round trips) loads with Freq/Source intact and LFO3 at defaults, and processing 1 s after it sends nothing.
- [ ] **Step 2:** `plugins/DTTrack/tests/run.sh` → those tests FAIL (compile errors or asserts).
- [ ] **Step 3:** Implement as in Interfaces; LFO3 params added in the constructor after Read.
- [ ] **Step 4:** `run.sh` all pass; build, check_undefined, validate, host_sim seeds 1-5 PASS.
- [ ] **Step 5:** Commit `feat(dttrack): the Digitakt II's third LFO (CC 78/62, 86/63, 28, 29)`.

### Task 3: Frame functions shared by plugin and generator

**Files:**
- Create: `plugins/DTTrack/src/views.h`
- Test: `plugins/DTTrack/tests/test_views.cpp` (add to `run.sh`'s list)

**Interfaces:**
- Produces `namespace dtb::views` with these constants (one per line, `constexpr int kName = N;`, so `make_views.py` can read them with a regex) and functions; all inputs in parameter units, outputs clamped to `[0, count)`:
  - `kFltrFreqSteps = 32, kFltrResoSteps = 4` → `int filterCurveFrame(int freq0_127, int reso0_127)` = `(freq*32/128)*4 + reso*4/128`; count 128 (same as the spike).
  - `kFenvDepthLevels = 9, kFenvDecaySteps = 16` → `int filterEnvFrame(int envDepth0_127 /*64 = 0*/, int fDecay0_127)`: depth level `round((envDepth−64)/64*4)+4` clamped 0..8, then `level*16 + fDecay*16/128`; count 144.
  - `kLfoWaves = 7, kLfoDepthLevels = 9, kLfoSpeedSteps = 3` → `int lfoFrame(int wave0_6, int depth0_16383 /*8192 = 0*/, int speed0_16383 /*8192 = 0*/)`: depth level as above on ±8192; speed step from `|speed−8192|`: < 2731 → 0 (1 period), < 5461 → 1 (2), else 2 (4); frame `(wave*9 + depthLevel)*3 + speedStep`; count 189.
  - If `ALPHA_OK` (Task 1): `kSrcStartSteps = 16, kSrcLengthSteps = 16` → `int srcWindowFrame(int start, int length)` = `(start*16/128)*16 + length*16/128`; count 256. Else: `kSrcLevelSteps = 2` too and `int srcFrame(int start, int length, int level)` with 8 x 8 x 2 = 128 (Start and Length steps become 8).
  - `constexpr int kFrameParams = 6;` and `struct Frames { int src, fltrCurve, fltrEnv, lfo[3]; };` `Frames compute(const int* controls)` (controls indexed as `cc::kDefs`).
- [ ] **Step 1: failing tests** in `test_views.cpp`: `filter_corners` (0,0)→0, (127,127)→127, (64,0)→64; `env_depth_centre` envDepth 64 → depth level 4 for any decay, 0 → level 0, 127 → level 8; `lfo_centre` depth 8192 → level 4, speed 8192 → step 0, speed 0 and 16383 → step 2; `lfo_counts` every frame for every wave × depth corner × speed corner is < 189; `compute_uses_controls` sets Freq in a `kDefs`-indexed array and sees `fltrCurve` change.
- [ ] **Step 2:** run → FAIL. **Step 3:** implement. **Step 4:** run → PASS.
- [ ] **Step 5:** Commit `feat(dttrack): frame functions for the section pages' pictures`.

### Task 4: Hidden frame parameters in the plugin

**Files:**
- Modify: `plugins/DTTrack/src/DTTrack.cpp` (remove all `DTTRACK_TEST_VIEW` code; add the six frame params)
- Test: `plugins/DTTrack/tests/test_plugin.cpp`

**Interfaces:**
- Consumes: `views::compute`, `views::kFrameParams` (Task 3); `paramOf`, `kFirstFrame` (Task 2).
- Produces: parameters 36-41, ids/names `d_src`/"SrcView", `d_fcurve`/"FltView", `d_fenv`/"FEnvView", `d_lfo1`/"Lfo1View", `d_lfo2`/"Lfo2View", `d_lfo3`/"Lfo3View"; max = count − 1 of each; `formatValue` gives `" "` for all six. `make_skin.py` (Task 6) finds them by these names.
- [ ] **Step 1: failing tests** in `test_plugin.cpp`: `freq_moves_picture` — set Freq, process 2 blocks, `g_automate[FltView] == 1`, value == `filterCurveFrame`; turning an unrelated control does not automate FltView; `inbound_cc_moves_picture` — `port->in.push(InCC{74, 100})` changes FltView too; `frames_told_after_budget` — change all 29 controls in one block, then within 3 blocks every frame param whose frame changed was automated once; `pictures_follow_without_channel` — Source = Main, turn Freq: FltView changes, `q.sent()` empty; `frame_text_blank` — `effGetParamDisplay` of each frame param gives `" "`.
- [ ] **Step 2:** FAIL. **Step 3:** compute frames once per block after inbound CCs are applied, tell changed ones within the shared budget (pending flags carried to the next block), `reset()` sets them all to re-tell. **Step 4:** PASS; build, check_undefined, validate, host_sim 1-5 PASS; `build.py --define DTTRACK_TEST_INVERT=1` still builds and `make_skin.py --into-build` still adds Invert (then rebuild the normal build).
- [ ] **Step 5:** Commit `feat(dttrack): hidden frame parameters for the pictures`.

### Task 5: All picture strips

**Files:**
- Modify: `tools/make_views.py` (from spike to full generator)
- Test: `tools/test_make_views.py` (run as `python3 tools/test_make_views.py`)

**Interfaces:**
- Consumes: `views.h` constants (regex `constexpr int (k\w+) = (\d+);`); `ALPHA_OK`, `MAX_STRIP_PX` from feasibility step 9.
- Produces: `make_views.py <out_dir>` writes these files; `make_skin.py` uses the names and the `STRIPS` dict `{file: (width, frame_height, frames)}` the module exports:
  - `view_src_wave.png` (stylised waveform; frames = 16 Level steps, bound to Level directly) and `view_src_window.png` (RGBA window, 256 frames) — or `view_src.png` (128 frames) if not `ALPHA_OK`.
  - `view_fltr_curve.png` (128), `view_fltr_env.png` (144), `view_amp_pan.png` (33, bipolar dot), `view_amp_vol.png` (33, bar), `view_fx_bar.png` (33, one bar, used for all three sends), `view_fx_drive.png` (16 transfer curves), `view_lfo.png` (189, shared by the three LFO pages).
  - Look: background `141415`, grid `2c2c2e`, accent `d31145`, fill 22 % accent, as the spike.
- [ ] **Step 1: failing test** `test_make_views.py`: generate into a temp dir; for each file in `STRIPS`, PNG width/height match `(width, frame_height*frames)`; height ≤ `MAX_STRIP_PX`; frame counts equal the `views.h` products; two runs give identical bytes.
- [ ] **Step 2:** FAIL. **Step 3:** implement (curves as in the spike; envelope: decay curve from a peak set by depth level, inverted for negative; LFO: the DT2's 7 shapes TRI, SIN, SQR, SAW, EXP, RMP, RND (RND as a fixed stepped pattern), amplitude by depth level, 1/2/4 periods). **Step 4:** PASS; look at a few frames (`sips` crop) and fix anything ugly.
- [ ] **Step 5:** Commit `feat(dttrack): picture strips for the section pages`.

### Task 6: Section pages in the skin

**Files:**
- Modify: `plugins/DTTrack/ui.json` (pages MAIN, SRC, FLTR, AMP, FX, LFO1, LFO2, LFO3)
- Modify: `tools/make_skin.py` (per-tab components table; bank direction per tab; drop the spike VIEW code)
- Modify: `plugins/DTTrack/README.md` (Pages section), `plugins/DTTrack/skins/*` (regenerated)

**Interfaces:**
- Consumes: `STRIPS` (Task 5), frame param names (Task 4), `BANKS` (Task 1).
- Produces: section page controls = `["empty"] * 12` + the four knobs (SRC: Tune, Start, Length, Level; FLTR: Freq, Reso, Env Depth, F.Decay; AMP: Attack, Decay, Pan, Amp Vol; FX: Delay, Reverb, Chorus, Drive; LFOn: LFOn Spd, Dep, Dst, Wav); MAIN unchanged. `make_skin.py` has `VIEWS = {tab: [component, ...]}` built from `entry()` (version 2), with bounds inside x 23-1261, y 20-480; AMP gets the AD Envelope (Attack, Decay) — or, if not `ENVELOPE_DRAG_OK` and it misbehaves, Task 3/4 gain an Attack x Decay frame param and this uses its strip; SRC gets a Value `Label` bound to Tune; Q-Link banks: section pages `BANKS`, MAIN `RowTopDown`, focus rectangles per row.
- [ ] **Step 1:** Update `ui.json`; implement `VIEWS`; run `make_skin.py`; build; `validate.py` 0 errors; a small check script (or assert in `make_skin.py`) that every tab in `VIEWS` received its components and every bound `Parameter N` exists in `params.json`.
- [ ] **Step 2:** host_sim seeds 1-5 PASS; `run.sh` all pass; check_undefined.
- [ ] **Step 3:** README: the Pages section lists the eight pages and what each picture shows.
- [ ] **Step 4:** Commit `feat(dttrack): section pages with pictures (SRC, FLTR, AMP, FX, LFO1-3)`.

### Task 7: On the MPC with Dima

**Files:**
- Modify: `docs/feasibility.md` (step 10), Tasker T-1806 (→ review with a comment)

- [ ] **Step 1:** Build the normal build, install, restart (on Dima's yes). Measure memory with 1 and 4 instances as in Task 1.
- [ ] **Step 2:** Dialogs with Dima, one page at a time: the page renders; its picture follows each knob; Q-Links move this page's four knobs; LFO3's four controls change the right parameters on the DT2's screen (Speed, Depth, Dest, Wave of LFO 3).
- [ ] **Step 3:** Recording while turning records only the knob; save and reload sends nothing; MPC CPU unchanged (sample `/proc/<MPC pid>/stat` fields 12-13 after `") "` every second while turning, as in step 8).
- [ ] **Step 4:** Record in feasibility.md step 10; T-1806 to review; commit `docs: feasibility step 10, section pages on the MPC`.
