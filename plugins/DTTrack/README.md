# DT Track

Plays one Digitakt track live on an MPC track, over USB (Overbridge), so each Digitakt track can get its own
MPC effects. Works with a Digitakt II and with the first Digitakt (see "First Digitakt" below), and, as a beta,
works with the first Digitone (see "First Digitone (beta)") and with an Analog Rytm MKII (see "Analog Rytm MKII (beta)") with a Digitone II (see "Digitone II (beta)") and with a Tonverk (see "Tonverk (beta)"). You can also play that track from the MPC (pads, keyboard, sequencer) and shape it with the Q-Links.
Prototype.

## Use

1. Digitakt (II or the first one, OS 1.53+): USB CONFIG = Overbridge, USB cable into the MPC's rear USB-A port.
2. MPC (MPC OS 3.10.1+): Preferences → Enhancements (Beta) → Enable Enhancements and External Plugin Support.
3. Put DT Track on a plugin track (External Plugins). On MAIN tap the sources it plays. Add MPC effects after it.
4. One instance per Digitakt track you want. They share one USB connection.
5. More than one device: see [Several devices](#several-devices).

### Several devices

Beta (1.5): checked on an MPC Live III with a Digitakt II and a first Digitone playing together, 20 instances, 30 minutes.

Connect as many supported devices as you like, each with USB CONFIG = Overbridge. DT Track opens all of them (up to
eight). Each instance plays one: put one instance on a track for the Digitakt's kick, another for the Rytm's snare.

- **DEVICE** (top right on MAIN) takes the next connected device. The sound fades out, held notes are released, and
  no knob value is sent. The button shows only when there is something to switch to: two or more devices, or this
  instance's device missing while another is there.
- The status line names the device and its place: "Connected: Digitakt II 1/2". Two units of one model get a letter:
  "Connected: Digitakt II A 1/2". Keep each of the two in its own USB port: the first Digitakt reports a placeholder
  instead of a serial number (other models may do the same), so the port is what tells them apart.
- A new instance takes the first device and remembers it. The choice is saved with the project. A project saved
  before 1.5 takes the first device.
- **Device missing:** the line reads "Rytm MKII not connected"; the instance is silent, sends no MIDI, and plays again
  when the device comes back. It never moves to another device by itself. Another unit of the same model (a
  replacement, someone else's project) is accepted, unless an instance that was saved with exactly that unit plays it.
- **"USB refused":** the MPC gave this device no USB stream while others play. The others go on; DT Track tries again
  every 10 s. By the numbers in its USB descriptors a Digitakt II needs about 30 % of what one USB 2.0 bus allows for
  such streams, so about three should fit. That is arithmetic: two were tried.
- All devices play with the same latency. Volume (GLOBAL), Extra, ALL, DRIVE and POOL are shared by all instances, on
  whatever device. READ reads the sample names of this instance's device only.
- CPU: about 8 % of one core per device.
- Not tried by the author: three devices, a Rytm together with a Digitone II, and two units of the same model. Please report how it
  goes, with a DT Track Diag report.

### Digitakt settings for MIDI

DT Track talks to the Digitakt's USB MIDI port directly (no MPC MIDI routing needed). On the Digitakt,
SETTINGS → MIDI CONFIG:

| Menu | Setting | Why |
| --- | --- | --- |
| CHANNELS | Track N on channel N (1–16; 1–8 on a first Digitakt or a Tonverk, 1–4 on a first Digitone) | DT Track sends to the track's own channel |
| PORT CONFIG → INPUT FROM | USB or MIDI+USB | notes and CCs arrive over USB |
| PORT CONFIG → RECEIVE NOTES, RECEIVE CC/NRPN | ON | |
| PORT CONFIG → OUTPUT TO | USB or MIDI+USB | so DT Track's knobs follow the Digitakt's encoders |
| PORT CONFIG → PARAM OUTPUT | CC | |
| PORT CONFIG → ENCODER DEST | INT+EXT | |
| PORT CONFIG → OUTPUT CH | TRK CH | so an encoder's CC says which track it belongs to |
| PORT CONFIG → TRIG KEY DEST | INT | trig keys must not come back as notes |

### First Digitakt

DT Track finds whichever Digitakt is on the USB port; the status line says which ("Connected: Digitakt 1").
What a first Digitakt changes:

- 8 audio tracks, and its Overbridge track outputs are mono (pre-pan): DT Track plays each on both sides. It has
  no Delay, Reverb or Chorus outputs.
- The screen follows: pads 9-16 and DELAY, REVERB, CHORUS disappear, MAIN and INPUT move up next to each other
  under pads 1-8; the FX page has no Chorus knob; the LFO3 page (its tab cannot be hidden) reads "Not supported on
  Digitakt 1". MIDI Track 9-16 cannot be hidden from the MIDI list: picking one sends nothing and the second line
  reads "T9: unsupported on Digitakt 1".
- The knobs send the first Digitakt's own CC numbers (they differ for AMP and the FX sends). LFO destinations it
  does not have (Bank, Filter Type, Env Reset, Base-Width routing, Key Tracking, Amp Sustain and Release, Chorus
  Send, Overdrive routing) send nothing: the Digitakt keeps the destination it had.
- LFO Speed and Depth go out at 128 steps (the first Digitakt sends no fine CC for them, so DT Track sends it the
  coarse value only).

### Analog Rytm MKII (beta)

Audio, notes and most knobs. This is a beta: it was written without a Rytm to test on, from the channel layout
Overwitch publishes and the CC numbers in Elektron's manual. A user has tried it on a real one (OS 1.74): it connects, the outputs
are clean, and notes, knobs both ways, recording and BUILD work. The pads play about twice as loud as MAIN there.

On the Rytm (menu names from the Analog Rytm MKI manual, OS 1.71; a MKII's may differ a little): SYSTEM → USB CONFIG =
OVERBRIDGE. In the MIDI settings: tracks 1-12 on channels 1-12; INPUT FROM and OUTPUT TO = USB (or MIDI+USB);
RECEIVE NOTES and RECEIVE CC/NRPN on; PARAM OUTPUT = CC; ENCODER DEST = INT+EXT; OUTPUT CH = track channel;
PAD DEST = INT.

- **Pads.** The Rytm sends 8 mono outputs, so MAIN shows BD, SD, RS/CP, BT, LT, MT/HT, CH/OH, CY/CB, plus MAIN and
  INPUT. RS/CP, MT/HT, CH/OH and CY/CB share a voice and an output on the Rytm itself: they cannot get separate
  effects.
- **Which track MIDI goes to.** With MIDI on Auto, a shared pad plays its first track (RS, MT, CH, CY). For the
  other one set MIDI to its track: CP = Track 4, HT = 8, OH = 10, CB = 12. The second line says which track is
  played, and how to reach the other: "MIDI: RS (CP: MIDI Track 4)".
- **Notes.** Every pad or key triggers the track at its own pitch, with velocity. The Rytm plays pitched notes only on its
  currently active track, so Transpose is hidden.
- **Knobs that work:** Tune, Start, Length (it is the Rytm's sample END, and reads "End 120"), Level; the whole FLTR
  and AMP pages; Delay, Reverb, Drive; LFO1 Speed, Depth, Wave. SRC is the Rytm's SAMPLE page, not its SYNTH page.
- **Hidden:** Chorus, LFO2 and LFO3 (the Rytm has one LFO per track), the LFO's destination (its CC values are not
  published), READ and sample names.
- BUILD names the tracks "AR BD", "AR RS/CP", ...; recordings are named "T01 BD.wav", "T03 RS_CP.wav", ...

Please check, and report what you find, with the Rytm's OS version and a DT Track Diag report (MPC 3.11) or
`/tmp/dttrack-status.txt` and `/tmp/dttrack-midi.txt`:

1. The first line reads "Connected: Rytm MKII (beta)". If it reads "Connected, MIDI port not found", the audio
   works, but the MIDI port has another name or the Rytm offers none in Overbridge mode: the report shows which.
2. Every pad plays the right drum; no clicks or dropouts over a long session; the pads' level against MAIN (DT Track
   adds +9 dB to everything but Main, measured on Digitakts).
3. The MPC's pads trigger the right track, also CP, HT, OH and CB through MIDI Track 4, 8, 10, 12, and also while
   another track is selected on the Rytm.
4. Each knob moves the right parameter, and turning the Rytm's knob moves DT Track's.

### First Digitone (beta)

Since 1.5. Set its USB CONFIG to Overbridge and its MIDI as in the table above. Checked by the author on a Digitone.

- **Pads.** MAIN shows tracks 1-4 (stereo), MAIN and INPUT.
- **Effects.** The Digitone has no separate outputs for its delay, reverb and chorus. They are heard only in MAIN, which is
  the whole mix, dry tracks included. So the pads 1-4 play dry: put MPC effects on them, or play MAIN in one instance
  instead of the four tracks (both together double the dry sound).
- **Notes.** The MPC's pads, keyboard and sequencer play the track's synth sound with velocity, chords included.
- **Knobs that work:** the FLTR and AMP pages; Delay, Reverb, Chorus, Drive; Speed, Depth and Wave of LFO1 and LFO2. They
  also follow the Digitone's own encoders.
- **Hidden:** the SRC page's knobs (they are a sampler's; the Digitone's SYN pages are not mapped yet), the LFOs'
  destinations, LFO3 (it has two), READ and sample names. The Digitone's MIDI tracks are not played.
- BUILD names the tracks "DN 1"-"DN 4"; recordings of several devices begin with "DN1".

### Digitone II (beta)

Audio since 1.2, notes and knobs since 1.6. Written without a Digitone II to test on: the audio from the layout Overwitch
publishes for it, the CC numbers from its manual. Users report that the audio works; nobody has checked the MIDI part yet.

Set its USB CONFIG to Overbridge and its MIDI as in the table above. Two things differ there:

- CHANNELS: set TRACK 9-16 CH to 9-16 as well, and move FX CONTROL CH and AUTO CH to channels no track uses, or off.
- To have its encoders move DT Track's knobs: PARAM OUTPUT = CC, ENCODER DEST = INT+EXT, OUTPUT CH = TRK CH.

What to expect:

- **Pads.** The same as with a Digitakt II: tracks 1-16, MAIN, DELAY, REVERB, CHORUS, INPUT.
- **Notes.** The MPC's pads, keyboard and sequencer play the track's sound with velocity, chords included.
- **Knobs that work:** the FLTR and AMP pages; Delay, Reverb, Chorus, Drive; Speed, Depth and Wave of LFO1 and LFO2.
- **Hidden:** the SRC page's knobs (a sampler's), the LFOs' destinations, LFO3 (the Digitone II has no CCs for it), READ and
  sample names.

Please check, and report what you find, with the Digitone II's OS version and a DT Track Diag report (MPC 3.11) or
`/tmp/dttrack-status.txt` and `/tmp/dttrack-midi.txt`:

1. The first line reads "Connected: Digitone II (beta)". If it reads "Connected, MIDI port not found", the audio works, but
   its MIDI port was not found.
2. Each pad plays the right track, without clicks over a long session; the track pads' level against MAIN (DT Track adds
   +9 dB to everything but Main, measured on Digitakts) and any clipping, also in recorded WAV files.
3. Notes and a chord play the track you chose, also tracks 9-16.
4. Each knob moves the right parameter, and turning the Digitone II's encoder moves DT Track's knob.

### Tonverk (beta)

Since 1.6. Written without a Tonverk to test on: the audio from Overwitch's reverse-engineered Overbridge 3 support, the CC
numbers from the Tonverk's manual. It has never run with a real Tonverk. Save your MPC project before you try it.

On the Tonverk: OS 1.4.0 or newer (1.5.0 or newer is better), the USB mode set to Overbridge, and in MIDI CONFIG: INPUT FROM
including USB, RECEIVE NOTES and RECEIVE CC/NRPN on, track N on channel N.

- **Pads.** MAIN shows tracks 1-8, BUS 1-4, MAIN, SEND 1-3 and INPUT. The track and bus outputs come after their insert
  effects. A track sent to a bus is probably heard in both, so playing both doubles it.
- **Notes.** They go to tracks 1-8 at their own pitch. Buses and sends get none. A Subtracks machine plays its subtracks by the
  notes 60, 62, 64, 65, 67, 69, 71, 72.
- **Knobs that work:** Tune and Level; the FLTR and AMP pages; Send 1-3 (in the places of Delay, Reverb and Chorus) and Drive;
  Speed and Depth of LFO1 and LFO2. On a Subtracks machine most of them do nothing. On Grainer and Stretcher machines two of
  the filter's CCs (71 and 77) mean something else.
- **Hidden:** Start, Length, the LFOs' destinations and waves, LFO3, READ and sample names.
- If the Tonverk offers no MIDI port in Overbridge mode, the audio plays, the knobs disappear after about 3 seconds, and the
  pages read "No MIDI port on Tonverk". That is a result worth reporting.

Please check, and report what you find, with the Tonverk's OS version and a DT Track Diag report (MPC 3.11) or
`/tmp/dttrack-status.txt` and `/tmp/dttrack-midi.txt`:

1. The first line reads "Connected: Tonverk (beta)" and you hear it.
2. Each pad plays the right track, bus or send; no clicks over a long session; the pads' level against MAIN (DT Track adds
   +9 dB to everything but Main) and any clipping.
3. Whether the knobs are there or the pages read "No MIDI port on Tonverk".
4. Notes play the right track, and each knob moves the right parameter.
5. With a Linux computer at hand: the output of `lsusb -v -d 1935:0b2a`, `amidi -l` and `cat /proc/asound/cards`, with the
   Tonverk in Overbridge mode.

## Pages

Every page has its own abstract background (geometric shapes or op-art lines) and accent colour, the knobs are
DT Track's own (a ridged cap inside a ring of dots that light up to the value), and on a Live III the four
Q-Links turn the four knobs at the bottom of the page.

**MAIN**

| Control | What it does |
| --- | --- |
| Pads 1–16, MAIN, DELAY, REVERB, CHORUS, INPUT | The sources: any set of the Digitakt's Overbridge pairs, summed. Tap to turn one on or off (touch only: not on Q-Links, not automated). MAIN holds every track already, so it is exclusive: MAIN on turns the others off, any other on turns MAIN off |
| DEVICE | (top right, only with something to switch to) Plays the next connected device in this instance. See [Several devices](#several-devices) |
| READ | Reads the sample names from the Digitakt again (press it after changing a sample or kit there) |
| GLOBAL | On (default): this instance's Volume is shared with every other DT Track whose GLOBAL is on. Turn Volume on any of them and the others follow; switching GLOBAL on takes the group's value. Off: its own Volume. A loaded project keeps its saved Volume. Automating Volume on a linked instance moves them all |
| REC | (RECORD section, at the bottom) Record this instance: from the MPC's Play to its Stop, what it plays (its pads summed, at its Volume) goes to its own WAV file. See [Recording](#recording) |
| ALL | Record every DT Track that has a source on, whether or not its REC is on. Linked: tapping it in one instance sets it in all |
| DRIVE EXT / DRIVE INT | DRIVE EXT (default): takes go to the external drive with the most free space (internal if none). DRIVE INT: to the internal drive. Linked like ALL |
| POOL | (RECORD section, MPC 3.11) Each finished take also goes into the project's sample pool, named `DT <time> <file>`. Linked like ALL. Needs the DT Track script (see [BUILD and POOL](#build-and-pool-mpc-311)) |
| BUILD | Build mode: the pads turn teal and pick Digitakt tracks to make MPC tracks for; READ's place shows CREATE. Tap BUILD again to leave. See [BUILD and POOL](#build-and-pool-mpc-311) |
| REC line | Where the next take goes (`REC -> B6BF-BDE0 898 GB free`), the running take (`REC 1:23 x5`), then its result (`Saved 5 files`, `REC: disk full`, `REC: gap in take`, `REC stopped: USB lost`, `Saved 5 files, USB lost` when only one of several devices went, `REC: no drive`) |
| Volume | Output gain, dB (the sum is not scaled: Volume sets the level). Tracks, FX returns and Input get +9 dB on top, so 0 dB is about as loud as the Digitakt's Main (which leaves the Digitakt after its master section and gets none) |
| Extra | Safety latency on top of the automatic minimum, ms (default 4). Raise it if you hear clicks. All instances use the largest Extra any of them has |
| Transpose | Semitones added to notes from the MPC track. Note 60 plays the sample at its own pitch |
| MIDI | Which Digitakt track the notes, Transpose, and the knobs' CCs go to. Auto: the one track that is on (with two or more tracks on, none). Off: none. Track 1–16: that track, whatever is on |

At the top, two lines of text. The first: whether the Digitakt is connected, "No source on", or a warning that
another DT Track plays a source of this one too ("Track 5 also on another DT", "Main doubles Track 3", "Track 3
also in a Main DT"): nothing stops that, but it doubles the sound. The second: the MIDI track and its sample name
("T5: PC Track"), or why no MIDI goes out ("MIDI off: several tracks", "MIDI off"). The names are read when the
Digitakt connects and on READ only, never while playing: each read makes the Digitakt's LEDs lag behind its sound
for a moment.

Example: one instance with pad 1, one with pad 5, a third with every other track plus DELAY, REVERB and CHORUS:
each part gets its own MPC effects and nothing is doubled.

Projects saved before source sets (one Source per instance) load with that one source on.

Then one page per Digitakt section, as on the Digitakt, four knobs each:

| Page | Knobs |
| --- | --- |
| SRC | Tune, Start, Length, Level |
| FLTR | Freq, Reso, Env Depth, F.Decay |
| AMP | Attack, Decay, Pan, Amp Vol |
| FX | Delay, Reverb, Chorus, Drive |
| LFO1, LFO2, LFO3 | Speed, Depth, Destination, Wave |

Reso, Start and Length are the Digitakt's knob F of the filter and knobs E and F of the source: what they do
depends on the filter type and the machine (for example Feedback on the comb filter, Slice on the slice machine).

### How the controls behave

- Notes from the MPC track (pads, keyboard, the MPC sequencer) play the MIDI track on its own channel. Only
  notes: CCs, pitch bend and aftertouch on the MPC track are not passed on. Held notes are released when the MIDI
  track or Transpose changes, when the transport stops and when DT Track is removed. Without a MIDI track (MIDI
  Off, or Auto with no track or several tracks on) no MIDI goes out.
- A control sends its CC only when you turn it (or MPC automation moves it). Loading a project, a preset or a
  program, or changing the sources or the MIDI track, sends nothing: the Digitakt keeps its sound until you touch a control.
- Without a MIDI track (MIDI Off, or Auto with no track or several tracks on) the SOUND and LFO knobs
  still move on screen but send nothing; the second text line says "MIDI off". Pick a track with MIDI to use them.
- DT Track cannot read the Digitakt's current settings, so a control may jump the first time you turn it.
- Turning the Digitakt's own encoders moves DT Track's controls to match.
- Changes made this way live in the Digitakt's current pattern only, as with its own knobs: reloading the pattern
  brings back the saved sound.

## Recording

Arm the instances you want (REC, or ALL for all of them) and press Play on the MPC. Every armed instance
writes one file until Stop, all starting at the same sample, so they line up when placed on audio tracks at the
same position:

    <drive>/DT Track Recordings/<YYYY-MM-DD HH-MM-SS>/T01 Kick.wav, T02+T03.wav, Main.wav, ...

- 48 kHz, 24-bit stereo WAV, cut from the Digitakt's own stream (the MPC converts it on load). Placed at the
  bar where Play started, a take sounds as it did live.
- One file per instance: an instance with several pads on writes them summed in one file. MPC effects are not
  in the files.
- **Several devices** record into one take and one folder. The names then begin with the device: `DT2 T01 Kick.wav`,
  `DT1 T03.wav`, `DN1 T02.wav`, `DN2 T05.wav`, `AR T03 RS_CP.wav` (two of one model: `DT2A`, `DT2B`). All files start together, but each device
  has its own clock and its files count its own samples, so two devices' files drift apart slowly: an estimate
  from short measurements of the author's two Digitakts is about 1 ms in 50 s. For long takes cut both at the same bar, or record in parts. A device that
  is unplugged during the take ends only its own files.
- Arming during a take counts from the next one. Changing pads or Volume during a take is recorded.
- Nothing armed: no work is done and nothing changes in the sound. Recording adds no latency.
- DRIVE EXT picks the external drive (USB SSD, SD card) with the most free space and falls back to the
  internal drive when none is plugged in; DRIVE INT always uses the internal drive. The REC line shows which
  one and how much space is free before you start.
- The files are not put on MPC tracks for you: load them from the MPC browser, or turn on POOL (MPC 3.11) to
  have each take added to the sample pool.

## BUILD and POOL (MPC 3.11)

MPC 3.11 lets a controller script run MPC commands. DT Track ships one: on its first load it writes
`MPC Documents/Devices/DT Track/dtTrack.{ini,lua}` on the internal drive, and talks to it over its own virtual
MIDI port, "DT Track Link". Switch on **Preferences → Enhancements → Unverified Controller Scripts**, then switch
it off and on once after the first DT Track load (the MPC reads scripts only on start or on that switch).

**BUILD** makes one MPC track per Digitakt track:

1. Set up one DT Track track the way you want the others: insert effects are not copied, the plugin's settings
   (Volume, Extra, GLOBAL, the knobs) are.
2. On its MAIN page tap **BUILD**. The pads turn teal: the tracks no DT Track plays yet are picked. Tap pads to
   change the picks. The status line shows how many.
3. Tap **CREATE**. For each pick the MPC adds a plugin track with DT Track, named `DT 1`, `DT Delay`, ...,
   coloured (tracks 1–8 orange, 9–16 yellow, Main red, the returns and Input teal), playing that source only, on the same device.
   With two similar devices connected the names say which: `DT2 1` and `DT1 1`, or `DT2A 1` and `DT2B 1`.
   The status line counts them; the MPC shows "Built N tracks", or why it stopped.

A new track is silent until its source is set, about 0.75 s after it is made. Tap BUILD again to leave build
mode without making anything. Undo takes about three steps per track made. Without the script the status line
says "BUILD needs the DT Track script".

**POOL** (RECORD section): every take, once its files are saved, also goes into the project's sample pool
(`DT 22-31-24 T01 Kick`, ...). The files stay on the drive as before.

DT Track also shows "Connected: Digitakt" and "USB connection lost" on the MPC's screen through the script (with
several devices, for each by name).

**DT Track Diag** (MENU, the launcher page; needs **Launchers** on): one tap writes a report for bug reports to
`DT Track Diagnostics/<date time>.txt` on the external drive (internal if none): MPC version, USB devices,
DT Track's status, plugins, scripts and filtered logs. Passwords from the MPC's settings are never written.

## What works and what does not

- Works: per-track audio inside the MPC, 48 → 44.1 kHz with clock-drift tracking, several instances,
  reconnect when the Digitakt reappears, 5 ms fades on start, resync and when a source is turned on or off.
- Latency: about 9.5 ms to the plugin at block size 128 (more at bigger MPC block sizes), plus the MPC's output.
  A pad played on the MPC is heard with that delay plus the USB MIDI trip (a few ms).
- CPU: about 8 % of one core for each device's USB thread, whatever the number of instances; each instance is negligible.
  An instance summing 19 sources costs about three single-source instances (Mac benchmark of the reader).
- Instances share one read timeline so they stay sample-aligned. Checked on the Mac only. Known weak spot: an
  instance added while it runs earlier in the host cycle than the ones already playing may stay one block
  (about 3 ms) behind; re-adding it fixes it. Only matters when summing correlated sources (Main plus a track).
- Several devices at once: beta, checked on an MPC with a Digitakt II and a first Digitone (see [Several devices](#several-devices)).
- Not checked with the real unit: the Tonverk, and a Digitone II's notes and knobs.
- Not done: sending audio to the Digitakt; Overbridge devices other than the Digitakt II, the first Digitakt, the first
  Digitone, the Digitone II, the Analog Rytm MKII and the Tonverk.

On the MPC, `/tmp/dttrack-status.txt` (audio) and `/tmp/dttrack-midi.txt` (MIDI, sample names) show what is going on, with a
block for each device.

Details and measurements: `../../docs/feasibility.md`.

## Development

- Build: `python3 deps/mpc-plugin-sdk/tools/build.py plugins/DTTrack`, then `tools/check_undefined.sh`.
- Mac tests: `plugins/DTTrack/tests/run.sh`.
- Skin: `python3 tools/make_skin.py` (macOS) after changing the parameters or the art (`tools/dt_art.py`); then `python3 tools/test_skin.py` and `python3 tools/test_art.py`.

## Licence

GPL-3.0-or-later. Uses Overwitch by David García Goñi and others (engine code MIT, the rest GPL-3.0). The
libusb header is LGPL-2.1; the MPC's own libusb is loaded at run time. The ALSA loader comes from Third Planet
(same author). The Elektron SysEx codec follows Elektroid's description of the protocol.
