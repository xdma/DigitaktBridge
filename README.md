# DT Track

**DT Track** is a free, open-source plugin for the **Akai MPC Live III** that plays an **Elektron Digitakt**'s
separate tracks live over one USB cable, in Overbridge mode, with no computer. Put one DT Track on an MPC plugin
track for each Digitakt track you want, and each one gets its own MPC effects chain.

- Works with the **Digitakt II** (16 stereo tracks, plus Delay, Reverb, Chorus, Main and Input) and the
  **first Digitakt** (8 mono tracks, Main and Input).
- Works with the **first Digitone** (1.5 beta): 4 stereo synth tracks, Main and Input, with notes, chords and knobs.
- Play the Digitakt track from the MPC's pads, keyboard and sequencer, and shape its sound with the Q-Links: the
  plugin's pages mirror the Digitakt's sections (SRC, FLTR, AMP, FX, LFO1–3).
- Turning the Digitakt's encoders moves the plugin's knobs too.
- **Recording**: armed instances write what they play to one WAV file each, from the MPC's Play to
  its Stop, all sample-aligned, to an external drive or the internal one. The MPC itself cannot record a plugin
  track's audio.
- Coming next: the **Syntakt** and the **Analog Heat** (the Overbridge devices the author has to test with).
- **Several devices at once** (1.5 beta): each DT Track instance plays one device, chosen with DEVICE on its MAIN
  page. Two units of the same model work too.
- All instances on a device share its one USB connection. Each device takes about 8 % of one CPU core, and each extra
  instance costs very little.

> **Beta: several devices at once.** DT Track 1.5.0-beta.1 plays every supported device on the MPC's USB together,
> for example a Digitakt II with an Analog Rytm MKII. The author plays a Digitakt II and a first Digitone together on an MPC
> Live III (20 instances). Three devices, or two of the same model, are not tried yet. Details:
> [plugin manual](plugins/DTTrack/README.md#several-devices).

> **Beta: Analog Rytm MKII.** [DT Track 1.4.0-beta.1](https://github.com/xdma/DigitaktBridge/releases/tag/v1.4.0-beta.1)
> plays an **Analog Rytm MKII**'s Overbridge outputs (BD, SD, RS/CP, BT, LT, MT/HT, CH/OH, CY/CB, Main, Input), triggers its
> tracks from the MPC and controls 18 of its parameters. It was built without a Rytm to test on, so it is
> **untested** on one. Settings, limits and what to check:
> [plugin manual](plugins/DTTrack/README.md#analog-rytm-mkii-beta). If you have one, please try it and tell me how
> it went in [Issues](https://github.com/xdma/DigitaktBridge/issues).

> **Beta: Digitone II, audio only.** [DT Track 1.2.0-beta.1](https://github.com/xdma/DigitaktBridge/releases/tag/v1.2.0-beta.1)
> also plays a **Digitone II**'s Overbridge tracks (Main, Track 1–16, Delay, Reverb, Chorus, Input), with
> recording. The author has no Digitone II, but users who tried it report that it works. It is **audio only**:
> no notes, knobs or sample names go to the Digitone II, and the plugin's screen says so. Please tell me how it
> went in [Issues](https://github.com/xdma/DigitaktBridge/issues) or under the video.

Status: **prototype**. It works on the author's MPC Live III with both Digitakts, but it is young: expect rough
edges.

## DT Track 1.3 beta for MPC OS 3.11

- [Download the standalone MPC installer](https://github.com/xdma/DigitaktBridge/releases/download/v1.3.0-beta.1/dt-track-1.3.0-beta.1-mpc.zip)
  · [Release notes](https://github.com/xdma/DigitaktBridge/releases/tag/v1.3.0-beta.1).
- **BUILD → CREATE** makes named, coloured MPC plugin tracks for the sources you select. Sources not already
  covered are preselected; you can change the selection on the pads. Each track gets an independent effects chain.
- **POOL** adds finished WAVs to the project's sample pool. It does not place clips on the timeline or record
  MPC insert effects.
- A **DT Track Diagnostics** launcher and new Sounds / Track Edit artwork are included.
- The new workflow was tested on **MPC Live III, MPC OS 3.11.0.12, and a first-generation Digitakt**. BUILD,
  POOL and the launcher are MPC 3.11 features; see [setup](#install). The
  [stable 1.1.0 release](https://github.com/xdma/DigitaktBridge/releases/tag/v1.1.0) is still available.

## Videos

- [Every Digitakt Track on Its Own Akai MPC Channel — One USB Cable | DT Track · MPC Plugins #01](https://youtu.be/i2bBOnYJtwo):
  what DT Track does, why it exists, setup, per-track effects, a real sidechain, Q-Links, CPU load (first
  Digitakt).
- More on the channel: [youtube.com/@DimaShostak](https://www.youtube.com/@DimaShostak).

## Requirements

- Akai MPC Live III with MPC OS 3.10.1 or later, standalone mode.
- Elektron Digitakt II, or the first Digitakt (OS 1.53+).
- A USB cable from the Digitakt to the MPC's **rear USB-A** port.

## Install

Get the plugin folder `Shostak - VST - DT Track` from the zip on the
[Releases](../../releases) page, or build it yourself (see [Build from source](#build-from-source)).

DT Track goes into the **`VST2 Plugins`** folder at the root of the MPC's **internal drive**:

```
<internal drive>/VST2 Plugins/Shostak - VST - DT Track/plugin.json
<internal drive>/VST2 Plugins/Shostak - VST - DT Track/VST/...
```

Keep the folder name exactly as it is. Use the internal drive: on MPC 3.10 the USB drive is mounted `noexec`, and
a plugin there cannot run. (MPC 3.11 remounts it for plugins: the author loaded a test plugin from a USB drive.)

**Over the network (tested).** With the MPC in developer mode (which starts its SSH server) and on the same
network as your computer, the SDK's `mpc_remote.py` (in this repository's `deps/mpc-plugin-sdk` submodule) copies
the plugin for you, from the downloaded zip or from your own build:

```bash
python3 deps/mpc-plugin-sdk/tools/mpc_remote.py <mpc-ip> add dt-track-1.5.0-beta.1-mpc.zip --drive 1
```

```bash
python3 deps/mpc-plugin-sdk/tools/mpc_remote.py <mpc-ip> add plugins/DTTrack --drive 1
```

`--drive 1` is the internal drive; run `mpc_remote.py <mpc-ip> info` to see the list.

**By hand.** Copy the folder into `VST2 Plugins` on the internal drive with any route you have to it. This is the
standard install for MPC plugins; the author has only installed DT Track over the network so far.

Then, on the MPC:

1. **Preferences → Enhancements (Beta)**: switch on **Enable Enhancements** and **External Plugin Support**.
2. Restart the MPC app (it scans for plugins only on start).
3. Add a plugin track and pick **Shostak – DT Track** under **External Plugins**.

**MPC 3.11 extras (BUILD, POOL, the diagnostics tile).** DT Track installs its own MPC controller script
(`MPC Documents/Devices/DT Track/`) and a launcher (`MPC Documents/Launchers/DT Track Diagnostics/`) on the
internal drive the first time it loads. To use them:

1. **Preferences → Enhancements**: switch on **Unverified Controller Scripts** (the script is not signed by Akai)
   and **Launchers**.
2. The MPC reads scripts only on start or when that switch changes: after the first DT Track load, switch
   Unverified Controller Scripts off and on once (or restart the MPC app).

Without them DT Track works as before; only BUILD and POOL need the script.

To uninstall, delete the `Shostak - VST - DT Track` folder from `VST2 Plugins`.

## Set up the Digitakt

1. **SETTINGS → USB CONFIG = Overbridge**, cable into the MPC's rear USB-A port.
2. **SETTINGS → MIDI CONFIG**: track N on channel N, input and output over USB, PARAM OUTPUT = CC, OUTPUT CH =
   TRK CH, TRIG KEY DEST = INT. The full table and the reasons are in the
   [plugin manual](plugins/DTTrack/README.md#digitakt-settings-for-midi).

## Use

1. On DT Track's **MAIN** page tap the Digitakt sources this instance plays (pads 1–16, MAIN, DELAY, REVERB,
   CHORUS, INPUT; any set, summed).
2. Add MPC insert effects after it, or sends.
3. Repeat on another plugin track for each part you want separate. Example: one instance with the kick, one with
   the hats, one with every other track plus the Delay, Reverb and Chorus returns: each part gets its own MPC
   effects and nothing is doubled.
4. Play the MPC pads on that track to play the Digitakt track; turn the Q-Links on SRC, FLTR, AMP, FX and LFO to
   shape it.
5. To record, use the **RECORD** section at the bottom of MAIN: tap REC on the instances you want (or ALL) and
   press Play on the MPC. Each one writes its own 48 kHz 24-bit WAV file until Stop, all sample-aligned, to
   `DT Track Recordings` on your external drive (DRIVE INT: the internal one). Load the files onto audio tracks
   from the MPC browser. Details: [Recording](plugins/DTTrack/README.md#recording). With **POOL** on (MPC 3.11),
   each finished take also goes straight into the project's sample pool.
6. **BUILD** (MPC 3.11): set up one DT Track track, then tap BUILD on MAIN, pick the Digitakt tracks you want
   their own MPC track for (the ones no DT Track plays yet are picked for you) and tap CREATE. The MPC makes a
   track for each, named and coloured, with this DT Track's settings and its own source. See
   [BUILD](plugins/DTTrack/README.md#build-and-pool-mpc-311).

With several devices connected, tap **DEVICE** at the top of MAIN to choose which one this instance plays. See
[Several devices](plugins/DTTrack/README.md#several-devices).

Every page and control is described in the **[plugin manual](plugins/DTTrack/README.md)**.

## Limits

- Latency: the audio reaches the plugin about 10 ms after the Digitakt, plus the MPC's own output buffer. A pad
  played on the MPC also has the USB MIDI trip on top.
- DT Track cannot read the Digitakt's current settings, so a knob may jump the first time you turn it.
- No audio from the MPC to the Digitakt.
- Digitakt II, the first Digitakt and the first Digitone support audio and MIDI. The first Digitone sends its delay,
  reverb and chorus only inside Main, so its separate tracks come without them. Digitone II support is audio only
  (users report it works; the author has none). Analog Rytm MKII support (audio, notes, most knobs) is untested on that device too.
- Several devices at once is a beta: checked on an MPC with a Digitakt II and a first Digitone. An instance plays one device, not a mix of two.
- Each device has its own clock, so recordings of two devices drift apart slowly (an estimate from
  short measurements of the author's two Digitakts: about 1 ms in 50 s).
- Recordings hold the plugin's output before MPC effects. POOL loads them into the sample pool, not onto tracks.
- BUILD and POOL need MPC 3.11 and its Unverified Controller Scripts switch. Undoing a BUILD takes about three
  Undo steps per track made.

## Build from source

macOS or Linux with Python 3.9+; the SDK's build tool explains what toolchain it needs.

```bash
git clone --recurse-submodules https://github.com/xdma/DigitaktBridge
```

```bash
python3 deps/mpc-plugin-sdk/tools/build.py plugins/DTTrack
```

```bash
tools/check_undefined.sh
```

The plugin folder lands in `plugins/DTTrack/build/`. `check_undefined.sh` catches undefined symbols, which the
SDK's build does not, and which would stop the MPC from loading the plugin. Mac unit tests:
`plugins/DTTrack/tests/run.sh`. On the Mac the plugin is silent (no Overbridge there).

## How it works

The MPC runs Linux, and the Digitakt's Overbridge USB interfaces are free there, so the plugin opens the Digitakt
itself through the MPC's libusb. The Overbridge engine comes from [Overwitch](https://github.com/dagargo/overwitch);
the Digitakt streams at 48 kHz, the MPC runs at 44.1 kHz, so DT Track converts the rate and tracks the clock
drift between the two boxes, separately for each device. MIDI goes straight to the device's USB MIDI port, bypassing
the MPC.

Everything measured on the hardware along the way is in [docs/feasibility.md](docs/feasibility.md).

## Repository

- `plugins/DTTrack/`: the plugin (MPC Plugin SDK project) and its [manual](plugins/DTTrack/README.md).
- `deps/mpc-plugin-sdk/`: the official [Akai MPC Plugin SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk), a submodule.
- `third_party/overwitch/`: the Overwitch sources; `tools/port_engine.py` generates
  `plugins/DTTrack/src/ow_engine.{cpp,h}` from them.
- `tools/`: skin generator (`make_skin.py`, `dt_art.py`), checks, engine port.
- `probes/`: on-device test programs used during development.
- `docs/`: measurements, design notes and development logs.

## Credits

- [Overwitch](https://github.com/dagargo/overwitch) by David García Goñi and others: the Overbridge engine.
- [Elektroid](https://github.com/dagargo/elektroid): the description of Elektron's SysEx protocol that DT Track's
  SysEx code follows.
- The [Akai MPC Plugin SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk) by inMusic.
- Titillium Web font (SIL Open Font License) for the text baked into the skin.

DT Track is an independent project, not made or endorsed by Elektron or Akai. Elektron, Digitakt and Overbridge
are trademarks of Elektron Music Machines; Akai Professional and MPC are trademarks of inMusic Brands.

## Licence

GPL-3.0-or-later, see [LICENSE](LICENSE). Overwitch's `engine.c` is MIT, the rest of Overwitch GPL-3.0; the
libusb header is LGPL-2.1 (the MPC's own libusb is loaded at run time); the SDK is MIT.
