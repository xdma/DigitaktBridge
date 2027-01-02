# Feasibility: Digitakt II audio into MPC plugins over USB

## Step 1: Digitakt II in Overbridge mode on the MPC host port (2026-11-24)

Setup: Digitakt II, USB CONFIG = Overbridge, on the MPC Live III's rear USB-A port. MPC OS 3.10.1, connected to the Mac
over USB-C. Probed read-only over SSH (developer mode) at 192.168.1.27.

### Facts

- Kernel: `Linux 6.18.44-imb-...-rt6`, PREEMPT_RT, aarch64, 8 cores.
- The MPC app (`/usr/bin/MPC`, thread "MPC 3 Main") **runs as root**. A plugin runs inside that process, so it has
  root too.
- Digitakt II enumerates as `1935:0b2b` "Elektron Digitakt II", high speed (480 Mbit/s), at `5-1.1`. It sits behind
  the MPC's internal VIA USB2.0 hub, together with a 2.4G wireless dongle.
- Device node `/dev/bus/usb/005/005` exists (`crw-rw-r-- root`). usbfs works; `usbfs_memory_mb` = 16.
- `libusb-1.0.so.0` (0.4.0 soname) is in `/lib` and `/usr/lib`. It can be `dlopen`ed like `libasound` was in
  LinkSpike, or bundled.
- One configuration, 6 interfaces (decoded from `probes/dt2-descriptors.bin`):

| IF | Alt | Endpoint | Meaning (assumed) | Kernel driver |
| --- | --- | --- | --- | --- |
| 0 | 0 | none | vendor | **none** |
| 1 | 1/2/3 | 0x83 IN interrupt, maxp 32/88/**1012**, every microframe | audio device → host | **none** |
| 2 | 1/2/3 | 0x03 OUT interrupt, maxp 32/88/**256**, every microframe | audio host → device | **none** |
| 3 | 0 | 0x02 OUT bulk 512, 0x82 IN interrupt 64 | control / parameters | **none** |
| 4 | 0 | none | USB Audio control (class 01/01) | snd-usb-audio |
| 5 | 0 | 0x01 OUT bulk, 0x81 IN bulk | USB MIDI (class 01/03) | snd-usb-audio |

- ALSA card 2 "Elektron Digitakt II" is MIDI only (no PCM streams). So in Overbridge mode the kernel exposes no audio.
  The MPC itself cannot see the Digitakt's audio.

### What it means

Every blocker named before the probe is clear:

1. **Access:** root plus usbfs plus libusb on the system. A plugin can open the device.
2. **No conflict with the kernel:** the Overbridge interfaces 0–3 are unbound. MIDI (4–5) stays with snd-usb-audio, so
   the MPC can keep the Digitakt's MIDI over USB (but see step 3: the stock engine briefly drops it at start).
3. **Bandwidth:** IN 1012 bytes per 125 µs microframe is about 8 MB/s, far above 16 channels × 48 kHz × 4 bytes
   (3 MB/s). High speed is enough.

Not yet known, needs step 3 (a test program that streams):

- Whether claiming interfaces 1–3 and starting the Overbridge stream works from a process while the MPC app runs.
- The block format on the wire for Digitakt II (channel count and order). Overwitch's device table has it.
- CPU cost of the transfer thread plus resampling 48 → 44.1 kHz on the A55.
- Real latency.
- Whether the 2.4G dongle on the same internal hub matters (probably not).

## Step 2: Digitakt II in USB Audio/MIDI (class-compliant) mode (2026-11-24)

Purpose: check whether the class-compliant mode already gives per-track channels. If it did, the plugin could read
them through ALSA (`libasound`, proven in LinkSpike) with no Overbridge protocol at all.

Result: **no, stereo only.**

- The product ID changes to `1935:102b`. All 5 interfaces are standard USB Audio/MIDI and bound by snd-usb-audio
  (raw descriptors: `probes/dt2-descriptors-usbaudio.bin`).
- ALSA card 2 has one capture stream of **2 channels** (FL FR), S32_LE, 48000 Hz only, and 2 playback channels.
- The stream is `Stop`: the MPC app does not open the Digitakt's PCM. It runs only its own card.

Side fact: the MPC's own audio card (card 0) runs at **44100 Hz** fixed: 30 playback and 26 capture channels,
S32_LE, 125 µs packets. So the 48 → 44.1 kHz conversion is needed, as expected.

**Conclusion: per-track audio exists only in Overbridge mode. The plugin has to speak the Overbridge protocol.**

## Licence decision (2026-11-24)

Overwitch (the open Linux implementation of the Overbridge protocol) is GPL-3.0. Decision by Dima: use Overwitch's
code for now and accept GPL-3.0 for this plugin; the project may be open source anyway. If plans change, the engine
gets replaced with our own, written with what we learn from this one.

## Step 3: streaming from Digitakt II next to the running MPC app (2026-11-24)

Probe: `probes/dtrec/dtrec.c`, a stand-alone aarch64 program built from Overwitch's `engine.c` (MIT) with a
hard-coded Digitakt II description (`dt2_desc.h`, generated from Overwitch's `res/devices.json`). Small shims in
`shim/` replace Overwitch's glib-based `utils.h` and libsamplerate; the device's own `libusb-1.0.so.0` is used.
Run from `/nvme/DigitaktBridge-probe/` over SSH while the MPC app was running and Dima's Digitakt pattern played
tracks 1–8. Analysis: `probes/analyze_rec.py`.

Build: `probes/build.sh` (also builds `dthost`).

(`build/sysroot/libusb-1.0.so` is a copy of the device's `/usr/lib/libusb-1.0.so.0.4.0`, used only for linking;
`probes/build.sh` fetches it from the MPC on first use.)

### Results

- **It works.** The engine opens the device, claims the Overbridge interfaces and streams from inside a process
  next to the MPC app. The device reports "Digitakt II", firmware string "0082 1.17".
- **42 output channels** at 48 kHz: Main L/R, Track 1–16 L/R, Delay, Reverb, Chorus L/R, Input L/R. Tracks 1–6
  arrive as 32-bit, tracks 7–16 and the rest as 24-bit (USB frame 140 bytes).
- **Separate tracks are real.** Tracks 1–8 carry signal and 9–16 are silent, matching the pattern. The highest
  correlation between any two active tracks is 0.047. The Delay and Reverb returns come as their own pairs. Main is
  not the plain sum of the other channels (residual rms 0.058 against 0.116), most likely because of the master
  section.
- **Stream rate** measured against the MPC's monotonic clock: 48000.5 Hz over 8 s (48002.7 Hz over 3 s). So the
  Digitakt's clock is very close to nominal, and the drift to the MPC's 44.1 kHz clock has to be tracked anyway.
- **No dropouts seen in 8 s.** The only all-zero stretch is the first 141 frames (stream warm-up). This rests on
  the measured rate and that zero-run check only; the engine's USB error counters printed garbage in this setup
  (not investigated). It is not a stability result.
- **Deliveries:** 168 frames each (24 blocks × 7 frames = 3.5 ms), every time. Overwitch allows 6–24 blocks, so
  0.9 ms deliveries are possible if latency needs it.
- **CPU:** the whole probe used 9.2–9.4 % of one A55 core (USB thread, sample conversion of all 42 channels,
  copying). Resampling 48 → 44.1 kHz is **not** included (stubbed) and may cost more than the transport.
- **USB MIDI blips at start, then stays.** `ow_engine_init_v2` detaches the kernel driver from interfaces 4–5 and
  calls `libusb_set_configuration`; the kernel then re-probes the MIDI interface (dmesg: "falling back to MIDI 1.0"
  at each start). Polled every second during a 6 s run: interface 5 stays bound to snd-usb-audio and ALSA card 2
  stays present; the ALSA sequencer client list changes once at start. So the Digitakt's MIDI port disappears and
  comes back when the engine starts. In a plugin that would happen on every engine start. Likely fix (untested):
  skip the detach and `set_configuration`, since configuration 1 is already active. MIDI traffic during the stream
  is not yet tested.
- Probe bug found and fixed: `ow_engine_destroy` frees `engine->device`, so the device must be heap-allocated.

### Not yet known

- Whether the MPC's own audio glitched during the run (ask Dima).
- End-to-end latency inside a plugin (needs the plugin: USB → ring buffer → resampler → MPC block).
- Behaviour inside the MPC process itself: one engine shared by several plugin instances, start/stop when
  instances are added and removed, project load, Digitakt unplugged mid-stream.

### Verdict

Feasible. Device access, protocol, per-track data and bandwidth are answered on the real hardware. CPU is answered
for the transport only. What remains is plugin engineering: resampling and its cost, keeping MIDI up at engine start,
long-run stability, and life inside the MPC process.

Device housekeeping: `/nvme/DigitaktBridge-probe/dtrec` (the probe binary) stays on the MPC for further runs; the
WAV and logs were deleted. Core dumps are disabled on the device (`/data/coredumps.enabled` absent), so the three
early crashes left nothing behind.

## Step 4: the DT Track prototype plugin (2026-11-24)

`plugins/DTTrack/`: an SDK instrument plugin. One instance per MPC plugin track; parameter Source picks the
Overbridge pair (Main, Track 1–16, Delay, Reverb, Chorus, Input), plus Volume and Extra (safety latency, ms).

Design:
- `bridge.cpp`: one process-wide connection. The first instance starts a manager thread that finds the
  Digitakt II, starts Overwitch's engine (ported to C++ by `tools/port_engine.py`) and reconnects when it
  disappears; the last instance stops it. The engine thread writes all 42 channels into one 16384-frame ring
  and feeds a delay-locked loop that models the write position over time. Status every second in
  `/tmp/dttrack-status.txt` on the MPC.
- `usb_dl.cpp`: the MPC's own `libusb-1.0.so.0` loaded with `dlopen` (the SDK build links only libc).
- `DTTrack.cpp`: each instance steers its read position to "model now − target", resamples its pair
  48 → 44.1 kHz with 4-point Hermite, ratio = model rate / 44100 with a slow correction.
- MIDI kept: the port skips `libusb_set_configuration` and the kernel-driver detach when configuration 1 is
  already active. Verified: no "falling back to MIDI 1.0" re-probe when the plugin starts.
- Build check: `tools/check_undefined.sh` (build.py does not catch undefined symbols; the first build had
  one from C `inline` functions).

### Incident: USB blocks too small crash the Digitakt's USB audio

With 8 (and 6) blocks per transfer, every host→device transfer timed out (~96/s,
`LIBUSB_TRANSFER_TIMED_OUT`) and the Digitakt sent only silence, to any program, until it was power-cycled.
Re-plugging the cable did not help. Overwitch's README warns about exactly this. Blocks are fixed at 24 now
(`bridge.h`), with a comment. After the power cycle: zero timeouts, sound back.

### Results

Outside the MPC app (`probes/dthost/dthost.cpp`, a real-time VST2 host run on the MPC, 256-frame blocks):
3 instances, 2 × 15 s: process() 0.05 ms for all three per 5.8 ms block, no gaps after the first 0.33 s
(start-up), no clicks on Track 1.

Inside the MPC app (Dima: Track 1 on one plugin track, Track 3 on another with MPC delay and reverb on a
send), MPC block size 128:
- Plays; the MPC did not crash. Two instances, about 6 minutes at the time of reading.
- Underruns: 11 and 9 in the first minutes (likely while Dima added plugins and effects), **0 during a
  60 s watch of steady play**.
- Engine thread: about 8 % of one core (31.7 s CPU over about 6.5 min). The plugin's own process() is
  negligible (measured in dthost).
- Latency target 451 stream frames (9.4 ms: 168 USB + 139 block + 48 + Extra 2 ms) plus the MPC's own
  output buffering. The lowest lag seen at a status read was 133 frames after a block, so the margin to an
  underrun is about 2.5–3 ms of USB jitter.
- `ctx.transport.samplePos` is always 0 on the MPC, so it cannot be used to align instances.

### Known limits of the prototype

- Instances are aligned only to within their call-order spread (each steers on its own); fine for separate
  tracks, not proven for summing correlated sources.
- Start-up: 1–3 resyncs and about 0.3 s of silence while the model settles.
- The margin is tight; a larger default Extra (4–5 ms) or an adaptive target would remove the rare underruns.
- Not tested: unplugging the Digitakt while the MPC plays, project save/reload, more than 3 instances, MIDI
  traffic over the same cable during streaming.

## Step 5: one plugin with several output pairs (DT Multi probe, 2026-11-24)

Probe: `plugins/DTMulti/` (shares the DT Track sources by symlink; one `StreamReader` from `reader.h` reads
both pairs, so they are sample-aligned). Outputs 1-2 = Source A, 3-4 = Source B; `numOutputs` 4.

- The MPC loads it and passes 4 output buffers (the plugin writes outputs 3-4 and does not crash). Outputs 1-2
  are heard.
- **Outputs 3-4 cannot be reached in MPC OS 3.10.1 on the Live III.** Checked on the device's screen: the
  plugin track has one mixer strip with AUDIO OUT "Out 1,2"; Track Settings has no audio routing; Mixer Config
  has nothing about plugin outputs; an Audio track's AUDIO IN lists only the physical and USB inputs; Add Track
  offers Audio, Drum, Plugin, Keygroup, MIDI, CV, with no submix or return type. The SDK's "routable as stereo
  pairs" (host-contract.md, dsp-cookbook.md §10) is not reflected in this OS's user interface.
- Decision: keep one DT Track instance per Digitakt track. The per-instance cost is small (about 0.3 % of one
  core each), so 16 instances stay cheap.
- Do not load DT Track and DT Multi together: each has its own USB connection and only one can own the
  Digitakt. Each writes its own status file (`/tmp/dttrack-status.txt`, `/tmp/dtmulti-status.txt`).

## Step 6: MIDI to the Digitakt II from the MPC, `dtmidi` probe (2026-11-25)

Probe: `probes/dtmidi/` (the plugin's `alsa_dl` and `elektron_sysex` code), run over SSH next to the running MPC
app and the old DT Track. Digitakt II OS 1.17, MIDI CONFIG as in `plugins/DTTrack/README.md`.

- The Digitakt II is ALSA sequencer client 24 ("Elektron Digitakt II", port 0). The MPC app (client 129) is
  subscribed to it in both directions; a second client can still connect and send and receive.
- Notes and CCs reach the Digitakt (heard on track 1: note 60, CC 74 sweep), while DT Track streams audio.
- Encoders come out as CCs on the track's channel: track 1's filter encoder sent CC 74 on channel 1, one
  message per ~33 ms while turning, repeats of the same value included.
- **The Digitakt does not echo CCs it receives.** 30 CC 74 sent while nobody touched it: 0 came back, also to an
  independent listener. (A first run counted 74 "echoes": that was Dima turning the encoder.) DT Track's 50 ms
  echo guard stays as a safety net.
- SysEx: ping 10.7 ms, device id 42, OS 1.17; the RAM read of 16 tracks' sample slots is 11426 bytes and takes
  257 ms; all 16 sample names read.
- Reconnect: unplugging the Digitakt removes client 24; `dtmidi soak` reconnected on its own when it came back
  (~9 s later, client 24 again), 0 failed SysEx rounds otherwise. Removing and re-adding DT Track did not
  disturb the MIDI client. The old DT Track's audio came back after the replug (52 underruns during the gap,
  none after).
- **SysEx reads load the Digitakt visibly**: with a 16-track RAM read every 2 s (`soak`), the Digitakt's LEDs
  lagged behind its sound about once per bar; the audio itself was fine. It stopped when the probe stopped.
  DT Track v2 polled the same read every 5 s; now it reads only on connect, on a Source change and on its
  Read button (Dima's choice).
- Not checked yet: whether the MPC records or passes on the Digitakt's encoder CCs on the DT Track MPC track.

## Step 7: DT Track v2 on the MPC (2026-11-25)

Built from `feat/dttrack-v2` (with the fixes below), installed with `mpc_remote.py add`, DT Multi removed.

- **Skin**: the first install showed an empty grey screen (audio fine). The two text-line labels that
  `make_skin.py` inserts were version 1 component entries; the MPC needs version 2. Fixed; tabs and both lines
  show.
- **Q-Link banks**: gen_ui banks by columns, so on the Live III's four knobs one bank held Freq, Attack, Tune,
  Delay. `make_skin.py` now sets `RowTopDown` banks with row focus rectangles: each bank is one Digitakt section
  (filter, amp, source, FX; LFO 1, LFO 2; on MAIN Source/Volume/Extra/Transpose, then Mute/Read). Checked.
- Audio: start without a click, Source changes crossfade cleanly. Steady play: 3 underruns and 1 resync at
  start-up, none over the next 70 s (Extra 4 ms; `lag` 250-400 frames against `target` 547).
- Notes: pads play Digitakt track 1, Transpose shifts them, an MPC sequence plays it, STOP with a held pad leaves
  no stuck note.
- CC map: all 16 SOUND controls, the 8 LFO controls and Mute change the right parameter on the DT2 (OS 1.17).
  The DT2 has a third LFO that DT Track does not offer yet (T-1806).
- Knobs follow the Digitakt's encoders, and while the MPC records, that movement is **recorded as automation**
  on the DT Track MPC track (played back, the plugin sends it to the Digitakt again). Kept for now; Dima will
  try it in use.
- Project save and reload sends nothing: the Digitakt's sound stayed as it was.
- Unplug and replug the Digitakt while playing: status goes to searching and back to Connected with the sample
  name; audio, pads and knobs all come back.
- Sample names: all 16 read on connect; reads now only on connect, Source change and the Read button.
- Not done yet: the null test of instance alignment (two instances, Invert, both orders of adding) and whether
  `host_nanos` is one value per host cycle across instances.

## Step 8: pictures on the plugin screen, spike (2026-11-25)

Question: can DT Track show small Digitakt-like pictures (filter curve, envelope) that change while a knob turns,
cheaply? The plugin cannot draw on the MPC; only the skin (TUI.json) can. Spike build:
`build.py plugins/DTTrack --define DTTRACK_TEST_VIEW=1 && python3 tools/make_skin.py --into-build` adds a VIEW
tab with Freq, Reso, Attack, Decay knobs and, under them:

- a **film strip** `view_filter.png` (`tools/make_views.py`, pure Python): the filter's response curve, 128
  frames of 400 x 120 (32 Freq x 4 Reso steps), one vertical PNG of 400 x 15360, 327 KB. Bound to a hidden
  display parameter "View" that the plugin computes from Freq and Reso and tells the MPC on change;
- the MPC's native **Envelope** widget, type `AD`, bound straight to the Attack and Decay parameters.

Results on the Live III:
- Both render. Both follow the knobs smoothly while turning.
- Memory: the MPC process grew by 2.7 MB with DT Track loaded and VIEW open (387.8 → 390.6 MB RSS); the
  decoded strip (~25 MB) does not show in the process. 5.5 GB of 8 GB available.
- CPU: the MPC app stayed at ~52 % of one core (of 8) whether the knobs were turned or not.
- Automation: recording while turning Freq records only Freq. The hidden View parameter (and Status, Sample)
  is not recorded.
- `host_sim`: a computed display parameter must not show its number as text (state round-trip compares the
  text); View shows " ".
- Not tried: dragging the envelope's handles on the touch screen, film strips taller than 15360 px.

## Step 9: device check for section pages (2026-11-25)

Spike build again (`DTTRACK_TEST_VIEW`), VIEW tab now laid out like a section page: rows 0-2 `"empty"`,
Freq, Reso, Attack, Decay in the bottom row; pictures above them. Answers for the design's open questions:

- **Q-Link banks (`BANKS`)**: with `RowTopDown` and the top three rows empty, Q-Link 1 moves Freq without
  touching the screen: the MPC opens the bank that has controls. `RowTopDown` stays for every page.
- **Tall strips (`MAX_STRIP_PX`)**: a 400 x 20480 px strip (128 frames of 160 px) renders and follows its
  parameter. 20480 px is fine; the 16384 px limit is lifted to at least 20480.
- **Alpha (`ALPHA_OK`)**: an RGBA PNG (50 % white band) over the filter strip shows the curve through the band.
  Layered pictures work.
- **Envelope dragging (`ENVELOPE_DRAG_OK`)**: dragging the AD Envelope's handles on the touch screen moves
  Attack and Decay normally.
- **Memory**: MPC RSS 392.7 MB with no DT Track, 393.4 MB with one (VIEW open), 393.4 MB with four (every tab
  of each visited). Pictures cost nothing per instance; they appear to be loaded once.

## Step 10: section pages with pictures on the MPC (2026-11-25)

Normal build of `feat/dttrack-views`: pages MAIN, SRC, FLTR, AMP, FX, LFO1, LFO2, LFO3; LFO3 added.

- All 8 tabs show and are reachable (tabs 7 and 8 too); on every section page the four Q-Links turn that
  page's knobs and the picture follows them.
- LFO3's Speed, Depth, Destination and Wave change LFO 3 on the DT2's screen: the CCs (78/62, 86/63, 28, 29)
  are right.
- Frame choice: LFO Depth exactly 0 draws a flat line, one click either way a small wave; every Wave at full
  depth has its shape; Freq and Reso at maximum put the resonance hump at the right edge.
- Recording while turning Freq and Reso on FLTR records only Freq and Reso; no hidden frame parameter.
- Save and reload: the Digitakt's sound does not change (nothing sent), the pictures show the project's values.
- CPU: the MPC app stayed flat (~37 % of one core in that state) whether knobs were turned or not.
- **Memory: the pictures live in shared memory, not in the MPC process** (VmRSS barely moves). They are decoded
  once for all instances: with the first version (211 MB of strips, about 3 bytes a pixel) `Shmem` grew by
  214 MB with one instance and by 0 more with four. Dima chose smaller pictures: now 119 MB of strips,
  `Shmem` +124 MB, `MemAvailable` −107 MB. `tools/test_make_views.py` keeps the total under 125 MB.

## Step 11: new look and source sets on the MPC (2026-11-25)

Branch `max/dttrack-redesign-a3c364`: the pictures are gone, DT Track has its own knobs and abstract page
backgrounds, and each instance plays any set of Overbridge pairs, summed (design:
`docs/superpowers/specs/2026-11-25-dttrack-redesign-design.md`).

Skin facts found with a throwaway spike (`spike/dttrack-redesign`), MPC OS 3.10.1 on the Live III:
- An `Image` (`Regular`) is drawn at its native size, not scaled to its bounds (the UI reference says scaled):
  backgrounds are 1280 x 628.
- A `Label` of type `Text` is not drawn at all (top level, handle `Data` or `Invalid`). `Name` and `Value` labels
  are. Fixed text (title, page names, "by Shostak", pad captions) is baked into the pictures
  (`tools/text_masks.swift`, CoreText, Titillium Web).
- A `Label` over a `Button` swallows the touch, also inside a custom component, with or without a Q-Link action.
  A plain `Button` entry with nothing over it works on a non-automatable bool, without a Q-Link handler; tapping
  it does not move the Q-Link bank.
- A `RotatingImage` knob (the cap, with a transparent `backgroundImage`) over an `Image` `FilmStrip` ring bound to
  the same parameter renders, turns over -135..+135 degrees and follows touch and Q-Links. Dima saw no
  difference to a full film-strip knob.
- A non-automatable bool changed by the plugin and announced with `notifyHostParameterChanged` redraws its Button
  (Main turning the other pads off).
- A skin change is picked up by unloading and reloading the plugin on its track; no MPC app restart.

Checks with Dima on the full build:
- An old project (saved with the main build: one instance on Track 3, one on Main) loads with {Track 3} and
  {Main} and the same sound. A new project with {Track 2, Track 7, Delay} survives save, an app restart and four
  more reloads (the MPC writes the loaded values again after a load; the legacy Source writes through only when
  its value changes).
- All 8 tabs look right; the Q-Links turn every page's knobs, the rings follow; sums and toggling are click-free;
  MAIN's exclusivity redraws the pads; two instances both on Track 1 show "Track 1 also on another DT", which
  goes when one turns it off.
- Memory: `Shmem` did not grow at all with DT Track loaded and every tab visited (the pictures took +124 MB);
  `MemAvailable` fell by about 30 MB over the whole project load. Decoded size of the skin's images: 33.5 MB.
- CPU (Mac benchmark of `StreamReader`, 128-frame blocks): 19 sources cost about 3 single sources.

## Step 12: the first Digitakt (2026-11-26)

Branch `feat/dttrack-dt1`. A Digitakt (MK1), OS 1.54, USB CONFIG = Overbridge, on the Live III's rear USB-A port.

USB and MIDI, measured:
- `1935:0b2c` "Elektron Digitakt", the same 6 interfaces as the Digitakt II (0–3 vendor, unbound; 4–5 USB
  audio control and MIDI on snd-usb-audio). ALSA card 2 "Digitakt" (MIDI only), sequencer client
  "Elektron Digitakt", port 0. DT Track's MIDI now matches "Digitakt" (both models).
- SysEx (`dtmidi sysex`): ping device id 12 (DT2: 42), OS "1.54", RAM read 8 tracks with slots and hashes,
  path by hash gives the names. Same protocol, no change needed.
- Overbridge (`dtrec`, now model-aware): Overwitch's "Digitakt" entry, protocol 2, 12 channels: Main L/R,
  Track 1–8 mono, Input L/R. 48001.5 Hz measured, 168 frames per delivery (24 blocks), 6.4 % CPU. The ported
  engine's v2 init is the same function as v2.1, so the keep-the-MIDI-driver change covers it.

CC numbers, read off the DT1 by turning its encoders on track 1 (`dtmidi listen`; PARAM OUTPUT = CC,
OUTPUT CH = TRK CH):
- AMP: attack 78, hold 79, decay 80, overdrive 81, delay send 82, reverb send 83, pan 10, volume 7.
- LFO1: speed 102, depth 109, destination 105, wave 106. LFO2 exists: speed 112, depth 119, destination 115,
  wave 116. No LSB is ever sent (the value repeats while the screen moves in fine steps).
- LFO destination codes: 0, 17–24, 26–45 (25 skipped), the same as Performer's Overbridge mapping. LFO2 also
  offers 1–3, 5–8 (LFO1's speed, multiplier, fade, wave, phase, trig mode, depth).
- Waves 0–6. Mute: CC 94 = 127 on channel 1 muted track 1 (Dima saw it).

DT Track with a DT1 (`device.h`): the bridge finds either PID and writes a DT1 frame into the 42-channel ring in
the Digitakt II's layout (mono track on both sides, missing pairs zero), so the readers and source sets are
unchanged. `cc_params.h` has a DT1 CC column and DT1 destination codes; controls a DT1 lacks (Chorus, LFO3, 9
destinations) send nothing and show "n/a". MIDI never goes past track 8 on a DT1 (Dima's channels 9 and 10 are
FX and Auto). `dthost` with 5 instances (Main, Track 1, 2, 8, 9): status "device Digitakt", streaming at
47992.8 Hz; Main stereo, Track 1 and 2 mono (L = R), Track 8 silent as in the raw capture, Track 9 silent.

Screen follows the model, MUTE removed (same day; design `docs/superpowers/specs/2026-11-26-dttrack-dt1-ui-design.md`):
- MUTE is gone: one switch per instance showed a mute state after a track change that the Digitakt did not have,
  and the DT1 sends nothing when it mutes (`dtmidi listen` while Dima muted tracks 2-4: no message at all), so DT
  Track could not follow. Mute with the MPC channel.
- A hidden int parameter Model (1 with a DT1) drives `IndexedEnabling/<0|1>/2/Parameter <Model>` in
  `additionalInvalidatingHandles`. On the MPC, a fresh instance (Model 0) with the DT1 connected drops the DT2-only
  entries as soon as the plugin sets Model: the visibility is re-evaluated live, no reload.
- Two Buttons on the same parameter (MAIN and INPUT: one per model, at different places) both work and redraw
  together (Dima checked MAIN exclusivity and INPUT on the DT1).

## Step 13: levels, make-up gain and GLOBAL (2026-11-27)

Dima: at Volume 0 dB the loudest track (a kick) reached about a third of the MPC mixer meter's range below 0 dB,
on the DT1 and the DT2 alike. `dtrec 10` on the MPC (DT1, Dima's pattern, no DT Track loaded; `analyze_rec.py`
now reads the DT1's 12-channel layout and prints dBFS):

| Pair | Peak dBFS | RMS dBFS |
| --- | --- | --- |
| Main | -5.5 | -17.4 |
| Track 1 (kick) | -15.1 | -27.8 |
| Track 2 | -20.0 | -40.0 |
| Track 6 | -22.4 | -44.3 |
| Track 8 | -20.0 | -27.8 |
| sum of tracks | -12.4 | -25.1 |

The track outputs leave the Digitakt before its master section: ~7-10 dB below Main. DT Track now adds
`kMakeupDb` = +9 dB to every source set except Main (kick ~ -6 dBFS, sum of tracks ~ -3.4 dBFS at Volume 0 dB);
Main stays at the Digitakt's level (+9 would take it to +3.5 dBFS).

GLOBAL (`volume_link.h`): one process-wide {serial, value} word shared by the instances with Global on. Changes
are watched in `process()` only, because the MPC nudges parameter 0 (Volume) on every prepare. A loaded state
publishes its saved Volume (a one-byte extra state makes the SDK call `loadExtraState()`, which it skips for an
empty one); new instances, program changes and switching Global on adopt the group's value; the last instance
out clears it.

## Step 14: recording to WAV files (2026-12-04)

Design: `docs/superpowers/specs/2026-12-03-dttrack-recording-design.md`. Measured on the MPC Live III with a
Digitakt II, two instances (Track 1; Tracks 2+3), both armed:

- Drives: internal `/nvme` (exFAT "MPC User"), the USB SSD at `/media/B6BF-BDE0` (exFAT, rw, noexec: writing
  works), `/synths` read-only. Auto picked the SSD.
- `ctx.transport.playing` follows the MPC's Play/Stop: one take per Play..Stop, a folder each.
- Take 00-14-13: two files of exactly 518562 frames (10.80 s), audio in both (peaks -12.9 / -14.2 dBFS), first
  kick 982 frames (20 ms) after the start. Dima heard no clicks while recording.
- Recorder thread idle (nothing armed): 0 ticks in 10 s. During takes the recorder and disk threads used about
  180 ms and 40 ms of CPU over 150 s (~0.1%).
- Not yet checked: the files on MPC audio tracks against the live sound; long takes (minutes); an SSD pulled
  during a take.

## Step 15: Digitone II, audio only, beta (2026-12-12)

Not measured: there is no Digitone II here. Users asked for it; the beta is for them to test.

- Overwitch's `res/devices.json` (upstream master, checked 2026-12-12): Digitone II, pid 2868 (0x0B34),
  Overbridge protocol 2.1, 8 inputs, 42 outputs. Its input and output track list (names and sample sizes) is
  identical to the Digitakt II's, so `dn2_desc.h` is `dt2_desc.h` with the pid and name changed, and its frames go
  into the ring unchanged. The engine at our pinned commit handles protocol 2.1 by version, not by device.
- (Since step 19 the Digitone II has notes and knobs; `audioOnly` and both test defines are gone, see there.)
- Audio only (device.h `audioOnly`): no MIDI target, no CCs in or out, so neither its CC map nor whether its MIDI
  port shows up next to Overbridge matters yet. The MIDI worker looks for an ALSA client named "Digitakt" and so
  never connects to a Digitone II.
- New display parameter Audio Only (index 69, 1 with an audio-only device): the skin hides the knobs (MAIN keeps
  Volume and Extra) and READ, and each knob page shows its text, "Audio only on Digitone II". Status message
  kAudioOnly: "Digitone II: audio only (beta)".
- Checked on the MPC Live III with a first Digitakt (2026-12-12), two builds:
  - `--define DTTRACK_TEST_AUDIO_ONLY=1` (any Digitakt plays as a Digitone II): status "Digitone II: audio only
    (beta)", sample line "No MIDI: audio only"; MAIN shows only Volume and Extra (no READ, Transpose, MIDI); SRC,
    FX and LFO3 show "Audio only on Digitone II" and no knobs (Chorus and LFO3, with two hiding conditions, hide
    too). Streaming, `device Digitone II`; MIDI worker `sent 0`, `channel -1`. Dima heard the tracks, clean, and
    the MPC pads did not play the Digitakt.
  - The normal beta: the Digitakt 1 screen as before (pads 1-8, MAIN and INPUT moved up, READ, Transpose, MIDI;
    FX without Chorus; LFO3 "Not supported on Digitakt 1"); notes from the MPC pads and a knob reach it (`sent 455`).
  - Not checked: a Digitakt II with this build (none here today), a real Digitone II.
- To check with the first users: sound on all 21 pairs, no clicks over a long run, the tracks in the right pads.
- Tonverk (looked at the same day, not done): Overwitch added it in Overbridge 3, isochronous USB, reverse
  engineered (PR #109, merged as #119, OS 1.5.0 wire fix 7d9b309). 36 outputs: Main, Track 1-8, Bus 1-4, Send 1-3,
  In A, In B, Click & Preview. Its manual (OS 1.4.0, appendix D) has a full CC table, but Overbridge mode is
  "multitrack audio only" there and the USB modes exclude each other. It needs the new engine ported and never ran
  on the MPC's USB stack: wait for the Digitone II beta's results. (Done in step 19.)

## Step 16: MPC 3.11, DT Link: BUILD, POOL, launcher (2026-12-17)

MPC 3.11.0.12 on the Live III, first Digitakt, SDK pinned at release 1.2. Design: `docs/superpowers/specs/2026-12-17-dttrack-mpc-link-design.md`.

- **Virtual MIDI port.** An ALSA sequencer user client port with SUBS caps is subscribed by the MPC within about
  1 s and listed as "<client> <port>" ("DT Track Link"). DT Track opens it from a process-wide thread
  (`mpc_link.cpp`), separate from the MIDI worker's client, so it exists without a Digitakt.
- **Controller scripts.** `MPC Documents/Devices/<folder>/x.ini + x.lua`, read on app start or when Unverified
  Controller Scripts is toggled; `OnLoad` runs when the port appears. Lua 5.4.7, no io/os, one shared interpreter,
  `print` goes to `journalctl -u acvs`. SysEx arrives and is sent without F0/F7.
- **Lua API, measured:** `mpc.project.LoadTrack(path, false, false)` replaces the *current* track;
  `CreateTrack("Plugin")` adds one and makes it current, so create then load. `SaveTrack` writes a gzip `.xtk`
  (inserts, sends, volume, the plugin's JUCE state). `ResetTrackChannelStrip` drops inserts and keeps the plugin.
  Renaming (`Name.value`) and `SetTrackColour` work. `mpc.samples.AddSample` loads a 48 kHz 24-bit DT Track WAV.
  Every call is undoable through `mpc.commandManager.Undo()`; a built track costs about three steps.
- **New instances.** The template's state is loaded into each new instance, and the MPC rewrites loaded values
  during the load hold. An instance created after the build started claims the next queued source in
  `loadExtraState` (serial above the build floor) and applies it after the hold plus 0.25 s; it plays nothing
  until then (else it doubled the template's source for about 0.75 s).
- **Checked on the device:** BUILD of 2 and 3 tracks while a pattern played: tracks named, coloured, no inserts,
  sources 1, 2, 3; no clicks, no resyncs, no underruns. POOL: the take in the pool, no clicks. The launcher tile
  writes its report in under 0.5 s, 0 lines mentioning a password. LoadTrack while streaming disturbs no other
  instance.
- **Checked on 2026-12-18:**
  - BUILD pre-selection: with Dt8's pad 8 off, BUILD on Dt1 lit only pad 8 ("Pick tracks, then CREATE: 1").
  - Script switched off after its hello: the port stays subscribed, B gets no answer. After 8 s the status line
    says "BUILD needs the DT Track script" and the next CREATE says it at once, until the script's next hello.
  - SysEx from the Link port is not recorded: 12 hello messages sent to DT Track's port with `aplaymidi -p`
    (DT Track answers each to the MPC) while the MPC recorded a MIDI track with input All: List Edit, view All,
    "no events in list".
  - A plugin on the USB drive loads: the MPC remounted the `noexec` exFAT drive without `noexec` when it loaded
    the SDK's Stereo Delay from `/media/B6BF-BDE0/VST2 Plugins/` (after a restart, as for any new plugin).
  - DTMulti's outputs 3-4: not re-tested. Akai's 3.11 host-behaviour.md says an instrument's extra output pairs
    are rendered but not routed, as measured in step 5.
- **Crash on New Project (fixed 2026-12-18, Tasker T-2261).** MPC 3.11 ends its own process on New Project and
  systemd starts it again. The app crashed there (SEGV) four times. Core dumps (Akai's handler writes them to
  `/data/coredumps` only while `/data/coredumps.enabled` exists) showed `exit()` calling
  `dtb::midi::Worker::~Worker()` in the already unloaded plugin. The SDK's zig link has no `crtbeginS.o`, so nothing
  called `__cxa_finalize` on `dlclose` and every static destructor outlived the plugin. 1.2 had it too: a loader that
  only does `dlopen`, `dlclose`, `return 0` crashed with both. `src/dso_fini.cpp` now calls `__cxa_finalize` from
  the plugin's own fini; `tools/check_undefined.sh` fails a build without it. On the device: the loader exits 0,
  and New Project with a DT Track loaded ends the app cleanly ("Deactivated successfully").
- **Wrong pad lit after a BUILD (fixed 2026-12-24).** Now and then the track BUILD was pressed on lit the pad of the last
  track built instead of its own, though it played its own; going to another track and back cleared it. A new
  instance reported its source applied in the same block, and told the MPC its pads a block (3 ms) later. The
  last report ends the build, the script calls `SetCurrentTrack`, and the MPC put the new instance's pad values on the
  page it was changing to. Measured with a build that moves the two apart (pads told after the report by 0, 0 and
  20 ms: wrong; 50 and 300 ms: right. Report after the pads by 30, 100, 100 ms: right). Now the report waits 100 ms
  after the source is applied (`kAppliedSayFrames`); `test_plugin` checks the order. With the fix, BUILD of 1, 1 and
  5 tracks: the right pad each time.
- **Open:** a resync counter jump (1 to 82) seen once during the first session, not reproduced after (Tasker
  T-2259). Not checked: the track limit with UnlimitedTracks off (the script reports a CreateTrack that adds no
  track as an error), a Digitakt II.

## Step 17: Analog Rytm MKII, beta (2026-12-24)

Not measured: there is no Rytm here. A user asked for it and offered to test. Version 1.4.0-beta.1. That user reported on
2026-12-25 (Rytm OS 1.74, MPC 3.11): connects, outputs clean, notes, REC, BUILD and knobs both ways work; the pads are about
twice as loud as MAIN.

- **Audio.** Overwitch's `res/devices.json`: pid 2888 (0x0B48), protocol 2, 12 outputs (Main L/R, BD, SD, RS/CP, BT,
  LT, MT/HT, CH/OH, CY/CB, Input L/R), 12 inputs. The outputs are laid out like a first Digitakt's, so the same
  `toCanonical()` serves. 12 inputs make the silent host-to-device stream wider than the Digitakt II's (8).
  Overwitch's hwdb also names pid 0x0010 "Analog Rytm MKII Overbridge" (not in its devices.json): not supported.
- **CC numbers** (`cc_params.h`, `Def::ar`). Source: the Analog Rytm **MKI** manual, OS 1.71 (2024-10-16),
  appendix C. The MKII manual was not read (its PDF was too big to fetch); midi.guide's MKII table has the same numbers.
  18 of the 28 controls. The sample's Tune takes 40-88, Start and End 0-120. LFO Depth has an LSB (118), Speed has
  none. CCs 16-23 are the SYNTH page, a different parameter per machine: not used.
- **LFO destination** (CC 105, 0-41): the values' meaning is published nowhere we found. To add it: PARAM OUTPUT = CC, turn
  DST through its list, note the CC 105 value of each name.
- **Notes.** The manual (8.6, appendix C): notes 0-11 trigger tracks 1-12 when they are on channels 1-12; notes 12-59
  play the *active* track chromatically. It does not say what 12-59 do on a track's own channel. So DT Track sends
  note N-1 on channel N for whatever is played, and Transpose is hidden.
- **Shared voices.** 12 tracks, 8 voices and outputs: an audio pad is not a MIDI track (`device.h`, `kPadTrack`).
- **MIDI port.** The worker looks for an ALSA client with "Rytm" in its name (assumed: the name was never seen), only
  while the bridge plays a Rytm, so its CC numbers never reach a Digitakt plugged in too. No SysEx is sent.
- **Screen.** A new display parameter Rytm (index 94); Model is 1 too, so the first Digitakt's layout applies.
- **Checked on the Mac:** unit tests, the skin tests, the host simulator.
- **Checked on the MPC (2026-12-24, 3.11.0.12)**, first Digitakt playing as a Rytm (`build.py --define
  DTTRACK_TEST_RYTM=1`):
  - Screen: "Connected: Rytm MKII (beta)", the named pads, no READ, Transpose, Chorus or LFO1 Dst; Length reads
    "End 120"; LFO2 and LFO3 say "Not supported on Rytm MKII". A shared pad: "MIDI: CH (OH: MIDI Track 10)".
  - Dima heard Digitakt track 1 alone on pad BD, dull after Freq was turned to 21 (43 messages sent, 0 errors). Every
    MPC pad played it at one pitch.
  - BUILD of the other 7: sources right, MIDI on tracks 2, 3, 5, 6, 7, 9, 11, the one name looked at was "AR SD"; no
    new underruns or resyncs.
  - The normal build after it: the Digitakt 1 screen and sample names as before; BUILD of 7, then of 4 more.
- **Not checked:** a real Rytm: its audio stream on the MPC, MIDI port name, CC numbers, notes and levels. A Digitakt II
  with this build. Notes through MIDI = Track N, recording and POOL as a Rytm (unit tests only).

## Step 18: several devices at once, beta (2026-12-25)

Two streams at once run on the MPC: a Digitakt II with a first Digitone, 2026-12-29 (below). Version 1.5.0-beta.1. Design:
`docs/superpowers/specs/2026-12-25-dttrack-multi-device-design.md`.

- **What limited DT Track to one device** was its own code (the first device found, one ring, one clock model, one MIDI
  connection), not Overwitch's engine: that keeps no global state, and hands our pointer back in its callbacks.
- **USB budget (arithmetic).** A Digitakt II's IN endpoint is 1012 bytes and its OUT endpoint 256 bytes in every 125 us
  microframe. USB 2.0 allows 80 % of a microframe for periodic transfers. With the bus overhead that is about 30 %
  of the limit per device, so about three on one bus. Every port behind the MPC's internal hub shares one bus. The kernel
  refuses an endpoint that does not fit; DT Track then says "USB refused" and tries again every 10 s.
- **CPU:** about 8 % of one core of eight per device, from the one-device measurements.
- **Which MIDI port belongs to which device.** `/proc/asound/cardN/usbbus` holds "bus/address" of card N, and card N's ALSA
  sequencer client is `16 + 4 * N`. Seen on the MPC for cards 0 and 1, and with a first Digitakt:
  card 2, `003/004`, client 24.
- **Telling two units of one model apart:** the USB serial number, or the port path. The first Digitakt's serial is
  `000000000001`, which looks like a placeholder that every unit has. So such a serial counts as none (`ownSerial()`,
  `usb_scan.h`) and the port path is the identity, also while the unit is alone: otherwise the order of plugging in would
  decide which of two is which in a saved project. The Digitakt II's serial is still to be read
  (`cat /sys/bus/usb/devices/*/serial`).
- **Clocks.** Each device has its own 48 kHz clock. The two Digitakts measured 48000.5 and 48001.5 Hz, each alone and
  over a few seconds (steps 3 and 12). That is 21 ppm, or about 1 ms in 50 s between their recordings: an estimate, as
  such short measurements scatter by more than that (48002.7 Hz over 3 s). Not measured together.
- **Checked on the Mac:** unit tests (two rings with different clocks, MIDI kept apart, a device lost and back, old
  projects, a take over two devices), the skin tests, the host simulator.

- **Checked on the MPC (2026-12-25), one first Digitakt**, this build in `dthost` next to the MPC app (not in it), two
  instances (Track 1, Main), block 128:
  - Found and streaming within 2 s; MIDI connected through the USB address; the 8 sample names read.
  - Cable pulled while playing: noticed within 1 s, then silence. Plugged back in, audio and MIDI came back by themselves
    about 1.5 s after the device was on USB again.
  - Then 18 minutes without a new underrun or resync. The 20-minute recording has no gap but the unplugged 11 s, and the
    1.5 ms one 10 ms after the sound came back (the known start-up underrun, step 4).
  - CPU: engine thread 5.3 % and MIDI thread 2.4 % of one core; each instance under 1 %.
- **Checked inside the MPC app (2026-12-25), OS 3.11, one first Digitakt**, 1.5.0-beta.1 installed over 1.4.0-beta.1:
  - MAIN shows "Connected: Digitakt 1" and no DEVICE button (one device: nothing to switch to).
  - Track 1 heard; FLTR Freq turned on the MPC moves the Digitakt (57 CCs, no send errors), the Digitakt's knob moves FREQ on
    the MPC, the MPC's pads play the track.
  - BUILD made 7 tracks, each with its own source and MIDI channel. Eight instances: 1 resync and 2 underruns at the start of
    the first one, none on the others, none added in the following minutes.
  - ALL, 10.9 s: 8 files of equal length (523855 frames, 48 kHz, 24-bit), no gap shared by the tracks, names without a device
    prefix (one device in the take). Tracks 1-7 carry signal; track 8 was muted on the Digitakt and its file is silent.
  - Cable pulled during a take: "Digitakt 1 not connected", "REC stopped: USB lost", 8 files of equal length (8.5 s) kept.
  - A project with the eight instances saved and loaded again: every source and MIDI channel came back.
  - A project of 2026-11-29 (older than 1.5, made with a Digitakt II, 19 instances) took the first Digitakt, the only device
    connected. All 19 ran without new resyncs or underruns; a source the first Digitakt does not have reads "Chorus: not on
    Digitakt 1". Saving such a project now would store the first Digitakt as its device; it was not saved.
  - Not covered: track 8 with signal, two devices at once, DEVICE, a Digitakt II with this version, a project loaded without its device, a USB hub.

**2026-12-29: a Digitakt II and a first Digitone together**

- **Raw streams first** (`dtrec`, two at once, 60 s, no plugin): no gaps, longest wait between USB callbacks about 3.8 ms,
  6-10 % of one core each.
- **The first Digitone** (pid 0x0B36, Overbridge protocol 2, `dn1_desc.h`): 12 channels out: Main L/R, 4 stereo tracks, Input
  L/R. With all four tracks playing, each pair carries its own signal.
  - Its delay, reverb and chorus are in Main only: with the tracks silent (exact zeros on their channels) Main still carries
    a tail. Main also comes 7-8 samples after the tracks.
  - Level: one track alone peaks at 0.072, Main at 0.071. The tracks get the +9 dB of step 13 all the same. A build without
    it was tried: Dima heard the Digitone's four tracks get lost next to the Digitakt's sixteen.
  - CC numbers (`cc_params.h`, `Def::dn`) were read off Dima's unit in another project and agree with the manual (OS 1.44).
    Seen on the unit's screen after turning them on the MPC: Freq, Pan, LFO1 Wave. It sends MSB and LSB (32 above): 23/55,
    10/42 (the LSB always 0), 28/60, 29/61, and LFO1 Wave 111 with values 0-6. We send the LSB for LFO speed and depth only.
  - Notes and chords from the MPC's pads play its track 4 (Dima).
- **The port path** in `/sys` begins with the USB bus number, and that number changed between two boots. The identity is
  now the controller's address and the hub path without it (`portOf()`, `usb_scan.h`). All units here report the serial
  `000000000001`, the Digitakt II too.
- **In the MPC app (OS 3.11), 20 instances:** DEVICE switches between the two; BUILD made the Digitone's other three tracks
  ("DN 4"), then the Digitakt II's other fifteen, each with its own source, channel and device.
  - The whole MPC app takes 73 % of one core of eight: engine threads 8.2 % (Digitakt II) and 5.7 % (Digitone), MIDI 2.5 %.
  - ALL, 40.5 s: 20 files in one folder, `DN1 T01.wav` ... `DT2 T01 BD Palak.wav`. The four opened (two of each device) have
    no gap. The Digitone's files are 90 bytes (15 frames) shorter than the Digitakt's.
  - Dima: the sound is clean, no clicks. With the +9 dB the Digitone is heard well next to the Digitakt; its MAIN pad has
    the delay and reverb.
  - 30 minutes with all 20: no new resync or underrun after the first seconds, both streaming in each of 183 samples, no
    MIDI send errors.
  - Digitone unplugged for 22 s during a take: the Digitakt II had no resync or underrun, its files run the whole 93 s with
    no gap; the Digitone's files end at the unplugging (46.9 s) and are kept. (All Digitakt files of that take are silent for
    their first 1126 frames, 23 ms, or longer: the pattern started with the MPC's Play, and every first hit lies on its 16th grid.) It came back by itself, sound and MIDI.
  - Saved, the MPC app restarted, loaded: every instance got back its device, source and MIDI channel.
  - The same project loaded with the Digitone unplugged: its four instances read "Digitone 1 not connected", are silent and
    send nothing (also not to the Digitakt); plugged in, they played by themselves.
- **Not covered:** a USB hub of one's own (both were on the MPC's ports, which share its internal hub), three devices, two
  units of one model, a first Digitakt together with another device, a reboot of the MPC between saving and loading, and the
  LSBs we send for the Digitone's LFO speed and depth (unit tests only, not read off its screen).

**The check planned before a release**, with a Digitakt II and a first Digitakt (done with a first Digitone instead):

1. Without the plugin loaded: `dtrec 60 a.wav 1` and `dtrec 60 b.wav 2` at the same time (`dtrec` lists the devices and takes the
   number as its third argument). Rates, gaps, USB errors, CPU. If two streams do not run, there is no release.
2. One device at a time: as 1.4.0, on each Digitakt.
3. Two devices: audio, notes, knobs both ways, DEVICE, BUILD, recording; 30 minutes without new underruns or resyncs in
   `/tmp/dttrack-status.txt`.
4. One cable pulled: the other plays without clicks, the first comes back. A project saved, then loaded without one.
5. The same through a USB hub.

## Step 19: Tonverk, and MIDI for the Digitone II, beta (2027-01-01)

Not measured: there is neither a Tonverk nor a Digitone II here. Version 1.6.0-beta.1. Design:
`docs/superpowers/specs/2027-01-01-dttrack-tonverk-dn2-midi-design.md`.

- **Engine.** Overwitch moved from the old pin to `2412fe6` (`third_party/overwitch/SOURCE.txt`), which has Overbridge 3.
  `tools/port_engine.py` `port_v3()` changes its version 3 part: the clock FIFO belongs to the engine (two devices), transfers in
  flight are counted, stopping cancels them and waits, they are freed after `libusb_close`.
- **Tonverk** (pid 2858, 0x0B2A, `tv_desc.h` from `res/devices.json`): isochronous, interfaces 3 (in, 0x83) and 4 (out, 0x03),
  24 packets in and 3 out per transfer, 36 channels of 32 bit. `kBlocksPerTransfer` stays 24.
  - Ring places: tracks 1-8 in pairs 1-8, buses 1-4 in 9-12, sends 1-3 in 17-19, In A/B in 20; Click & Preview dropped.
  - Only tracks count for MIDI = Auto and for what BUILD picks by itself (`trackPairs()`).
  - A stream without audio for 5 s is started again (`kSilentSeconds`, `bridge.cpp`).
  - Whether Linux keeps its MIDI port while the audio interfaces are claimed is unknown. Without one for 3 s of stream the
    display parameter Audio Only turns 1 and the skin shows "No MIDI port on Tonverk" instead of the knobs.
- **Digitone II MIDI.** CC numbers from its manual (`cc_params.h`, `Def::dn2`). No LSB is sent: 32 above LFO speed and depth are
  other parameters there. To ask a tester: CC 105 with LFO1 DEST = filter Freq (expected 67).
- **Screen.** New display parameters Tonverk (98) and Digitone II (99).
- **Test builds:** `--define DTTRACK_TEST_DEVICE=<number in device.h>` plays any device as that one (3 Digitone II, 6 Tonverk). It replaces
  `DTTRACK_TEST_AUDIO_ONLY` and `DTTRACK_TEST_RYTM` of steps 15 and 17.
- **Checked on the Mac (2027-01-01):** `test_engine` runs the generated engine against a fake libusb (Tonverk and Digitone II
  decoding, a broken packet, two Tonverks, unplugging, transfers that do not cancel); every CC of both devices; every device
  through every helper; the skin. No real USB.
- **Checked on the MPC (2027-01-02), OS 3.11, one first Digitakt**, 1.6.0-beta.1 installed over 1.5.0-beta.1:
  - A saved project with nine instances came back with every source and MIDI channel. Dima: clean sound, the pads play the
    track, FLTR Freq works both ways. No new resync or underrun except around the pulled cable (four minutes watched).
  - Cable pulled for about 5 s: it came back by itself, sound and MIDI. Each instance counted about 62 resyncs meanwhile.
  - Engine thread 6.0 % of one core, MIDI 2.7 %, the whole MPC app 61 % with the plugin's screen open.
  - The Digitakt playing as a Tonverk (`DTTRACK_TEST_DEVICE=6`): MAIN with 1-8, BUS 1-4, SEND 1-3 and no READ; SRC with Tune
    and Level; FX reads "Send1 0"; LFO1 with two knobs; LFO3 "Not supported on Tonverk". A project made with the Digitakt read
    "Digitakt 1 not connected" and DEVICE took the other one.
  - Playing as a Digitone II (`=3`): the Digitakt II's pads without READ; SRC "Not supported on Digitone II"; LFO1 without Dst.
  - The SHOSTAK mark (`plugins/DTTrack/brand/source/`, drawn by `raster.svg_mask`) in place of "by Shostak": whole and readable on
    all eight pages.
- **Not checked:** a real Tonverk or Digitone II; a Digitakt II and a first Digitone with the new engine; two devices at once, REC,
  POOL and BUILD with this version; the "No MIDI port on Tonverk" screen on the MPC; a session of hours.
