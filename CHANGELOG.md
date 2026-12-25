# Changelog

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
