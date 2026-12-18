# DT Track 1.3: MPC Link (MPC OS 3.11)

Date: 2026-12-17. Branch `feat/mpc-3.11`. Facts behind it: `docs/feasibility.md` step 16.

## Goal

Use what MPC OS 3.11 opened to third parties to remove two limits of DT Track:

- a plugin cannot create MPC tracks (setting up 8 or 16 DT Track tracks is manual);
- a plugin cannot put its recordings into the project (takes are loaded from the browser by hand).

And make DT Track look and install like a finished instrument.

## What 3.11 gives (measured on the Live III, 3.11.0.12)

- A plugin's own ALSA sequencer port with subscriber capabilities is picked up by the MPC app within a
  second, as a MIDI device named `<client> <port>` ("DT Track Link").
- A Lua controller script (Unverified Controller Scripts enhancement) bound to that port loads, receives
  and sends SysEx on it.
- From the script: `CreateTrack("Plugin")` adds a track and makes it current; `LoadTrack(xtk)` replaces the
  **current** track with the saved one, plugin and state included; `SaveTrack(name, path)` writes the
  template; track names and colours are writable; `mpc.samples.AddSample(path, name)` loads a 48 kHz
  24-bit DT Track take into the pool; every one of these is undoable.

## Design

### The link (plugin side, `link.h` / `link.cpp`)

One per process, shared by all instances, started by the first instance and stopped by the last, like the
USB bridge. Its own thread (never the audio thread) owns an ALSA client "DT Track" with one port "Link"
(read, write, subscribe read, subscribe write). Messages are SysEx `F0 7D 44 54 <kind> <more> <text> F7`
(7D: non-commercial id; "DT"). `<more>` is `1` while a long message continues in the next frame. Text is
7-bit: `%HH` escapes for `%`, `|` and every byte outside 0x20..0x7E; fields are separated by `|`.

| Kind | Direction | Fields |
| --- | --- | --- |
| `H` | plugin → script | protocol, plugin version, device name |
| `h` | script → plugin | protocol, script version |
| `B` | plugin → script | build: the number of tracks to make |
| `N` | script → plugin | next: ready to make one more track |
| `T` | plugin → script | track: name, colour (ARGB) of the next track; the plugin has queued its source |
| `C` | plugin → script | claimed: the new instance took its source (or `C` with an error) |
| `E` | script → plugin | build ended: tracks made, error text (empty when fine) |
| `A` | plugin → script | add to pool: path, name for each take |
| `M` | plugin → script | message on the MPC screen: primary, secondary |

The plugin knows the script is there once an `h` arrived (the script sends one from `OnLoad`, and answers
every `H`).

### BUILD (MAIN page)

Two buttons and a mode. BUILD (under GLOBAL) turns build mode on and off. In build mode the pads (1-16, MAIN,
DELAY, REVERB, CHORUS, INPUT) pick the tracks to make instead of this instance's sources, in turquoise; the
tracks that no instance plays yet are picked when the mode starts. READ's place shows CREATE. The status
line says what to do and how many are picked. Build mode is not saved and ends by itself after a build.

CREATE (pressed on an instance, whose track is then the MPC's current track):

1. The plugin sends `B` with the count. The script saves the current track as
   `<internal>/MPC Documents/Devices/DT Track/template.xtk` and sends `N`.
2. For each picked source, one at a time: the plugin queues the source and sends `T`; the script runs
   `CreateTrack("Plugin")` and `LoadTrack(template, false, false)` (no clips, no arrangement), then
   `ResetTrackChannelStrip` (the template's inserts and sends go), names the track ("DT 3", "DT Delay") and
   colours it.
3. The new instance takes the queued source when its state loads (only an instance constructed after the
   build started), applies it once the MPC's load hold is over (the MPC writes the loaded values again after
   a load), tells the MPC about the changed pads and sends `C`. A queued source not applied when its instance
   goes goes back to the queue.
4. On `C` the script sends `N` for the next one; after the last, or after 5 s without `C`, or when
   `CreateTrack`/`LoadTrack` fails (track or instance limit), it sends `E` and shows the result on screen.

Each track costs about three MPC Undo steps; the docs say Undo works but do not call it one step.
No script: the status line says "BUILD needs the DT Track script" for a few seconds.

Measured with the probe: loading a track does not disturb the running instances (no resync, no underrun);
`ResetTrackChannelStrip` drops inserts and keeps the plugin.

### POOL (RECORD section)

A switch linked across instances like ALL and DRIVE INT, off by default. On: when a take ends, its files
go into the project's sample pool, named `DT <HH-MM-SS> <file name>`. Off by default because the MPC loads
pool samples into memory: 16 armed tracks for 5 minutes is about 1.8 GB.

### Install of the script and the launcher

DT Track carries `dtTrack.ini` and `dtTrack.lua` (and the diagnostics launcher) inside its library. When the
first instance starts it writes them to `<internal>/MPC Documents/Devices/DT Track/` and
`<internal>/MPC Documents/Launchers/DT Track Diagnostics/` if they are missing or differ. The user turns on
**Unverified Controller Scripts** once (Preferences > Enhancements). The release zip carries the same files
for a manual install.

### Diagnostics launcher

A tile "DT TRACK DIAG" in the mode menu (Launchers enhancement, on by default). A BusyBox `sh` script
writes one text file to `DT Track Diagnostics/` on the first external drive (else internal): MPC version,
model, USB devices, ALSA cards and sequencer clients, DT Track's status and MIDI files, installed plugins and
scripts, and the last kernel and MPC log lines about USB and DT Track. For beta testers to attach to an issue.

### Messages on the MPC screen

Via `M`: the Digitakt connected (with its model) and lost; BUILD's result; takes added to the pool.

### Tile and icon

SDK pin moved to release 1.2. `browser_images/soundsmode.png` (270 x 110) and `trackedit.png` (64 x 64) in
DT Track's own look, made by `tools/make_tile.py` (ours).

### Docs

README: installing over the network share (Network SMB File Share, no developer mode), turning on the
script, BUILD, POOL, the launcher. Manual: the new controls. `docs/feasibility.md` step 16: the 3.11 facts.

## Not in this version

- Several outputs per plugin: the MPC 3.11 host still routes only the first pair (Akai's host-behaviour.md).
- The Digitakt as an MPC controller (a script on the Digitakt's own ports): a separate project.
- Placing takes on audio tracks: the scripting interface has no call for it.

## Checks on the MPC

The link with the plugin's own port (not the probe); BUILD on the Digitakt II and the first Digitakt, with
Undo; the template does not keep the wrong source; POOL with a short take; the launcher file; the tile and
icon; install over SMB on a fresh folder; no change in CPU or audio with the link idle.
