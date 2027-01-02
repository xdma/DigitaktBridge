# Changelog

## 1.6.0-beta.1 (2027-01-02)

- Added experimental **Elektron Tonverk** support (Tonverk OS 1.4.0 or newer): audio of its 8 tracks, 4 buses, 3 sends, Main
  and Input, notes from the MPC, knobs, recording and BUILD. Made without a Tonverk; no Tonverk hardware verification.
- **Digitone II: notes and knobs.** It was audio only. Chords from the MPC on tracks 1-16, the filter, amp and effect knobs,
  LFO1 and LFO2, both ways. Made without a Digitone II; the MIDI part has no hardware verification.
- The SHOSTAK mark replaces "by Shostak" on the plugin's pages.
- Checked on an MPC Live III with a first Digitakt: audio, notes, knobs, a cable pulled and plugged in again. A Digitakt II and a
  first Digitone were not tried with this version.
- The USB engine follows Overwitch's current version, which knows the Tonverk's newer Overbridge protocol.

## 1.5.0-beta.1 (2026-12-29)

- **Several devices at once.** DT Track opens every supported device on USB. Each instance plays one of them: DEVICE
  on MAIN takes the next one. The project remembers the device; while it is missing the instance is silent and waits.
- Two units of the same model work side by side ("Digitakt II A", "Digitakt II B").
- Notes, knobs and sample names go to the instance's own device, found by its USB address.
- One take records all devices. File names then begin with the device ("DT2 T01 Kick", "AR T03 RS_CP"). A device lost
  during a take ends only its own files.
- BUILD names tell similar devices apart ("DT2 3", "DT1 3"). Up to 64 instances (32 before).
- Projects saved before 1.5 play the first device found, as before.
- **First Digitone:** 4 stereo tracks, Main and Input, notes and chords from the MPC, filter, amp, effect and LFO knobs both
  ways, recording and BUILD. Its delay, reverb and chorus are heard only in MAIN: it has no separate outputs for them.
- Checked on an MPC Live III with a Digitakt II and a first Digitone together: 20 instances for 30 minutes, recording, a
  cable pulled, a project loaded without one of them. Not tried: three devices, two units of the same model.

## 1.4.0-beta.1 (2026-12-25)

- Added experimental Analog Rytm MKII support: audio of its 8 outputs, Main and Input, notes from the MPC, 18 knobs,
  recording and BUILD. Made without a Rytm; no Analog Rytm MKII hardware verification.
- Fixed BUILD sometimes lighting the last new track's pad on the track it was started from (the sound was right).
- While no device is connected, the status line reads "Looking for an Elektron unit".

## 1.3.0-beta.1 (2026-12-18)

- MPC OS 3.11: BUILD creates named and coloured DT Track plugin tracks with independent effects chains.
- POOL imports finished recording WAVs into the sample pool, not the timeline.
- Added the DT Track Diagnostics launcher, Sounds tile and Track Edit icon.
- Fixed a crash on New Project and duplicate playback while a new BUILD instance loads.
- BUILD now reports when the DT Track controller script is missing.

## 1.2.0-beta.1 (2026-12-12)

- Added experimental Digitone II Overbridge audio and WAV recording, without MIDI control.
  No Digitone II hardware verification.

## 1.1.0 (2026-12-04)

- **Recording.** A RECORD section on MAIN: REC records this instance, ALL records every instance that has a
  source on. From the MPC's Play to its Stop each armed instance writes what it plays to its own WAV file
  (48 kHz, 24-bit stereo, cut from the Digitakt's stream), all starting at the same sample:
  `<drive>/DT Track Recordings/<date time>/T01 Kick.wav, ...`.
- DRIVE EXT / DRIVE INT: takes go to the external drive with the most free space (internal if none), or to the
  internal drive.
- The REC line shows the target drive and free space, the running take, then the result (`Saved 5 files`, or
  what went wrong).
- Nothing armed: no extra work and no change in the sound. Recording never adds latency.

## 1.0.0 (2026-12-01)

First public release (prototype).
