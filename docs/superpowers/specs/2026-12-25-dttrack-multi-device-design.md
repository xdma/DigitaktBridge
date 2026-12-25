# DT Track 1.5: several Overbridge devices at once

Date: 2026-12-25. Branch `feat/multi-device`. Tasker T-2549. Approved by Dima 2026-12-25.

## Goal

DT Track plays one device even with two plugged in. A Rytm MKII beta tester wants a Rytm and a Digitone II together.
As many devices as someone plugs in and their MPC can carry should work, with no limit of ours at one.

"One device" is in our code, not in the USB engine: `findDevice()` takes the first unit found, and the ring, the clock
model, the `Timeline`, the MIDI connection and the recorder's take exist once per process. Overwitch's engine has no
global state and hands our own pointer (`o2h_audio`) to the write callback, so `ow_engine.cpp` stays as generated.

## Decided by Dima

- The device is chosen with a **DEVICE** button on MAIN.
- When the project's device is not there, DT Track **stays silent and waits** for it.
- **Two units of the same model** are supported from the start.
- Two Digitakts cannot be connected to the MPC right now: code first, the check on the MPC is mandatory before a release.

## Approaches

1. **Chosen:** one plugin, one connection per device, each DT Track instance plays one device.
2. A plugin per model. Quicker, but two units of one model are impossible, and GLOBAL, ALL and recording are not shared.
3. One instance mixing several devices' tracks. Where MIDI goes is unclear and the screen gets much harder. Not chosen.

## What the user sees

    DT Track   Connected: Rytm MKII 2/2     [DEVICE]
    MAIN       MIDI: BD
    [BD][SD][RS/CP][BT][LT][MT/HT]...       [READ]

- A tap on DEVICE takes the next connected device. The old one fades out in 5 ms, its notes are released, no knob sends.
- DEVICE shows only when there is something to switch to: two or more devices, or the wanted one missing while another
  is connected. With one device the screen is as before.
- A new instance takes the first device and **remembers** it. It never moves to another by itself.
- Wanted device missing: "Rytm MKII not connected", silence, no MIDI. When it appears the instance plays again.
- Two units of one model: "Digitakt II A 1/2", "Digitakt II B 2/2".
- A unit of the same model with another serial (someone else's project, a replacement) is accepted unless an instance that
  wants exactly that unit holds it.
- The MPC refuses the USB stream: "Rytm MKII: USB refused". The other devices keep playing.

## Design

**Units (`units.h`, `usb_scan.h`; pure, `tests/test_units.cpp`).** The scan reads `/sys/bus/usb/devices` (model, bus,
address, serial, port path) instead of asking libusb; its root is an argument, so the Mac tests use a fake tree. A unit's
identity is its model and serial; an empty, repeated or placeholder serial ("000000000001", a first Digitakt's) is
replaced by the port path. `resolve()` maps instances
to units: exact matches first, then the same model, else none.

**Bridge (`bridge.*`, `reader.h`).** One `struct Unit` per device: ring, model, `Timeline`, state, error, `ow_context`. Eight
places; a ring (about 2.8 MB) is allocated on first use and never freed. The accessors take a unit index. One manager
thread watches the engines every 100 ms, scans USB every second and starts what is missing; one unit's failure does not
touch the others, and a failed start is retried every 10 s while others stream. `sharedTarget()` stays process-wide so
every device has the same latency. Doubled sources are looked for within a unit. `kBlocksPerTransfer` stays 24. 64
instances instead of 32 (a Digitakt II and a Digitone II have 42 sources).

**MIDI (`midi.*`, `alsa_dl.*`).** `Worker` keeps its one thread and gets a `Connection` per unit (ALSA client, SysEx, sample
names). A unit's port is found by its USB address, not by name: `/proc/asound/cardN/usbbus`, then sequencer client
`16 + 4 * N` (seen on the MPC for cards 0 and 1; not yet with an Elektron unit). `OutEvent` carries the unit, so a
note-off queued before a switch reaches the old one. Inbound CCs reach only that unit's instances. This closes T-1810.

**Plugin and screen (`DTTrack.cpp`, `status_text.h`, `tools/make_skin.py`, `tools/dt_art.py`).** Two parameters at the end:
`Device` (a press, 95) and `Devices` (shows the button, 96). The wanted unit is saved in the extra state (version, model,
identity); an old project without it takes the first device. A switch fades the pads out through `StreamReader`'s weights,
then changes the unit, releases the notes and rebaselines the controls. `Status` becomes a serial, like `Rec Line`.

**Recorder (`recorder.*`).** Start, end and read position per unit; one take, one folder. A take that spans devices
prefixes its files (`DT2 T01 Kick.wav`, `AR T03 RS_CP.wav`). A lost device ends only its own files. Files start together,
but each device has its own clock: estimated from short measurements of the two Digitakts, about 1 ms apart after 50 s.

**BUILD, messages, report (`mpc_link.*`).** New tracks inherit the template's device through the extra state. Names tell
similar devices apart (`DT2 3`, `DT1 3`). "Connected" and "USB connection lost" per device; one block per unit in
`/tmp/dttrack-status.txt` and `/tmp/dttrack-midi.txt`.

Not included: MIDI for the Digitone II, chromatic play on the Rytm (T-2548), the Rytm's level (T-2547), Tonverk.

## The main risk

Nobody has measured two streams at once on the MPC. By the Digitakt II's descriptors a device takes about 30 % of the
periodic traffic USB 2.0 allows, so about three fit on one bus. That is arithmetic, not a measurement. CPU: about 8 % of
one core of eight per device.

## Checks

On the Mac at every step: `tests/run.sh`, `build.py`, `tools/check_undefined.sh`, `host_sim ... test`, `tools/test_skin.py`,
`tools/test_art.py`.

On the MPC, before any release:

1. Before installing the plugin: `probes/dtrec`, two copies at once, a Digitakt II and a Digitakt 1: rate, gaps, USB errors,
   CPU. If two streams do not run, there is no release and the design is reopened.
2. One device: as 1.4.0, on each Digitakt.
3. Two devices: audio, notes, knobs both ways, DEVICE, BUILD, recording, 30 minutes without new underruns or resyncs.
4. One cable pulled: the other plays without clicks, the first comes back. A project saved and loaded without one.
5. The same through a USB hub.

Cannot be checked here: a Rytm with a Digitone II (a tester can), two units of one model. The release says so.
