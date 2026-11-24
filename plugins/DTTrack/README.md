# DT Track

Plays one Digitakt II track live on an MPC track, over USB (Overbridge), so each Digitakt track can get its own
MPC effects. Prototype.

## Use

1. Digitakt II: USB CONFIG = Overbridge, USB cable into the MPC's rear USB-A port.
2. MPC (MPC OS 3.10.1+): Preferences → Enhancements (Beta) → Enable Enhancements and External Plugin Support.
3. Put DT Track on a plugin track (External Plugins). Pick **Source**. Add MPC effects after it.
4. One instance per Digitakt track you want. They share one USB connection.

| Parameter | What it does |
| --- | --- |
| Volume | Output gain, dB |
| Source | Main, Track 1–16, Delay, Reverb, Chorus or Input (the Digitakt's Overbridge pairs) |
| Extra | Safety latency on top of the automatic minimum, ms (default 4). Raise it if you hear clicks |

Starts, resyncs and Source changes fade or crossfade over 5 ms. MIDI is ignored. The Digitakt's USB MIDI keeps working while DT Track runs.

## What works and what does not

- Works: per-track audio inside the MPC, 48 → 44.1 kHz with clock-drift tracking, several instances,
  reconnect when the Digitakt reappears.
- Latency: about 9.5 ms to the plugin at block size 128 (more at bigger MPC block sizes), plus the MPC's output.
- CPU: about 8 % of one core for the USB thread, whatever the number of instances; each instance is negligible.
- Instances are sample-aligned: they share one read timeline and keep the largest Extra any of them asks for
  (so changing Extra on one moves all). Checked on the Mac; to check on the MPC, see `probes/null_test.py`.
- Not done: sending audio to the Digitakt, other Overbridge devices.

Details and measurements: `../../docs/feasibility.md`.

## Licence

GPL-3.0-or-later. Uses Overwitch by David García Goñi and others (engine code MIT, the rest GPL-3.0). The
libusb header is LGPL-2.1; the MPC's own libusb is loaded at run time.
