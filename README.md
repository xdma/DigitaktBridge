# DigitaktBridge

**DT Track** plays the Digitakt II's separate tracks live on an Akai MPC Live III, over USB (Overbridge). Put one
instance on an MPC plugin track for each Digitakt track you want and give each its own MPC effects.

Status: working prototype. Two instances played inside the MPC with MPC effects, clean, about 9.5 ms to the plugin
at block size 128, about 8 % of one CPU core for the USB thread.

- `plugins/DTTrack/` — the plugin; how to use it is in its README.
- `docs/feasibility.md` — how it works and everything measured on the hardware.
- `third_party/overwitch/` — the Overwitch sources the engine is generated from (`tools/port_engine.py`).
- `probes/` — on-device test programs (`probes/build.sh`), USB descriptors, `analyze_rec.py`.
- `tools/` — `port_engine.py`, `check_undefined.sh`.

## Build

```bash
git submodule update --init
```

```bash
python3 deps/mpc-plugin-sdk/tools/build.py plugins/DTTrack
```

```bash
tools/check_undefined.sh
```

## Licence

GPL-3.0-or-later. Uses [Overwitch](https://github.com/dagargo/overwitch) by David García Goñi and others.
