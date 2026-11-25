# DT Track

Plays one Digitakt II track live on an MPC track, over USB (Overbridge), so each Digitakt track can get its own
MPC effects. You can also play that track from the MPC (pads, keyboard, sequencer) and shape it with the Q-Links.
Prototype.

## Use

1. Digitakt II: USB CONFIG = Overbridge, USB cable into the MPC's rear USB-A port.
2. MPC (MPC OS 3.10.1+): Preferences → Enhancements (Beta) → Enable Enhancements and External Plugin Support.
3. Put DT Track on a plugin track (External Plugins). Pick **Source**. Add MPC effects after it.
4. One instance per Digitakt track you want. They share one USB connection.

### Digitakt II settings for MIDI

DT Track talks to the Digitakt's USB MIDI port directly (no MPC MIDI routing needed). On the Digitakt,
SETTINGS → MIDI CONFIG:

| Menu | Setting | Why |
| --- | --- | --- |
| CHANNELS | Track N on channel N (1–16) | DT Track sends to the track's own channel |
| PORT CONFIG → INPUT FROM | USB or MIDI+USB | notes and CCs arrive over USB |
| PORT CONFIG → RECEIVE NOTES, RECEIVE CC/NRPN | ON | |
| PORT CONFIG → OUTPUT TO | USB or MIDI+USB | so DT Track's knobs follow the Digitakt's encoders |
| PORT CONFIG → PARAM OUTPUT | CC | |
| PORT CONFIG → ENCODER DEST | INT+EXT | |
| PORT CONFIG → OUTPUT CH | TRK CH | so an encoder's CC says which track it belongs to |
| PORT CONFIG → TRIG KEY DEST | INT | trig keys must not come back as notes |

## Pages

**MAIN**

| Control | What it does |
| --- | --- |
| Source | Main, Track 1–16, Delay, Reverb, Chorus or Input (the Digitakt's Overbridge pairs) |
| Volume | Output gain, dB |
| Extra | Safety latency on top of the automatic minimum, ms (default 4). Raise it if you hear clicks. All instances use the largest Extra any of them has |
| Transpose | Semitones added to notes from the MPC track. Note 60 plays the sample at its own pitch |
| Mute | Mutes the track in the Digitakt itself (CC 94) |
| Read | Reads the sample names from the Digitakt again (press it after changing a sample or kit there) |

Below them, two lines of text: whether the Digitakt is connected, and the name of the sample on the track.
The names are read when the Digitakt connects, when Source changes and on Read, never on their own while
playing: each read makes the Digitakt's LEDs lag behind its sound for a moment.

Then one page per Digitakt section, as on the Digitakt: a small picture on top, four knobs at the bottom
(on a Live III the four Q-Links turn them). The pictures change only when a knob turns.

| Page | Knobs | Picture |
| --- | --- | --- |
| SRC | Tune, Start, Length, Level | a stylised waveform (not the real sample) scaled by Level; a bar under it marks the Start-Length window; Tune as a number |
| FLTR | Freq, Reso, Env Depth, F.Decay | the filter's response curve (lowpass-shaped) and the filter envelope's shape |
| AMP | Attack, Decay, Pan, Amp Vol | the MPC's own envelope (its points can be dragged with a finger), Pan as a dot, volume as a bar |
| FX | Delay, Reverb, Chorus, Drive | three send bars and the drive curve |
| LFO1, LFO2, LFO3 | Speed, Depth, Destination, Wave | the LFO's wave: its shape, depth (and sign) and 1, 2 or 4 periods by Speed |

Reso, Start and Length are the Digitakt's knob F of the filter and knobs E and F of the source: what they do
depends on the filter type and the machine (for example Feedback on the comb filter, Slice on the slice machine).

### How the controls behave

- Notes from the MPC track (pads, keyboard, the MPC sequencer) play the Digitakt track on its own channel. Only
  notes: CCs, pitch bend and aftertouch on the MPC track are not passed on. Held notes are released when Source or
  Transpose changes, when the transport stops and when DT Track is removed. For Main, Delay, Reverb, Chorus and
  Input there is no track to play: no MIDI goes out.
- A control sends its CC only when you turn it (or MPC automation moves it). Loading a project, a preset or a
  program, or changing Source, sends nothing: the Digitakt keeps its sound until you touch a control.
- DT Track cannot read the Digitakt's current settings, so a control may jump the first time you turn it.
- Turning the Digitakt's own encoders moves DT Track's controls to match.
- Changes made this way live in the Digitakt's current pattern only, as with its own knobs: reloading the pattern
  brings back the saved sound.

## What works and what does not

- Works: per-track audio inside the MPC, 48 → 44.1 kHz with clock-drift tracking, several instances,
  reconnect when the Digitakt reappears, 5 ms fades on start, resync and Source change.
- Latency: about 9.5 ms to the plugin at block size 128 (more at bigger MPC block sizes), plus the MPC's output.
  A pad played on the MPC is heard with that delay plus the USB MIDI trip (a few ms).
- CPU: about 8 % of one core for the USB thread, whatever the number of instances; each instance is negligible.
- Instances share one read timeline so they stay sample-aligned. Checked on the Mac only. Known weak spot: an
  instance added while it runs earlier in the host cycle than the ones already playing may stay one block
  (about 3 ms) behind; re-adding it fixes it. Only matters when summing correlated sources (Main plus a track).
- Not checked on the hardware yet (2026-11-25): MIDI to the Digitakt, every CC number, the encoder follow, the text
  lines. See `../../docs/MORNING-2026-11-25.md`.
- Not done: sending audio to the Digitakt, other Overbridge devices.

On the MPC, `/tmp/dttrack-status.txt` (audio) and `/tmp/dttrack-midi.txt` (MIDI, sample names) show what is going on.

Details and measurements: `../../docs/feasibility.md`.

## Development

- Build: `python3 deps/mpc-plugin-sdk/tools/build.py plugins/DTTrack`, then `tools/check_undefined.sh`.
- Mac tests: `plugins/DTTrack/tests/run.sh`.
- Skin: `python3 tools/make_skin.py` (macOS) after changing the parameters or the art (`tools/dt_art.py`); then `python3 tools/test_skin.py` and `python3 tools/test_art.py`.

## Licence

GPL-3.0-or-later. Uses Overwitch by David García Goñi and others (engine code MIT, the rest GPL-3.0). The
libusb header is LGPL-2.1; the MPC's own libusb is loaded at run time. The ALSA loader comes from Third Planet
(same author). The Elektron SysEx codec follows Elektroid's description of the protocol.
