# DT Track Recording Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Armed DT Track instances write what they play to one WAV file each, 48 kHz from the shared stream, from MPC Play to Stop.

**Architecture:** The audio thread only stores atomics in a per-instance recorder slot and detects transport edges (one CAS per take). A recorder thread (one per process, created with the first instance, idle polls of an atomic every 50 ms, no other work) starts a take, copies the ring into per-file FIFOs every 10 ms, and runs a disk thread for the take that writes 24-bit WAVs. Pure parts (WAV, mounts, mixing, linking, naming) are header-only and unit-tested on the Mac.

**Tech Stack:** C++17, MPC Plugin SDK (VST2), pthreads, POSIX file I/O; skin via `tools/make_skin.py`.

**Spec:** `docs/superpowers/specs/2026-12-03-dttrack-recording-design.md`

## Global Constraints

- Nothing armed (no REC, ALL off): no new work on the audio thread beyond reading two switches; no drive scans; the recorder thread only wakes every 50 ms to read one atomic. *(Spec says "no threads"; a thread is needed because a take must start within ~300 ms of Play and threads cannot be created on the audio thread. Its idle cost is a 50 ms sleep loop.)*
- No added latency: the recorder never changes the read position, `sharedTarget` or the reader.
- Audio thread: atomics only. No locks, allocation, I/O or thread creation.
- Files: `<drive>/DT Track Recordings/<YYYY-MM-DD HH-MM-SS>/<name>.wav`, RIFF WAV, 48000 Hz, 24-bit PCM, stereo; header rewritten every 2 s and at close.
- Display strings ≤ 31 ASCII characters.
- Digitakt not streaming at Play: no take. Digitakt lost during a take: the take ends there, files closed, line says `REC stopped: USB lost`. *(call, simplifies the spec's "write silence")*
- Drive: a switch **INT** (on = internal `/nvme`, off = Auto: the writable `/media/*` mount with the most free space, else internal). Linked across instances. *(call: replaces the spec's 4-way Drive choice; MAIN has no free knob slot, and the MPC's skin has no reliable cycling button. Dima has one external drive.)*
- Desktop builds: internal = `$DTTRACK_REC_DIR` or `/tmp`, no externals.

## Review Focus

- Play pressed within 50 ms of arming, or several Play/Stop in quick succession: each take gets its own folder (seconds in the name; a clash gets ` (2)`), none lost.
- An instance deleted during a take: its file ends there, valid header; the others continue.
- Disk slower than the stream (SSD hiccup): FIFO overflow writes silence for the dropped frames and the line says `REC: gap in take` after the take; the file length still equals the take length.
- No writable drive (SSD pulled, INT off): Auto falls back to internal; if nothing is writable, Play starts no take and the line says `REC: no drive`.
- A pad turned on/off during a take: the file follows with a 5 ms fade, no click.

---

### Task 1: WAV writer

**Files:**
- Create: `plugins/DTTrack/src/wav.h`
- Test: `plugins/DTTrack/tests/test_wav.cpp`; add `test_wav` to `tests/run.sh`

**Interfaces:**
- Produces: `class dtb::WavWriter { bool open(const char* path); bool write(const float* interleavedLR, int frames); bool updateHeader(); bool close(); uint64_t frames() const; }` — 48000 Hz, 2 ch, 24-bit; floats clipped to ±1, scaled by 8388607, rounded.

- [ ] **Step 1: Write the failing test** `test_wav.cpp`: write 1000 frames (L = i/1000, R = -i/1000) plus one frame (2.0, -2.0), close; read the file back: bytes 0-3 `RIFF`, RIFF size = 36 + data, `fmt ` chunk: PCM 1, 2 ch, 48000, byte rate 288000, block align 6, 24 bits; `data` size = 1001 × 6; sample 500 L = round(0.5 × 8388607) as little-endian 24-bit; the clipped frame = 8388607 / -8388607. Also: `updateHeader()` after 10 frames, before close, gives a file whose header already says 10 frames.
- [ ] **Step 2: Run** `plugins/DTTrack/tests/run.sh` → fails to compile (no wav.h).
- [ ] **Step 3: Implement** `wav.h` with `FILE*`, a 64 KB conversion buffer member (no per-call allocation).
- [ ] **Step 4: Run** `run.sh` → `== test_wav` passes, others unchanged.
- [ ] **Step 5: Commit** `feat(dttrack): 24-bit WAV writer for recording`

### Task 2: Drives

**Files:**
- Create: `plugins/DTTrack/src/drives.h`
- Test: `plugins/DTTrack/tests/test_drives.cpp`; add to `run.sh`

**Interfaces:**
- Produces: `struct dtb::rec::Drive { std::string path; std::string name; bool external; uint64_t freeBytes; };`
  `std::vector<Drive> parseMounts(const std::string& procMounts);` — `/nvme` (name `Internal`) when mounted rw; every rw mount point under `/media/` (name = last path component, external). `\040` in mount points decoded to space. Others ignored.
  `int pick(const std::vector<Drive>& d, bool internalOnly);` — index or -1.
  `std::vector<Drive> scanDrives();` — reads `/proc/mounts` on Linux and fills `freeBytes` with `statvfs`; desktop: one internal drive at `$DTTRACK_REC_DIR` or `/tmp`.
  `std::string driveLine(const Drive&)` — `-> B6BF-BDE0 898 GB free` (GB = 1e9, integer).

- [ ] **Step 1: Failing test** with the MPC's real `/proc/mounts` lines (from the spec's measurement: `/nvme` exfat rw, `/synths` exfat ro, `/media/B6BF-BDE0` exfat rw,…noexec, `/data` ext4 rw): parse gives exactly `[/nvme Internal, /media/B6BF-BDE0 external]`; `pick(…, false)` = the external; with two externals (free 10 and 20 GB) the 20 GB one; `pick(…, true)` = `/nvme`; no externals → `/nvme`; empty → -1; `/media/My\040SSD` → name `My SSD`; `driveLine` of 898.7e9 free = `-> B6BF-BDE0 898 GB free`.
- [ ] **Step 2: Run** → fails. **Step 3: Implement.** **Step 4: Run** → passes.
- [ ] **Step 5: Commit** `feat(dttrack): find the MPC's drives for recording`

### Task 3: Take mixer

**Files:**
- Create: `plugins/DTTrack/src/take_mix.h`
- Test: `plugins/DTTrack/tests/test_take_mix.cpp`; add to `run.sh`

**Interfaces:**
- Consumes: `dtb::kRingFrames`, `dtb::kChannels`, `dtb::kNumSources` (bridge.h).
- Produces: `class dtb::rec::TakeMix { void start(uint32_t mask, float gain); void mix(const float* ring, uint64_t from, int frames, uint32_t mask, float targetGain, float* outLR); }` — sums the pairs of `mask` for ring frames `from..from+frames` (ring index `f & (kRingFrames-1)`), each pair's weight moving by 1/240 per frame toward 0/1 when its bit changes (5 ms at 48 kHz); gain smoothed per frame `g += 0.0018f * (target - g)` (the reader's 0.002 at 44.1 kHz rescaled); `start` sets weights and gain at once.

- [ ] **Step 1: Failing test:** ring pair 1 = 0.25, pair 3 = 0.5 (L), negatives on R; mask {1,3}, gain 2 → every frame L = 1.5, R = -1.5; pair 3 turned off mid-block → L goes from 1.5 to 0.5 over exactly 240 frames, monotonic; frames across the ring wrap (from = kRingFrames - 10, 20 frames) read the right indices.
- [ ] **Step 2-4:** run → fail, implement, run → pass.
- [ ] **Step 5: Commit** `feat(dttrack): mix an instance's pairs from the stream for recording`

### Task 4: Shared switches (ALL, INT)

**Files:**
- Create: `plugins/DTTrack/src/shared_switch.h`
- Test: `plugins/DTTrack/tests/test_shared_switch.cpp`; add to `run.sh`

**Interfaces:**
- Produces: `struct dtb::link::SharedWord { std::atomic<uint64_t> word{0}; std::atomic<int> members{0}; void join(); void leave(); }` (serial in the high 32 bits, 0 = none; last `leave()` clears) and
  `class dtb::link::SwitchLink { void markLoaded(); void baseline(int own); Action step(int own, SharedWord& g); void adopted(int readBack); }` with `struct Action { bool publish, adopt; int value; }` — the same rules as `VolumeLink` (loaded or moved or no group value → publish; differs from group → adopt), always linked, exact integer compare.
  `inline SharedWord g_recAll, g_recInternal;`

- [ ] **Step 1: Failing test:** A turns on → publishes 1; B (off) next step adopts 1; B turns off → publishes 0, A adopts 0; a loaded instance publishes its value; last leave clears the group.
- [ ] **Step 2-4:** run → fail, implement, run → pass.
- [ ] **Step 5: Commit** `feat(dttrack): switches linked across instances`

### Task 5: Recorder

**Files:**
- Create: `plugins/DTTrack/src/recorder.h`, `plugins/DTTrack/src/recorder.cpp`
- Test: `plugins/DTTrack/tests/test_recorder.cpp` (fake bridge as in `test_reader.cpp`: own ring, `written`, `state`); add to `run.sh` with `recorder.cpp`

**Interfaces:**
- Consumes: Tasks 1-3; `dtb::ring()`, `dtb::written()`, `dtb::state()`, `dtb::sourceName()`; `dtb::midi::sampleName()` (test stubs it).
- Produces (recorder.h, namespace `dtb::rec`):
  - `struct Slot { std::atomic<int> wants, mask, midiTrack; std::atomic<float> gain; };`
  - `Slot* join(); void leave(Slot*);` — UI thread; first join starts the recorder thread, last leave stops and joins it (ending a running take).
  - `void onBlock(Slot*, bool playing, bool posValid, double pos, int frames);` — audio thread; the slot keeps its own `lastPlaying` and `nextPos` (pos + frames × 48000/44100 of its last valid block). Rising edge, no take running, `posValid`, streaming, any slot wanting → CAS a new take: `startFrame = llround(pos)`, members = slots wanting now. Falling edge during a take → `endFrame = llround(posValid ? pos : nextPos)`.
  - `void setInternal(bool);` — from the INT link.
  - `uint32_t lineSerial(); std::string lineText();` — the REC line (UI thread: mutex inside), serial changes whenever the text changes; texts: `""` (nothing armed), `REC -> B6BF-BDE0 898 GB free`, `REC 1:23 x5 -> B6BF-BDE0`, `Saved 5 files`, `REC: no drive`, `REC: cannot write`, `REC: disk full`, `REC: gap in take`, `REC stopped: USB lost`. All ≤ 31 chars (truncate the drive name).
  - `std::string fileName(uint32_t mask, const char* sample);` — `T01`, `T01+T03`, `Main`, `Delay`, `Reverb`, `Chorus`, `Input`, `T01 Kick` (sample only when the mask is one track), `/` and other non-portable characters replaced by `_`; capped at 60 chars.
- Recorder thread: idle → sleeps 50 ms; when any slot wants: rescans drives every 3 s and updates the line. On a new take: pick the drive, `mkdir -p` the folder (clash → ` (2)`), make one FIFO per member (10 s of stereo float, SPSC), open files (repeated names → ` (2)`), start the disk thread, then every 10 ms copy `[cursor, min(written, endFrame))` through each member's `TakeMix`; if `cursor < written - (kRingFrames - 512)` count a gap and write silence for the lost frames. Take ends at `endFrame`, at USB loss, or when every member left; then the disk thread drains, closes, and the line shows the result for 10 s.

- [ ] **Step 1: Failing tests** (each with `DTTRACK_REC_DIR` set to a fresh temp folder):
  - `take_writes_aligned_files`: two slots (mask T1, mask T2+T3, gain 1), ring pairs filled with `frame index` ramps; onBlock rising edge at pos 1000, advance `written` in 512-frame steps with 10 ms sleeps, falling edge at pos 49000; folder has 2 files, `T01.wav` and `T02+T03.wav`, each exactly 48000 frames, frame k of each = value of stream frame 1000 + k (sum for the second).
  - `nothing_armed_no_take`: rising edge with no slot wanting → no folder created.
  - `member_leaves`: slot 2 leaves at frame 20000 → its file has 19000 frames, slot 1's the full take.
  - `gap`: stop advancing the recorder (pause the copy with a test hook `testHoldCopy(true)`) while `written` runs 20000 frames ahead → file length still equals the take, the gap is zeros, line = `REC: gap in take`.
  - `file_names`: `fileName` cases above.
- [ ] **Step 2:** run → fail. **Step 3:** implement. **Step 4:** run → all pass under ASan/UBSan.
- [ ] **Step 5: Commit** `feat(dttrack): recorder - takes from Play to Stop into WAV files`

### Task 6: Plugin glue

**Files:**
- Modify: `plugins/DTTrack/src/DTTrack.cpp` (params, process, formatValue, ctor/dtor, header comment)
- Modify: `plugins/DTTrack/src/reader.h` — `double lastPos() const; bool lastPosValid() const;` = this block's `st.pos`, valid when the block stepped the timeline while streaming
- Modify: `plugins/DTTrack/tests/test_plugin.cpp`, `tests/run.sh` (link recorder.cpp)

**Interfaces:**
- New parameters appended after `kGlobal` (no saved projects, but keep appending): `kRec` "Rec" (`rec`, bool, off), `kRecAll` "Rec All" (`rec_all`, bool, off), `kRecInt` "Rec Int" (`rec_int`, bool, off), `kRecLine` "Rec Line" (`d_rec`, display 0..1023). All not automatable. Extend the static_assert with their indices (65-68).
- process(): `wants = Rec || (RecAll-link value && mask != 0)`; store mask, gain (`dbToGain`), midi track into the slot; `rec::onBlock(recSlot_, ctx.transport.valid && ctx.transport.playing, reader_.lastPosValid(), reader_.lastPos(), n)` after `reader_.process`; step both SwitchLinks (as GLOBAL, not during the load hold); tell the host `kRecLine` when `rec::lineSerial()` changes (value = serial & 1023).
- formatValue(kRecLine) → `rec::lineText()` (or `" "` when empty).

- [ ] **Step 1: Failing test** in `test_plugin.cpp`: turning Rec All on in plugin A makes plugin B's Rec All read 1 after one block each; Rec Line's text is empty with nothing armed and starts with `REC` once Rec is on (desktop drive = `$DTTRACK_REC_DIR`); with nothing armed, 1000 blocks create no folder.
- [ ] **Step 2-4:** run → fail, implement, run → all tests pass.
- [ ] **Step 5: Commit** `feat(dttrack): REC, ALL and INT switches and the REC line`

### Task 7: Skin

**Files:**
- Modify: `tools/make_skin.py`, `tools/dt_art.py` (captions `REC`, `ALL`, `INT`), regenerate `plugins/DTTrack/skins/`
- Test: `tools/test_skin.py`, `tools/test_art.py`

Layout on MAIN (1280 × 628): REC at (1048, 288), ALL at (1048, 360), INT at (914, 360), all 120 × 60, captioned like READ/GLOBAL (REC's "on" picture red `#d8452e`); the REC line as a value label at `44 370 858 40`, 24 pt, white. In `--into-build` test builds INVERT takes INT's place.

- [ ] **Step 1:** add the components, `needed` names, captions; run `python3 tools/make_skin.py` after a build.
- [ ] **Step 2:** `python3 tools/test_skin.py && python3 tools/test_art.py` → pass (update expectations for the new components).
- [ ] **Step 3: Commit** `feat(dttrack): REC, ALL, INT and the REC line on MAIN`

### Task 8: Build, device test, docs

- [ ] **Step 1:** `python3 deps/mpc-plugin-sdk/tools/build.py plugins/DTTrack && tools/check_undefined.sh` → OK.
- [ ] **Step 2:** host_sim: `deps/mpc-plugin-sdk/.sdk-tools/host_sim plugins/DTTrack/build/native/dt-track.dylib test --wav plugins/DTTrack/build/test.wav` → passes; CPU unchanged vs main (compare the reported numbers).
- [ ] **Step 3:** install on the MPC (`mpc_remote.py 192.168.1.23 add …`), restart only after Dima agrees; Dima arms two instances (T1, T2+T3), plays 8 bars, stops: check the folder on `/media/B6BF-BDE0`, lengths equal, files load in the MPC browser, status file shows no new underruns; CPU per thread with nothing armed equals main's.
- [ ] **Step 4:** README (how to record), `docs/feasibility.md` new step with the measurements; commit `docs: recording`.
