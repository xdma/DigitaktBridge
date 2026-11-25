# DT Track v2: play and shape the Digitakt track from the MPC

## Context

DT Track already plays one Digitakt II track live inside the MPC Live III (Overbridge over USB, about 9.5 ms,
one instance per Digitakt track). Dima wants the instance to do more than pick Source, Volume and Extra: once a
track is chosen and heard, he wants to **play it** from the MPC (pads, keyboard, the MPC sequencer: "all of the
above") and **shape it** with the Q-Links (filter, envelopes, sends, LFO), plus see the track's sample name and
mute it in the Digitakt. On top come the four items agreed earlier: fade-in on resync, Extra 4 ms by default,
connection status on screen, exact alignment between instances.

## What Dima decided (brainstorm 2026-11-24/25)

- Use cases: Digitakt sequencer plays and the MPC twists knobs, the MPC sequences the Digitakt track, and live
  pads on top. All three.
- Knobs: **send on turn, follow the Digitakt's encoders.** A knob sends its CC only when it changes after load
  (Q-Link, screen, MPC automation). Loading a project sends nothing. When Dima turns an encoder on the Digitakt,
  the Digitakt's outgoing CC moves the matching DT Track knob. Reading the full current state is impossible on
  the MPC (Performer read it through Elektron's own Overbridge AU on the Mac; Overwitch has no parameter
  protocol), so the initial knob positions can differ from the Digitakt until touched.
- Extra features picked: **sample name of the track**, **LFO page**, **Mute in the Digitakt**.
- Not picked: measuring/compensating note round-trip latency for the MPC sequencer. Not in this plan.

## Approach

One sensible architecture, the same shape as the audio side: **one process-wide MIDI worker** shared by all
instances (like `bridge.cpp`), owning one ALSA sequencer client "DT Track" connected straight to the Digitakt's
USB MIDI port. Instances push events from the audio thread into a lock-free ring each; the worker sends them and
routes what the Digitakt sends back to the instance playing that channel.

Rejected: one ALSA client per instance (16 clients, 16 connections, each one hot-detected by the MPC app, and
SysEx requests would collide); sending MIDI to the host (the MPC discards plugin MIDI output,
`host-contract.md`); routing through an MPC MIDI track (needs setup by Dima per project; the direct ALSA path
was proven in Third Planet's Harmony Link).

## Facts this rests on (checked)

- `dlopen("libasound.so.2")` from a plugin, own `snd_seq` client, direct connections, 1-6 ms: proven to `f_midi`
  (`~/develop/akai-plugins/docs/harmony-link-device-facts.md`; code in
  `~/develop/third-planet/plugins/ThirdPlanet/src/link_alsa.{h,cpp}`, `link_worker.{h,cpp}`, `link_ring.h`).
  **Not yet proven to the Digitakt's own client** (ALSA card 2): step 3 gates all MIDI work on it.
- An out port without `SND_SEQ_PORT_CAP_SUBS_READ` cannot be subscribed by the MPC app, so nothing echoes into
  the plugin's own track (proven in Third Planet).
- Instruments get MIDI before every block (`ctx.midi`, `ctx.numMidiEvents`, `framework/mpc_plugin.h`).
- Plugin → screen: `notifyHostParameterChanged(i)` from the audio thread, at most 24 per block, the MPC redraws
  (Kolo, Third Planet `mirror()` and display parameters). After a project load the MPC keeps the loaded display
  values about 0.5 s (`kLoadHoldFrames` in Third Planet). Whether Q-Links follow and whether such writes get
  recorded as automation is not yet known (`akai-plugins/docs/HANDOFF-ui.md:81`).
- Live text on screen: a `Label` of type `Value` bound to a display parameter (`ui-reference.md` §6.3); the
  display string is any text up to 31 bytes, returned by the plugin's display-text override, with the value
  as a serial to force a redraw (Third Planet's log lines, `ThirdPlanet.cpp` `logLine`, `sky.h` `kTextMax`). The
  simple `ui.json` has no such widget, so DT Track moves to a hand-written skin (`TUI.json`, `Q-Links.json`),
  starting from what `gen_ui.py` generates today.
- Digitakt II MIDI: CC/NRPN map in `~/develop/Digitakt AI Performer/docs/knowledge/digitakt-2.md` and
  `device/src/main/resources/devices/digitakt2/cc.json` (OS 1.17 manual, `verified: false`; only CC 74 and a
  few others checked on the DT2). Dima's DT2: tracks 1-16 on channels 1-16, FX CH OFF, AUTO OFF. A note on the
  track channel plays it chromatically, 60 = native pitch; one voice per track; note-off only matters with
  AMP HOLD = NOTE. MIDI and Overbridge share the cable fine (tested in Performer).
- SysEx (Elektroid protocol, header `F0 00 20 3C 10 00`, device id 42): `0x17` RAM read gives each track's
  sample slot, `0x23` hash+size gives the path. Works on the DT2 (Performer `dap samples`, codec in
  `device/src/main/kotlin/dap/device/ElektronSysex.kt`). Per-track parsing for 16 tracks and u16 slots is
  unverified. Third Planet saw about 0.1 % split SysEx on `f_midi` (T-1762): retry on a bad reply.

## Calls I made (Dima, check these)

1. MIDI channel = track number (Source Track N → channel N). Main, Delay, Reverb, Chorus and Input send and
   receive no MIDI; their SOUND/LFO knobs do nothing (status line says so).
2. Notes from the MPC track go out unchanged plus a **Transpose** parameter (semitones, default 0), note 60 =
   native pitch. Only notes go out (plus note-offs); CCs, pitch bend and aftertouch arriving on the MPC track
   are ignored in v1, so nothing loops back.
3. Note-offs for every held note on: transport stop, Source change, Transpose change, plugin unload,
   Digitakt disconnect.
4. SOUND page (blocks of four, CC numbers from `cc.json`):
   `FILTER: Freq 74, Reso 75, Env Depth 77, F.Decay 71` · `AMP: Attack 79, Decay 81, Pan 90, Volume 89` ·
   `SRC: Tune 16, Start 20, Length 21, Level 23` · `FX: Delay 84, Reverb 85, Chorus 12, Drive 57`.
   CC 75 and 20/21 depend on the filter type and the machine; they get generic short labels ("Reso", "Start",
   "Length") and a note in the README.
5. LFO page: `LFO1: Speed, Depth, Dest, Wave` · `LFO2: Speed, Depth, Dest, Wave` (Speed and Depth hi-res,
   CC MSB + LSB; Dest as the menu codes checked on the DT2 screen; Wave TRI..RND).
6. MAIN page: Source, Volume, Extra, Transpose, Mute (CC 94), plus two text lines: connection status and the
   track's sample name. Volume stays parameter 0 (the MPC's load-time nudge).
7. Alignment: all instances read at **one shared latency** (the largest Extra requested by any instance), since
   per-instance Extra makes exact alignment impossible. Changing Extra on one instance moves all of them.
8. Source change also gets a short fade-out/fade-in (it currently jumps channels mid-signal).
9. The ALSA wrapper is copied from Third Planet (GPL-3.0-only, Dima's own code) and relicensed
   GPL-3.0-or-later in this repo.

## Steps

### 0. Save the design in the repo; MPC housekeeping question
- Copy this plan to `docs/superpowers/specs/2026-11-25-dttrack-v2-design.md` and commit (the plan file lives
  outside the repo).
- At the first install: offer to remove DT Multi (`mpc_remote.py <ip> remove ...`) only on Dima's yes. App
  restart only on his yes. The probe folder cleanup comes at the end (step 10), since steps 1-3 still use it.

### 1. Audio polish (agreed items 1-2)
- `DTTrack.cpp`: Extra default 4 ms in `floatParam` **and** in both `addProgram` lists (they hard-code 2).
- Fade-in (about 5 ms) after every resync and underrun recovery; fade-out/in on Source change.
- Check in `host_sim` (silent on the Mac, so: load, state round trip, no crash) and in `dthost` on the MPC
  (no clicks at start; the resync counter still works).

### 2. Exact alignment between instances (agreed item 4)
- `bridge.{h,cpp}`: a shared read timeline (`samplePos` is always 0 on the MPC, so no host clock). Preferred
  shape: each instance fixes its offset to the shared timeline once, at sync, and from then on advances by
  frame count with the shared ratio, rather than guessing "same host cycle" from a time window every block (one
  misjudged block = a one-block offset). Shared target = max requested target. Must be safe for instances
  called concurrently from different audio threads.
- Refactor `reader.h` / `DTTrack.cpp` to read from it; keep `StreamReader` working for DT Multi or drop DT Multi
  if Dima removes it.
- Verify: null test in `dthost` (two instances, same Source, one inverted, summed → silence after start-up) as a
  first check only (it calls instances in turn on one thread). **Pass criterion:** the same null test inside the
  MPC app: two DT Track instances on the same Source, one with a debug-build-only Invert switch, summed on the
  MPC master → silence after start-up. Then Main + a track by ear.

### 3. Device spike: MIDI to the Digitakt (gates steps 4-8)
- New probe `probes/dtmidi/` (built by `probes/build.sh`, run over SSH next to the MPC app while DT Track
  streams): find the Digitakt's seq client in `/proc/asound/seq/clients` (match "Digitakt II" first), connect an
  owner-only out port and an in port, then:
  - note 60 on channel 1 and CC 74 sweep on channel 1 (Dima listens);
  - read CCs while Dima turns the filter encoder (ENCODER DEST = INT+EXT, PARAM OUTPUT = CC, OUTPUT CH = TRK CH);
  - does the DT2 echo back CCs it receives (Performer saw no echo on the MK1; DT2 untested)?
  - SysEx ping `0x01`, `0x17`, `0x23` round trip; parse 16 tracks and u16 slots;
  - repeat after the DT Track engine restarts and after a Digitakt replug;
  - check what the MPC app does with the Digitakt's output: does it reach the DT Track's MPC track
    (track input), get recorded, or get forwarded back out?
- Write the results into `docs/feasibility.md` (Step 6). If the direct connection fails, stop and re-plan.

### 4. MIDI worker
- New `plugins/DTTrack/src/alsa_dl.{h,cpp}` (from Third Planet `link_alsa`, `SeqApi` seam kept for tests) and
  `midi.{h,cpp}`: process-wide worker thread started/stopped with the bridge's instance count; owner-only out
  port, in port connected from the Digitakt; reconnect every 2 s when absent; per-instance SPSC rings (audio →
  worker), per-channel inbound slots (worker → audio, atomics); SysEx send/receive with reassembly and retry.
- Unit tests on the Mac with a fake `SeqApi` (`plugins/DTTrack/tests/`, following Third Planet's
  `tests/test_link_worker.cpp` pattern): ordering, reconnect, ring overflow, SysEx reassembly, no audio-thread
  allocation.

### 5. Notes from the MPC
- In `process()`: forward note-on/off from `ctx.midi` to the worker on the track's channel, with Transpose;
  track held notes per instance; note-offs per call 3.
- Verify: pads, keyboard and an MPC sequence play the Digitakt track; no stuck notes on stop / Source change /
  unload.

### 6. SOUND, LFO pages and Mute
- CC parameters per calls 4-6, with stable ids; programs updated for the new parameter list. They are integer
  parameters 0-127 (0-16383 for hi-res LFO Speed/Depth) so baseline and echo comparisons are exact; bipolar
  ones (Pan, Env Depth, Tune, LFO Depth) display 64 (8192) as 0.
- **Send rule:** after construction, state load, program change and `prepare`, take each CC parameter's current
  value as the baseline without sending; send only when a value differs from its baseline, then update it.
  Hi-res LFO: MSB then LSB. Rate-limit per parameter (about 100 Hz) so a fast Q-Link turn does not flood USB.
- Hand-written skin (`TUI.json`, `Q-Links.json`): MAIN, SOUND, LFO; blocks of four.
- Verify every mapped CC on the DT2 by ear/screen (the map is `verified: false`); fix the map where it is wrong
  and note it in `feasibility.md` (and tell Dima, since Performer's `cc.json` would benefit too).

### 7. Follow the Digitakt's encoders
- Inbound CC on the instance's channel → set the matching parameter, set its baseline (so it is not re-sent),
  `notifyHostParameterChanged`, at most 24 notifications per block shared with the display parameters.
- Echo guard: ignore inbound CC for a parameter for about 50 ms after the plugin sent it (as Performer's
  `EchoGuard`), so a late echo cannot pull the knob back mid-turn.
- Device check: screen and Q-Link follow? Does it record automation or mark the project changed? If it does
  harm, fall back to one-way knobs (send only) and say so in the README.

### 8. Status and sample name (agreed item 3 + picked feature)
- Two display parameters (not automatable, never sent as CC) shown as `Label` `Value` lines on MAIN:
  - Status: "Connected" / "Searching" / "No Digitakt" / "USB error" from `dtb::state()`, plus "No MIDI" if the
    MIDI worker has no connection, and "No MIDI for Main" etc. for non-track Sources.
  - Sample: basename of the track's sample path from SysEx `0x17` + `0x23`, refreshed on connect, on Source
    change and every few seconds (the sample can change on the Digitakt).
- Respect the MPC's load hold (resend display values after about 0.5 s).

### 9. Docs and on-device test with Dima
- `plugins/DTTrack/README.md`: new parameters, the required Digitakt MIDI CONFIG settings (INPUT FROM incl. USB,
  RECEIVE NOTES/CC ON, OUTPUT TO = USB, PARAM OUTPUT = CC, ENCODER DEST = INT+EXT, TRIG KEY DEST = INT,
  OUTPUT CH = TRK CH, track N on channel N), known limits (initial knob positions unknown, CC changes last
  until the pattern reloads).
- Build (`build.py` + `tools/check_undefined.sh`), install with `mpc_remote.py ... --drive 1`, restart only on
  Dima's yes, test together.

### 10. Clean up the MPC (ask Dima first)
- Delete `/nvme/DigitaktBridge-probe/` (dtrec, dthost, dtmidi, `.so` copies) once on-device testing is done.

## Verification (end to end)

- Mac: `python3 deps/mpc-plugin-sdk/tools/build.py plugins/DTTrack`, `tools/check_undefined.sh`, `host_sim ... test`,
  the new unit tests.
- MPC, outside the app: `dthost` null test (alignment), `dtmidi` spike results.
- MPC, inside the app with Dima: two instances (Track 1, Track 3) play cleanly with Extra 4; no click at start;
  status line shows "Connected" and the sample names; pads and an MPC sequence play Track 1; SOUND/LFO Q-Links
  change the Digitakt sound; turning the Digitakt's filter encoder moves the DT Track knob; Mute mutes the track
  in the Digitakt; project save/reload sends no CCs; unplug/replug recovers audio and MIDI; status file shows
  0 underruns over a minute of steady play.

## Not in this plan (possible later tasks)

- Reading the Digitakt's full parameter state: needs reverse engineering of the Overbridge parameter protocol
  (USB interface 3). Separate research project, only if Dima asks.
- Note round-trip latency measurement / compensation for the MPC sequencer (declined for now).

## Implementation notes (night of 2026-11-25, Mac only)

- Alignment (step 2): the shared timeline (`timeline.h`) numbers its entries, one per host cycle. A reader that
  used the newest entry last block starts a new cycle; one that sees exactly one new entry copies it. Time since
  the newest entry decides only on join or after missed blocks (under 0.85 block = the same cycle); that guess is
  wrong for a reader joining while it runs earlier in the cycle than the existing ones (one block behind).
  The status file logs VstTimeInfo nanoSeconds per instance, to learn whether the MPC offers a real cycle id.
- A change of the shared latency over 1 ms jumps the timeline (crossfaded) instead of steering.
- The controls' 0.5 s quiet time applies after load/reset only, not after a Source change.
- The skin is hand-made by `tools/make_skin.py` (gen_ui.py output plus two Label lines).
- Device checks still to do: `docs/MORNING-2026-11-25.md`.
