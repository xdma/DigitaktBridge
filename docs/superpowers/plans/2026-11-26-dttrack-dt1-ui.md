# DT Track: screen follows the Digitakt, no MUTE — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Remove MUTE, and make DT Track's skin hide the controls a first Digitakt lacks (text where hiding is impossible).

**Architecture:** A new hidden int parameter "Model" (0 = Digitakt II/unknown, 1 = Digitakt 1), written by the plugin from `dtb::device()`; the generated skin hides/shows entries with `additionalInvalidatingHandles: ["IndexedEnabling/<i>/2/Parameter <Model>"]`.

**Tech Stack:** C++17 (MPC Plugin SDK), Python skin generator `tools/make_skin.py`, Mac tests `plugins/DTTrack/tests/run.sh`, `tools/test_skin.py`.

**Spec:** `docs/superpowers/specs/2026-11-26-dttrack-dt1-ui-design.md`

## Global Constraints

- No backward compatibility: parameters may be removed, indices may shift (no saved projects exist).
- Display strings ≤ 31 ASCII characters.
- Note text: "Not supported on Digitakt 1" (device name from `dtb::deviceName`); sample line "T9: unsupported on Digitakt 1" (T9..T16).
- Hidden on a DT1: MAIN pads 9-16, DELAY/REVERB/CHORUS buses, FX Chorus knob, LFO3's four knobs. Delay/Reverb send knobs stay.
- After any parameter change: rebuild, `python3 tools/make_skin.py`, `tools/test_skin.py`, `tools/test_art.py`, `tools/check_undefined.sh`.

## Review Focus

- Device not known yet (kNoDevice): Model must read 0 (full DT2 layout), never flip-flop.
- Model changes while the instance runs (DT1 found after load): the host must be notified once, inside the notification budget.
- A source pad 9-16 turned on before a DT1 is detected stays on but hidden: the status line must still say "Track 9: not on Digitakt 1" (existing message) — test kept.
- MIDI = Track 9..16 on a DT1: no notes/CCs out, sample line says why.
- Program-mode Q-Links must not point at a removed index (no Q-Link on Model).

---

### Task 1: Remove MUTE

**Files:**
- Modify: `plugins/DTTrack/src/cc_params.h` (drop the `mute` def; `kLegacyCount` 25 → 24; drop `Kind::Switch` if unused)
- Modify: `plugins/DTTrack/src/DTTrack.cpp` (static_asserts: `kStatus == 28 && kRead == 30 && kFirstLfo3 == 31`, `kFirstFrame == 35 && kFirstSrc == 41 && kMidi == 62`; comments)
- Modify: `tools/make_skin.py` (no MUTE switch; READ at `PAD_Y`; drop "Mute" from `needed`)
- Modify: `tools/test_skin.py:111-112` (MAIN binds 21 pads + Read)
- Modify: `plugins/DTTrack/tests/test_cc.cpp`, `test_plugin.cpp` (indices: `kLegacyCc = 24`, `kSrc = 41`, `kMidiIdx = 62`; mute tests become "no mute")
- Modify: `plugins/DTTrack/README.md` (MUTE row and mentions gone)

- [ ] **Step 1: Failing tests** — `test_cc.cpp`: `check(index("mute") < 0, "no_mute: no Mute control")`, `check(s.inbound(94, 127, v, value) == -1, "no_mute: CC 94 from the Digitakt is ignored")` (replace the "Mute on sends 127" check). `test_plugin.cpp`: `check(paramName(p.e, i) != "Mute"` for every i, "no_mute: no Mute parameter")`.
- [ ] **Step 2: Run** `plugins/DTTrack/tests/run.sh` — expect FAIL on the new checks.
- [ ] **Step 3: Implement** the edits listed under Files.
- [ ] **Step 4: Build, regenerate skin, run** build.py, `make_skin.py`, `run.sh`, `test_skin.py`, `test_art.py`, `check_undefined.sh` — all pass.
- [ ] **Step 5: Commit** `refactor(dttrack): remove MUTE`.

### Task 2: Model parameter and DT1 texts in the plugin

**Files:**
- Modify: `plugins/DTTrack/src/DTTrack.cpp` (new `kModel` right after `kMidi`, = 63; `static_assert(kModel == 63)`)
- Modify: `plugins/DTTrack/src/status_text.h` (`sampleLine` text)
- Test: `plugins/DTTrack/tests/test_plugin.cpp`, `test_status.cpp`

**Interfaces:**
- Produces: parameter named `"Model"` (id `"model"`), `intParam(0..1)`, not automatable, index 63. Value 1 iff `dtb::device() == dtb::kDigitakt1`. `formatValue(kModel)` → `"Not supported on " + deviceName(device())` ("Not supported on Digitakt 1"). Task 3 binds to it by name.

- [ ] **Step 1: Failing tests** — `test_plugin.cpp`: with `testSetDevice(kDigitakt1)` and `p.process(2)`: `getParameter(kModelIdx) == 1.0f`, `g_automate[kModelIdx] >= 1`, display text `"Not supported on Digitakt 1"`; with `testSetDevice(kDigitakt2)` and `process(2)`: value `0`; `effCanBeAutomated(kModelIdx) == 0`. `test_status.cpp`: `sampleLine(10, bit(1), -1, nullptr, kDigitakt1) == "T9: unsupported on Digitakt 1"`, `sampleLine(17, 0, -1, nullptr, kDigitakt1) == "T16: unsupported on Digitakt 1"`, both `fits`.
- [ ] **Step 2: Run** `run.sh` — FAIL.
- [ ] **Step 3: Implement** — in `process()`, compute `model = dev == kDigitakt1`; when it differs from `getInt(kModel)` (or after `displayHold_` expiry, like the text lines), `set(kModel, model)` + `notifyHostParameterChanged(kModel)` within `kMaxNotifications`. `kNoDevice` → 0. `sampleLine`: `"T" + n + ": unsupported on " + deviceName(dev)`.
- [ ] **Step 4: Run** `run.sh` — PASS.
- [ ] **Step 5: Commit** `feat(dttrack): Model parameter tells the skin which Digitakt is connected`.

### Task 3: Skin hides by Model

**Files:**
- Modify: `tools/make_skin.py` (`bounds()` gains `hide_when=None` → version 2 with `additionalInvalidatingHandles`; Model needed in `needed`)
- Modify: `tools/test_skin.py`
- Regenerate: `plugins/DTTrack/skins/`

**Interfaces:**
- Consumes: parameter `"Model"` (Task 2), 2 steps.
- Handles: shown only on DT2 → `"IndexedEnabling/0/2/Parameter <Model>"`; shown only on DT1 → `"IndexedEnabling/1/2/Parameter <Model>"`.

- [ ] **Step 1: Failing tests** in `test_skin.py`: pads 9-16 and buses DELAY/REVERB/CHORUS carry the DT2-only handle (pads 1-8, MAIN, INPUT, READ do not); on FX the Chorus slot has it, Delay/Reverb/Drive do not; on LFO3 all four slots have it; LFO3 has a Value label bound to Model with the DT1-only handle; no Q-Link (screen or program) bound to Model; every v2 bounds has key order `version, acceptsHWFocus, showWhenDataModelInvalid, whenVisible, boundsType, bounds, additionalInvalidatingHandles`.
- [ ] **Step 2: Run** `python3 tools/test_skin.py` — FAIL.
- [ ] **Step 3: Implement** in `make_skin.py`; the LFO3 note label: `value_label("Note", index["Model"], "<centred, about 1000 wide, y≈480>", 30.0, "ffffffff")` with the DT1-only handle.
- [ ] **Step 4: Regenerate and test** — `make_skin.py`, `test_skin.py`, `test_art.py`, build.py, `check_undefined.sh`: pass.
- [ ] **Step 5: Commit** `feat(dttrack): skin hides what a first Digitakt lacks`.

### Task 4: On the MPC with the DT1, docs

**Files:**
- Modify: `docs/feasibility.md` (step 12: MUTE gone, visibility findings), `plugins/DTTrack/README.md` (First Digitakt section: hidden vs "not supported")

- [ ] **Step 1: Install** — `mpc_remote.py 192.168.1.23 update plugins/DTTrack --drive 1 --yes --no-color`; md5 of installed `.so` = local build.
- [ ] **Step 2: Live check** — Dima removes and re-adds DT Track on its track (skin reload; no app restart unless needed). Expected on the DT1: MAIN shows pads 1-8, MAIN, INPUT, READ only; FX without Chorus; LFO3 page shows "Not supported on Digitakt 1". Ask him via AskUserQuestion; if elements stay visible until a plugin reload, note it.
- [ ] **Step 3: Docs** — record results; README's First Digitakt section says what is hidden and what reads "not supported".
- [ ] **Step 4: Commit** `docs(dttrack): screen follows the Digitakt`.
