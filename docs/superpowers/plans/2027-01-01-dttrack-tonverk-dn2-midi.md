# Tonverk and Digitone II MIDI Implementation Plan

**Goal:** DT Track plays a Tonverk (audio, notes, knobs) and sends notes and knobs to a Digitone II.

**Spec:** `docs/superpowers/specs/2027-01-01-dttrack-tonverk-dn2-midi-design.md`. Executed natively, in one session.

## Global constraints

- `ow_engine.{cpp,h}` are generated: change `tools/port_engine.py`. `kBlocksPerTransfer` stays 24.
- Device numbers, parameter indices and status codes are append-only (saved projects hold them).
- Display texts: ASCII, at most 31 characters. No system file of the MPC is touched.

## Review focus

- A Tonverk packet with a counter in its header (OS 1.5) and without (1.4.x): same audio.
- A Tonverk stopped or unplugged with transfers in flight: nothing used after it is freed.
- Two Tonverks: neither's packet sizes follow the other's clock.
- A Digitone II must never get CC 58-63, or any Digitakt II number.
- A Tonverk without a MIDI port: audio plays, knobs hidden.

## Tasks

- [ ] **1. Engine.** Sources at 2412fe6 in `third_party/overwitch`, `port_engine.py` adapted, delay line per engine, safe stop.
  Test: `tests/test_engine_v3.cpp` with a fake libusb (`tests/fake_usb/`), run by `run.sh` under ASan: channels and levels, both header kinds, a bad
  packet, two engines with different clocks, stop with transfers pending. Also the version 2 path: one block decoded.
- [ ] **2. Devices.** `device.h`: `kTonverk`, `tv::toCanonical`, `tv::kPairs`, `defaultPicks(Device)`, `midiOptional(Device)`; the Digitone II is no longer audio
  only. `usb_scan.h` pid 0x0b2a, `tv_desc.h`, `units.h` tag "TV", `bridge.cpp`. Test: every `Device` through every helper.
- [ ] **3. Controls.** `cc_params.h`: `Def::dn2`, `Def::tv`. Test: each control's number on both; no LSB.
- [ ] **4. Names and status.** `status_text.h`, `mpc_link.cpp`, `recorder.cpp`: Bus 1-4, Send 1-3; `kConnectedDn2`, `kConnectedTonverk`; audio only when a
  `midiOptional` device has no port.
- [ ] **5. Plugin and skin.** Display parameters `Tonverk` (98) and `Digitone II` (99); `make_skin.py`, `dt_art.py`, `test_skin.py`.
- [ ] **6. Verify.** `tests/run.sh`, `build.py`, `check_undefined.sh`, `host_sim test`, skin tests.
- [ ] **7. Docs and version.** README, CHANGELOG, feasibility step 19, 1.6.0-beta.1. Then the MPC check with Dima, then his go for the release.
