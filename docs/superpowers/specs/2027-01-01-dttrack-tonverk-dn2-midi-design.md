# DT Track 1.6: Tonverk, and MIDI for the Digitone II

Date: 2027-01-01. Branch `feat/tonverk`. Approved by Dima 2027-01-01 ("both at once", one beta, 1.6.0-beta.1).

## Goal

Users ask for the Tonverk. The Digitone II is the only supported device without notes and knobs. Both are made blind, as the
Rytm MKII was: from Overwitch, Elektron's manuals and midi.guide. Testers then say what works.

## Approaches

- **Engine.** Chosen: move the whole Overwitch pin (8b7b0a6 -> 2412fe6), which has Overbridge 3. Not chosen: copy only the
  version 3 code, a fork to keep by hand. Cost: every device runs on the new engine, so a Digitakt II and a first Digitone must be
  checked on the MPC before the release.
- **Tonverk's MIDI.** Chosen: notes and knobs, and audio only when it has no MIDI port next to Overbridge (nobody published
  whether it has one). Not chosen: audio only first.
- **One beta or two.** Chosen: one.

## Tonverk

- USB 1935:0b2a, Overbridge 3: isochronous, interfaces 3 (in) and 4 (out), 36 channels out, 2 in.
- Ring layout: Main -> pair 0, Tracks 1-8 -> 1-8, Buses 1-4 -> 9-12, Sends 1-3 -> 17-19, In A/B -> 20. 13-16 are empty. Click &
  Preview is dropped.
- Notes on channels 1-8. Buses get none.
- CCs (manual OS 1.5.2, appendix D): Freq 74, Reso 75, Env Depth 77, F.Decay 71, Attack 83, Decay 85, Pan 10, Amp Vol 89, Tune 16,
  Level 95 (the track's), Delay/Reverb/Chorus = Send 1/2/3 44/45/46, Drive 88, LFO1 102/104, LFO2 105/107. No LSBs. Start, Length,
  LFO wave and destination and LFO3 send nothing and are hidden.
- BUILD picks Tracks 1-8 by itself. Buses only by hand: a track routed to a bus is in both.
- No MIDI port: it plays, the knobs are hidden, the status line says so.
- No sample names, no SysEx.

## Digitone II

- Notes on channels 1-16. CCs (manual OS 1.12, appendix C): Freq 16, Reso 17, Env Depth 24, F.Decay 21, Attack 84, Decay 86, Pan 89, Amp Vol
  90, Delay 30, Reverb 31, Chorus 29, Drive 81, LFO1 102/109/wave 106, LFO2 111/118/wave 115. **No LSBs**: 58-63 are SYN knobs there.
- SRC, LFO3 and the LFO destinations send nothing and are hidden. The destination codes are only derived: a tester must read one.
- No sample names, no SysEx.

## Safety

- The Overbridge 3 code keeps its clock delay line in globals: it moves into the engine, so two Tonverks do not share it.
- Its stop waits for one USB event, then frees six transfers that may still run. In the MPC app that is a crash: cancel and wait.
- No audio within 5 s of a start (the OS 1.5.0 failure): an error and a retry, not "Starting" for ever.

## Not included

NRPN, subtracks, Click & Preview, Tonverk as an audio output, LFO destinations.

## Left to check by users

Everything on a real Tonverk and a real Digitone II. On the Mac: unit tests, a fake USB for the version 3 engine, the skin tests, the simulator.
