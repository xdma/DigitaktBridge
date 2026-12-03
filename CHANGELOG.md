# Changelog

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
