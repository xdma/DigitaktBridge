---
name: mpc-remote-screen
description: Use when you need to see or operate the real MPC's touch screen from this Mac - checking how a plugin skin (TUI.json) renders on the device, a missing tab, a wrong layout or Q-Link focus rectangle, whether an animation runs, loading a plugin on a track, or any "look at the MPC yourself" request - instead of asking Dima to describe or photograph the screen.
---

# MPC remote screen

The MPC Live III shares its 1280 x 800 screen with the Mac app **MPC Remote Screen Viewer**
(bundle id `com.inmusicbrands.remotescreenviewer`, closed source, no command line and no API).
Drive the app with the background computer-use tools (`mcp__computer-use__app_*`): they do not
take the screen or the focus away from Dima.

## Before you start

- Dima connects the viewer and types the MPC password himself. Never type it and never look
  for another way in (the MPC's web server on port 80 answers 401; leave it alone).
- `request_access` for "MPC Remote Screen Viewer" once per session.
- First `app_screenshot`. The window title must read `Remote Screen - MPC (1280x800)`. If the
  window shows the Host field with a Connect button, the viewer is not connected: ask Dima.
  If the app is not running, `open_application` starts it, but it does not reconnect by
  itself: the host and password are Dima's to enter. After an MPC app restart a running,
  connected viewer does reconnect on its own.
- The status bar must show a red `CONTROL` badge (bottom right, before the fps figures). If it does not, click the toolbar
  button titled "Control".
- Dima may be using the MPC. Say what you are about to press before a series of presses.

## Quick reference

| Need | Do |
|---|---|
| Look at the screen | `app_screenshot` (`scale: 0.5` is enough to navigate) |
| Read small text | `app_zoom` on the region |
| Touch the MPC screen | `app_click` at the point in the last `app_screenshot` |
| Swipe or drag a control | `app_drag` with `coordinate` and `to_coordinate` (a multi-point `path` is refused) |
| Exact pixels, 1280 x 800 PNG | `app_click` the toolbar button titled "Screenshot" by `element_index`, then `collect.sh` |
| Measure an animation | `app_click` the toolbar button titled "Record", wait, click it again, then `collect.sh` |
| Force a full repaint | `app_menu` View > "Refresh Screen" |
| Screen update rate, round trip | right end of the status bar (fps, kbit/s, ms); it showed 9 fps for a 32 Hz animation, so it is the stream's rate, not proof of the MPC's own redraw rate |

`bash .claude/skills/mpc-remote-screen/scripts/collect.sh <scratchpad dir>` moves the saved
files off Dima's Desktop, crops the plugin tab area (1280 x 628 from y = 110) out of each
PNG and prints redraw statistics for each recording. Run it after every save so nothing is
left on the Desktop. It takes every `Remote Screen *` file found there, older ones included.
It needs the sandbox bypass (the Desktop is outside the project).

## Rules that are easy to get wrong

- **Take a fresh `app_screenshot` right before every click or drag.** Dima moves and resizes
  the viewer window while he works, and the picture rescales with it; coordinates from an
  older capture then land in the wrong place without any error.
- **Look in a separate call after a press.** The picture arrives about 0.3 s late. A
  screenshot in the same `app_batch` as the click shows the old screen. Click, then call
  `app_screenshot` on its own; if it still looks unchanged, take one more before deciding the
  press failed.
- **Clicks report "unverified".** The picture is one canvas with no accessibility elements,
  so every click is delivered as raw input. That is normal; the next screenshot is the proof.
- **A click can be refused** with "cannot be clicked while ... is in the background". Take a
  fresh `app_screenshot` and send the same `app_click` once more. If it is refused again,
  tell Dima and ask him to bring the viewer window forward; do not switch to full-screen
  control for this.
- **Taps can stop reaching the MPC** while the picture keeps updating and the `CONTROL` badge
  stays on (seen once after an MPC app restart: the Add Track dialog and the plugin tabs
  ignored every tap). Toggling the Control button did not help. Ask Dima to do the step on
  the unit, or to disconnect and reconnect the viewer.
- **Tap a control on its name to focus it.** A tap on the name label selects the control and
  its Q-Link bank without changing the value. A tap or drag on the bar or knob changes it.
- **Window coordinates are not MPC pixels.** The viewer scales the picture to its window.
  Click what you see in the screenshot. For measuring positions and sizes against `TUI.json`
  bounds use the saved PNG: a tab's `y = 0` is row 110 of the PNG.
- **Press toolbar buttons by `element_index`, not through the menu.** The buttons are listed
  in the `app_screenshot` element summary (Control, Scale, Device info, Screenshot, Record).
  File > "Save Screenshot..." reports success but sometimes saves nothing. If the summary
  lacks the buttons, take a fresh `app_screenshot`, or find one with `app_ax_find`
  (`title_contains: "Screenshot"`). The status bar confirms with `Saved screenshot: <path>`.
- **`app_menu` lists need a title.** `list: "File"` and `list: "View"` work; the top level is
  Apple, MPC Remote Screen Viewer, File, View.
- **Stop Recording opens the video in QuickTime Player.** Mention it to Dima; do not record
  more often than needed. The file is Motion JPEG and holds only frames that changed, so
  frames per second in the recording is the MPC's real redraw rate for that screen.
- **What cannot be done from here:** hardware buttons, pads and the Q-Link knobs. Touching a control that has the `Q-Link` action
  selects its bank, which is enough to see the focus rectangle. For anything else on the
  panel, ask Dima. Audio reaches the viewer only when Share Audio is on in the MPC's
  Preferences > Enhancements; a recording then carries the sound, but you cannot listen to it
  directly: extract it with ffmpeg and analyse the samples.
- **Do not** save, close or load projects, change Preferences, disconnect the viewer or
  restart the MPC app without Dima's yes. Loading a plugin on the current track replaces that
  track's instrument: check the project is one Dima does not mind changing.

## What the screen costs (CPU per thread)

The viewer cannot show the MPC's CPU load per thread. `scripts/threads.sh` reads it from
`/proc` over SSH and writes nothing on the MPC:

```
ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o BatchMode=yes root@192.168.1.23 'sh -s 6' < .claude/skills/mpc-remote-screen/scripts/threads.sh
```

It prints percent of one core per thread over 6 seconds. `MPC 3 Main` is the screen thread.
Compare two runs with the same screen open (animation off, then on); the difference is the
cost. Reference from the UI spike: 18 % idle on a plugin tab, 27.5 % with about 640 parameter
notifications per second. The project rule is "only `mpc_remote.py` on the MPC": this command
is an exception Dima allowed for measuring; ask him before using it in a new session. The MPC
has BusyBox tools (`head -n 12`, not `head -12`).

## Developer Mode on the MPC

With Developer Panel on (Preferences > Enhancements) the mode menu gets a DEVELOPER tile on
its second page. Its bottom tabs open small menus:

| Tab | Items | Use |
|---|---|---|
| SHELL | root shell with an on-screen keyboard | Do not type here; anything it does is unlogged and unreviewed. Use the commands Dima has allowed over SSH instead |
| SYSTEM | dmesg, journalctl, Services | Read the MPC's logs after a plugin fails to load or its tabs do not appear |
| RESOURCES | Resources, Voice info, External Plugins | Resources: CPU per core, memory, disks, temperatures. External Plugins: the installed plugins with Info and Show plugin.json |

- The External Plugins gear menu also has **Delete**, and the bottom bar has **RESTART**.
  Never press either without Dima's yes.
- Resources shows load per core, not per thread, and only while that screen is open, so it
  cannot measure what a plugin's own screen costs. Use `threads.sh` for that.

## Opening a plugin's screen

1. Reach the instrument browser (the INSTRUMENTS grid). Third-party plugins are plain grey
   tiles with the plugin name, after the factory instruments; use the arrow at the right edge
   for the next page.
2. Tap the plugin's tile, then EDIT INSTRUMENT at the bottom right.
3. The plugin's tabs appear along the bottom edge; tap a tab name to switch. No tabs at all
   means `TUI.json` failed to parse (see the `mpc-plugin-troubleshoot` skill).

After installing a new build with `tools/mpc_remote.py` and restarting the MPC app (Dima's
yes needed), the viewer reconnects by itself; wait for the picture, then repeat these steps.
The MPC reopens in the mode it was in. From DEVELOPER there is no on-screen way back to the
mode menu: ask Dima to press MENU on the unit. Other ways around the screen:

- the small handle at the top centre, dragged down, opens the toolbar (tempo, Automation
  mode, metronome); drag it back up to close;
- in Track Edit a double tap on the TRACK field opens Track Settings, whose `-` and `+`
  buttons step to the previous and next track. DELETE TRACK is next to them: do not touch it.

