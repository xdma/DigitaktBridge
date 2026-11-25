# DT Track redesign: new look without pictures, several sources per instance (design, 2026-11-25)

## Intent

Two changes Dima asked for on 2026-11-25.

1. **A new look.** Dima dislikes the picture views added earlier today (film strips of filter curves, LFO waves,
   envelopes, send bars) and the ~124 MB of MPC shared memory they take (shared memory is also the MPC's sample
   memory). They go. The section pages stay, knobs only, but DT Track gets its own look: its own knobs instead of
   the SDK UI kit's, an original abstract background on every page in the spirit of the posters Elektron puts in
   its boxes (flat geometric shapes, op-art lines, a limited palette; no Elektron artwork copied), the title
   "DT Track" on screen and a small "by Shostak". MAIN, which Dima finds primitive, is redone in the same style.
2. **Several sources per instance.** Today an instance plays one Overbridge pair (Main, Track 1-16, Delay, Reverb,
   Chorus, Input). Dima wants each instance to play any set of them, summed. Example: instance A = Track 1,
   B = Track 5, C = every other track plus the Delay, Reverb and Chorus returns, so each track gets its own MPC
   effects where it matters and nothing is doubled (putting Main on C would double tracks 1 and 5).

## Goals

- Pages MAIN, SRC, FLTR, AMP, FX, LFO1, LFO2, LFO3 (8 tabs, as now). Each section page: a background picture and
  one row of four knobs at the bottom (the Q-Link bank), exactly the knobs of today.
- **Knob** (Dima's pick from mockups): a dark ridged cap with a white dot, turning with the value, inside a ring of
  15 dots that light up to the value (bipolar knobs light from the centre). The dots take the page's accent
  colour (Dima: "B, colour of each page's background").
- **Backgrounds** (Dima's pick): two families, alternating over the pages, each page its own variation and accent:
  "geometry" (big flat circles, half-circles, tilted bars; rust, cream, teal, yellow) and "lines" (op-art: thin
  cream concentric, wavy or diagonal lines plus one solid shape). Dima rejected the soft colour-field style.
- "DT Track" top left, the page name under it, "by Shostak" small at the bottom right.
- **MAIN** (Dima's pick, layout A of the mockups, "closer to the Digitakt"): two rows of eight track pads 1-16 like
  the Digitakt's trig keys, under them a row MAIN, DELAY, REVERB, CHORUS, INPUT; MUTE and READ at the end of the
  track rows; the status line and a second line at the top next to the title; the bottom row = four knobs
  Volume, Extra, Transpose, MIDI (the Q-Link bank); a narrow decoration column at the right.
- **Source set**: each pad is an on/off; everything on is summed at unity gain. Volume sets the level.
- **MAIN is exclusive** (Dima): turning MAIN on turns every other source of that instance off; turning any other
  source on turns MAIN off.
- **MIDI** (Dima's pick): a new choice on MAIN, **Auto / Off / Track 1-16**. Auto = the one Track that is on, if
  exactly one Track (1-16) is on (the returns and Input do not count); otherwise no MIDI. Off = no MIDI. Track N =
  that track, whatever is on. Everything MIDI goes to that one track: notes from the MPC track, Transpose, the
  Q-Link CCs, the follow of the Digitakt's encoders, Mute (CC 94), and the sample-name line.
- **Duplicates across instances are allowed** (the MPC cannot stop it), but the status line warns, e.g.
  "Connected · Track 5 also on another DT Track".
- **Input** is a normal toggle.
- **Old projects keep working**: an old project's single Source becomes a set of that one source; the pictures'
  hidden parameters stay as inert placeholders.
- Shared memory far below the 124 MB of today (target: under 45 MB, measured on the device).

## Non-goals

- Mixing levels per source inside one instance (one Volume per instance; use two instances for two levels).
- Putting the source toggles on Q-Links or in automation (they are touch only, not automatable).
- Showing on the pads which tracks other instances play (only the status line warns).
- Copying Elektron's poster artwork or any Akai graphics.
- New Digitakt controls.

## Anti-goals

- An old project that loads with a different sound, or with sources lost.
- A knob turn that silently changes the sound of a track the user did not pick for MIDI.
- Every tap on a pad triggering the Digitakt's 260 ms SysEx sample-name read (its LEDs lag while it runs).
- Clicks when sources are switched while playing.

## Constraints

- **Parameter order is append-only** (projects exist with parameters 0-41; Q-Link maps, skin bindings and
  recorded automation use indices). State itself is saved by parameter id (`mpc_plugin.h` `internalSaveState`),
  in index order, and loaded in chunk order; ids missing from a chunk keep their current value.
- `parameterChanged` (`mpc_plugin.h:353`) is called synchronously from every `set`/`setNormalised`: during a chunk
  load (host dispatcher/UI thread), from the host's `setParameter` (any thread, assume the audio thread too),
  from `setProgram`, and from the plugin's own `set()` in `process()`. Only atomic stores in it; no allocation.
- Skin facts measured on the Live III (MPC OS 3.10.1) in the spike of 2026-11-25 (`spike/dttrack-redesign`,
  to be written up as `docs/feasibility.md` step 11):
  - an `Image` (`Regular`) is drawn at its **native size**, not scaled to its bounds: backgrounds are 1280 x 628;
  - a `Label` of type `Text` does **not render** at all; `Name` and `Value` labels do;
  - any `Label` over a `Button` swallows the touch (also inside a custom component, with or without a Q-Link
    action); a plain `Button` entry with nothing over it works on a non-automatable bool, with no Q-Link handler;
  - so every fixed text (title, page name, "by Shostak", pad captions) is baked into the images;
  - a `RotatingImage` knob (cap image, transparent `backgroundImage`) over an `Image` `FilmStrip` ring bound to
    the same parameter renders, turns over -135..+135 degrees, follows touch and Q-Links; Dima saw no difference
    to a full film-strip knob;
  - a plugin-side change of a non-automatable bool followed by `notifyHostParameterChanged` redraws its Button;
  - tapping a pad does not move the Q-Link bank;
  - component entries must be version 2 (version 1 gave a grey screen, step 7);
  - a skin change is picked up by unloading and reloading the plugin on its track (no MPC app restart).
- Images are decoded once into shared memory for all instances (feasibility step 10).
- Realtime rules in `process()`; at most 24 parameter notifications per block (`kMaxNotifications`).
- Never lower the Overbridge blocks per transfer below 24. Manufacturer "Shostak" never changes.

## Approaches considered

**How the skin is made.**
- *Keep gen_ui and text-patch its output* (today's `make_skin.py`). Rejected: the new MAIN is not a 4 x 4 grid,
  and almost every entry would be patched.
- *Generate TUI.json and Q-Links.json directly from Python* (chosen, Claude's call): a small layout description
  per page, the entries written out with the key order of `ui-reference.md`; the three overlay definitions that
  carry duplicate `version` keys copied as text from a reference (as the spike did).

**How the knob is drawn.**
- *A full film strip per accent colour and polarity* (cap and ring baked together, 65 frames of 96 px): proven
  path, about 2.4 MB decoded per strip, 16 strips ≈ 38 MB.
- *`RotatingImage` cap over a ring film strip* (chosen): one shared cap image and 16 small ring strips
  (16 or 15 frames) ≈ 9 MB; Dima saw no difference on the device, Q-Links and touch both work.

**How the source set is represented.**
- *One bitmask parameter.* Rejected: a Button binds one parameter, and 21 bits through a normalised float is fragile.
- *21 appended bool parameters plus the legacy Source writing through* (chosen, advisor's proposal).
- *"Use the legacy Source when no toggle is on"*. Rejected: stale toggles after a program or preset load.

**What MIDI does with several tracks** (Dima chose the first):
- a separate MIDI choice, Auto / Off / Track 1-16;
- the lowest selected track (rejected: turning a lower track on silently moves the knobs to another track);
- all selected tracks at once (rejected: one knob turn rewrites many sounds; encoder follow is ambiguous).

**Main and the other sources** (Dima chose exclusive); a plain toggle would allow doubling.

## The design

### Parameters

Indices 0-41 keep their ids and meaning, except:
- **1 `source`** (legacy): kept, still automatable (old automation keeps working), no longer in the skin. A write
  that **changes** its value (old chunk, program, host, automation) sets the source set to exactly that one source
  (write-through in `parameterChanged`, comparing with the last value it saw). A write of the same value does
  nothing: the MPC writes loaded values again shortly after a project load (`cc_params.h`), and a stale Source
  written again must not collapse a saved set. Source is never written by the plugin itself (a quiet sync would
  race with a chunk load, whose toggles pass through single-source states). In a new chunk Source comes first and
  the 21 toggle ids that follow it win.
  Known edge (accepted): loading an old preset, or picking a program, whose Source equals the instance's current
  stale Source while the instance plays several sources leaves the set as it is.
- **36-41** (`d_src` .. `d_lfo3`, the pictures' frames): inert placeholders. Same ids, not automatable, never set
  or notified, `formatValue` returns `" "` (host_sim's text round trip).
- `views.h`, `tools/make_views.py`, `tests/test_views.cpp`, `tools/test_make_views.py` and the `view_*.png` go.

Appended:

| Index | id | Name | Kind | Default | Notes |
| --- | --- | --- | --- | --- | --- |
| 42 | `src_main` | Src Main | bool, not automatable | off | |
| 43-58 | `src_t1` .. `src_t16` | Src 1 .. Src 16 | bool, not automatable | Track 1 on | |
| 59 | `src_delay` | Src Delay | bool, not automatable | off | |
| 60 | `src_reverb` | Src Reverb | bool, not automatable | off | |
| 61 | `src_chorus` | Src Chorus | bool, not automatable | off | |
| 62 | `src_input` | Src Input | bool, not automatable | off | |
| 63 | `midi` | MIDI | choice: Auto, Off, Track 1 .. Track 16 | Auto | automatable, on a Q-Link |

Names carry "Src" because "Delay", "Reverb" and "Chorus" are already the FX sends' names (Claude's call; the
pads show baked captions, so the names appear only in host lists). The test build's `Invert` stays last (`DTTRACK_TEST_INVERT`). A `static_assert` pins 36, 42 and 63.

The source index order is the Overbridge pair order of `bridge.h` (0 Main, 1-16 tracks, 17 Delay, 18 Reverb,
19 Chorus, 20 Input), so toggle `42 + s` is pair `s`.

### The source set's rules

- In `parameterChanged`: legacy Source changed → every toggle off except that source; a toggle turned **on** →
  if it is Main, the others off; otherwise Main off. Turning off triggers nothing (so the re-entrant `set()` calls
  end).
- `process()` never writes the toggles: if Main and another source are both on (writes from two threads crossed),
  it plays and routes MIDI as if Main were off, and the next tap makes the pads consistent. (A Main-off written by
  `process()` raced with the rule being applied on another thread and could leave an empty set: seen in the tests.)
- Pads redraw through notifications: `process()` keeps, per toggle, the value it last told the MPC and notifies
  only the differences, sharing the 24-per-block budget with the CC notifications (whatever does not fit goes
  next block). After a load hold (`kLoadHoldFrames`) the toggles are told again, as the text lines are.
- Programs ("Track 1", "Main") set the legacy Source and so the set.
- An empty set is allowed: silence, and the status line says "No source on".

### Audio

- `StreamReader` gets a summing mode: for one output pair, a list of up to 21 source pairs with a gain each.
  Per frame the four Hermite taps are read once per position (as now) and, since Hermite is linear, the selected
  channels' taps are weighted and summed first and interpolated once per side (about 8 multiply-adds per source
  per frame). One `process()` for one output pair and a source mask; DT Multi (`plugins/DTMulti`, a
  retired probe that shares `reader.h`) uses two readers, one per output pair, the slot passed to one only, and
  must still build. The reader steps the shared timeline every block, also with an empty mask; it is silent once
  the mask is empty and every weight has faded to 0; starting from silence, weights snap to their targets (the
  start fade does the fading).
  The list of active sources is built once per block; weights ramp per frame only while they move.
- Each source has its own gain ramp: turning a source on fades it in over `kFadeFrames` (5 ms), turning it off
  fades it out; the read position does not change. Resync crossfades (old position to new) stay as they are and
  apply to the whole sum.
- Unity sum, no normalising or limiter. The Digitakt's Main is not the sum of its tracks (master section,
  feasibility step 3), so C = "all other tracks" is not Main minus A and B; that is expected.
- CPU: measured with `dthost`, 20 sources at MPC block 128; bound: no more than 20 single-source instances cost
  (one pair is about 0.3 % of a core today, feasibility step 5).
- `InstanceStats.source` becomes a 32-bit source mask (`sourceMask`); the status file prints the set. The bridge's
  manager thread, which walks the slots every second, also publishes per slot the OR of the other live slots'
  masks (live = its block counter advanced since the last walk); a slot's mask is cleared in `reset()` and on
  release.

### MIDI

- `midiTrack()` = Off → none; Track N → N; Auto → the one Track on if exactly one, else none. This channel
  replaces today's "source is a Track" everywhere: `NoteRouter` (all notes off on a change, as now), `cc::Sender`
  (re-baselines on a channel change, as now), the inbound encoder routing (`Port::setChannel`), Mute, Transpose,
  the status code ("audio only" when no MIDI track) and the sample line.
- Sample names are read (SysEx) only on connect and on READ (all 16 at once, as now), no longer on source or
  MIDI-track changes: a sweep of the MIDI knob or a pad tap must not trigger the 260 ms read.

### The two text lines (Value labels, as now)

The framework copies display text into 32 bytes (`mpc_plugin.h:649,673`): every line is at most 31 bytes,
ASCII only (a unit test checks every status text).

- Line 1, status: as today ("Connected", "Looking for the Digitakt (USB)", ...), plus "No source on" for an empty
  set, plus, when connected and a source of this instance is doubled by another live instance (Claude's call:
  the same pair on both; or Main on one and a Track or return on the other), a warning instead of "Connected",
  for the lowest such pair: "Track 5 also on another DT" / "Delay also on another DT", "Track 5 also in a Main
  DT" (this instance has the track, another has Main), "Main doubles Track 5" (this one has Main).
  `d_status`'s range is widened so that the code shown to the MPC encodes the message and the pair, and a change
  of either redraws the line.
- Line 2: the MIDI track's sample name, "T5: " plus the name cut to 27 bytes; with Auto and several Tracks on,
  "MIDI off: several tracks"; with Off, "MIDI off"; with no Track on, empty.
- `formatValue` derives both lines from the source mask and `midiTrack()`, no longer from the legacy Source.

### Look

Art is drawn in pure Python (`tools/raster.py`: anti-aliased shapes and a PNG writer; `tools/dt_art.py`: knob,
pads, backgrounds); text is rendered by CoreText through `tools/text_masks.swift` with Titillium Web (SIL OFL,
`tools/fonts/`, licence file kept), the MPC's own font. The generated `plugins/DTTrack/skins/` is committed, so
building needs no Swift; regenerating it needs macOS.

- **Pages and families** (Claude's proposal, each page its own composition and accent):

| Tab | Family | Composition idea | Accent (ring dots, pads) |
| --- | --- | --- | --- |
| MAIN | geometry | narrow teal column at the right, rust and cream quarter circles in its foot, a yellow dot | red `#d8452e` |
| SRC | lines | concentric rings from the lower left, a yellow disc, a cream and a red bar | yellow `#f2c230` |
| FLTR | geometry | rust ring around a cream disc at the top right, a tilted teal bar, a cream half disc | rust-orange `#e0703f` |
| AMP | lines | arcs from the top right, a red square with a dark hole | red `#d8452e` |
| FX | geometry | a teal triangle, a red/cream split disc, a cream bar, a yellow dot | teal `#3f9a9f` |
| LFO1 | lines | horizontal sine waves, an orange disc | orange `#ff7a1a` |
| LFO2 | geometry | a row of five overlapping discs (blue, cream, red, yellow, teal) | blue `#5a7fa6` |
| LFO3 | lines | diagonal stripes, a blue rectangle, a yellow dot | yellow `#f2c230` |

- **Backgrounds**: 1280 x 628 RGB PNG per tab, on `#111113`, with "DT Track" (Titillium Bold 48, white) at the top
  left, the page name under it (SemiBold 22), "by Shostak" (Regular 18, grey) at the bottom right; the shapes stay
  in the upper part and fade towards the knob row so knobs and their labels read on any page. First entry of each
  tab, focus off.
- **Knob slot** (custom component, 278 x 158, in the bottom row; the Q-Link focus rectangle fits the row): the ring
  strip (`Image`, `FilmStrip`, 16 frames unipolar, 15 bipolar, 96 px) and over it the `RotatingImage` cap (one
  shared `cap.png`, 96 px, transparent `cap_bg.png` as background); the parameter's name (Name label, SemiBold 20,
  grey, upper case) and value (Value label, 25, white) under the knob, centred. Double tap opens the knob overlay;
  for choice parameters (MIDI, LFO Dest, LFO Wave) the menu overlay. Bipolar parameters: Tune, Env Depth, Pan,
  LFO Speed and Depth, Transpose (as now).
- **Pads**: `Button` entries, images with the caption baked in (Titillium SemiBold), on = accent fill with dark
  caption, off = dark fill with a grey rim and light caption. Track pads 112 x 60, bus pads 186 x 60, MUTE/READ
  120 x 60. Positions as in the spike (tracks from x 44, y 136, 12 px gaps; buses under them; MUTE/READ at the
  end of the track rows).
- **Status lines**: Value labels at x 340, y 14 (26 px, white) and y 56 (22 px, grey), as in the spike.
- **Q-Links**: one bank per tab, the bottom row's four knobs; MAIN: Volume, Extra, Transpose, MIDI. Program-mode
  Q-Links stay as now except Q-Link 2, which was the legacy Source and becomes MIDI (63) (Claude's call: turning
  it would otherwise collapse the set).
- `replacementStrings` for every choice parameter (MIDI, LFO Dest, LFO Wave, legacy Source) so the data wheel
  steps through the names.
- **Memory estimate** (decoded RGBA): 8 backgrounds ≈ 26 MB, 16 ring strips ≈ 1 MB, cap and pads ≈ 1.5 MB:
  about 30 MB. To be measured (`Shmem` before and after loading DT Track in a fresh MPC app session).

### Skin generator

`tools/make_skin.py` is rewritten: reads `build/params.json` (names to indices), draws the art (`dt_art.py`),
renders text masks (`text_masks.swift`), writes TUI.json, Q-Links.json and the images to `plugins/DTTrack/skins/`.
`--into-build` (the Invert test build) still works. `tools/test_skin.py` checks: 8 tabs in order; every entry
version 2; every `Parameter N` in range and pointing at the intended parameter; every image exists with the size
the TUI expects (backgrounds 1280 x 628); one Q-Link bank of four per tab; no `Text` labels; no Label overlapping
a Button; 21 source Buttons on MAIN bound to 42-62; total decoded image memory under the budget.

## Tests and checks

- Mac unit tests (`plugins/DTTrack/tests/run.sh`): source-set rules (legacy write-through, Main exclusivity both
  ways, sanitising, the empty set); `midiTrack()`; an old-format chunk (ids 0-41 only, Source = 3) loading as
  {Track 3} and an old chunk with Source = Main as {Main}; a new chunk round trip, then the same Source written
  again (the MPC's replay) leaving the set intact; Main tapped while `process()` runs (no empty set); the reader's
  summing mode (the sum of two sources equals the two single-source reads added, within 1e-6; on/off ramps; no
  clicks at a toggle); the status texts (duplicates, 31 bytes).
- `python3 tools/test_skin.py`, host_sim seeds 1-5, `validate.py`, `tools/check_undefined.sh`.
- **First on the MPC, before the look** (the migration is the riskiest part and only the device can show it): a
  build with the new parameters and rules and the old skin. Dima saves a project with the current main build
  (one instance on Track 3, one on Main), then with the new build: that project loads with {Track 3} and {Main}
  and the same sound; a new project with a set of several sources is saved, the MPC app restarted (with Dima's
  yes), and it reloads with the same set.
- Then on the MPC with Dima: every tab's look; pads and exclusivity; the sum and toggling while playing; MIDI Auto with
  one and with two Tracks, explicit Track N; Q-Links on every tab; the duplicate warning with two instances; an
  old project again with the final build; `Shmem` with DT Track loaded.

## Left to the builder

- Exact shapes, sizes and palettes of each background within the table above; the fade towards the knob row.
- Ring dot size and spacing, cap shading.
- The reader's internal structure for the summing mode, as long as DT Multi keeps working.
- Whether `tools/raster.py` / `dt_art.py` from the spike are kept as they are or rewritten, with tests.
