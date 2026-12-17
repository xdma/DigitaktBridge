# DigitaktBridge

DT Track: a plugin for the Akai MPC Live III (MPC OS 3.10.1+) that plays the Digitakt II's separate tracks live over
USB (Overbridge), so each Digitakt track gets its own MPC effects chain. Built with the official MPC Plugin SDK on
top of Overwitch's Overbridge engine. Moved out of `~/develop/akai-plugins` on 2026-11-24.

## Talking to Dima

Chat in Russian. Code, comments, commits and docs in English.

## Layout

- `plugins/DTTrack/` — the plugin (SDK project).
- `deps/mpc-plugin-sdk/` — official SDK, git submodule pinned to a commit. Do not edit; update by moving the pin.
- `third_party/overwitch/` — Overwitch sources (`SOURCE.txt` has the commit). `tools/port_engine.py` turns
  `engine.c`/`engine.h` into `plugins/DTTrack/src/ow_engine.{cpp,h}`; never edit the generated files.
- `probes/` — on-device test programs (`dtrec`, `dthost`, built by `probes/build.sh`), USB descriptors,
  `analyze_rec.py`.
- `shim/` — header stand-ins for the probes.
- `docs/feasibility.md` — everything measured so far. Read it first.
- `vendor/` — git-ignored reference checkouts (upstream Overwitch, libusb), never a build dependency.

## Working with the SDK

- Read `deps/mpc-plugin-sdk/AGENTS.md`. The SDK's `mpc-plugin-*` skills are symlinked into `.claude/skills/`.
- Path mapping: SDK paths `tools/…`, `framework/…`, `docs/…`, `examples/…`, `templates/…`, `ui-kit/…`,
  `schemas/…`, `.sdk-tools/…` → prefix with `deps/mpc-plugin-sdk/`. `plugins/<Name>` stays `plugins/<Name>`.
- Build: `python3 deps/mpc-plugin-sdk/tools/build.py plugins/DTTrack`, then `tools/check_undefined.sh`
  (build.py does not catch undefined symbols, and the MPC would fail to load the plugin).
- DT Track's skin is `plugins/DTTrack/skins/`, written by `python3 tools/make_skin.py` (macOS: text via
  `tools/text_masks.swift`) from `tools/dt_art.py`; build.py copies it. Re-run after changing parameters or art,
  then `tools/test_skin.py` and `tools/test_art.py`. MPC skin facts (no Text labels, no label over a button,
  images not scaled): `docs/feasibility.md` step 11.
- Mac unit tests: `plugins/DTTrack/tests/run.sh`.
- Test: `deps/mpc-plugin-sdk/.sdk-tools/host_sim plugins/DTTrack/build/native/dt-track.dylib test --wav plugins/DTTrack/build/test.wav`.
  On the Mac the plugin is silent (no Overbridge there); the real path is tested on the MPC with `dthost`.
- Install: `python3 deps/mpc-plugin-sdk/tools/mpc_remote.py <ip> add plugins/DTTrack --drive 1 --yes --no-color`.
  The MPC only rescans plugins when its app restarts; `restart --yes` only after Dima agrees (unsaved work is lost).
- Manufacturer name: **Shostak**. Part of the plugin identity; never change it.
- Never run `tools/mpc_firmware.py`. Never modify MPC system files.

## Hardware facts

- MPC Live III on the LAN, IP changes (seen 192.168.1.23, .27, 192.168.31.141); the MPC Remote app's Host field
  shows the current one. SSH as root without password in developer mode. Install to the internal drive
  (`--drive 1`, `/nvme`); the USB drive is noexec.
- On-device test folder: `/nvme/DigitaktBridge-probe/`. Plugin status file: `/tmp/dttrack-status.txt`.
- Digitakt II on the MPC's rear USB-A port, USB CONFIG = Overbridge. 42 output channels at 48 kHz; the MPC runs at
  44.1 kHz. DT Track also supports the first Digitakt (Dima has one too): 12 channels, mono tracks, own CC
  numbers (`plugins/DTTrack/src/device.h`, `docs/feasibility.md` step 12). Digitone II: audio-only beta (1.2.0-beta.1),
  merged into `main`, untested on a Digitone II (no unit here; `docs/feasibility.md` step 15).
- **Never lower the Overbridge blocks per transfer below 24** (`bridge.h`). With 8 or 6 the Digitakt's USB audio
  crashed (host→device timeouts, then silence) and only a power cycle of the Digitakt recovered it.

## Licence

GPL-3.0-or-later (Overwitch is GPL-3.0; its `engine.c` is MIT).
