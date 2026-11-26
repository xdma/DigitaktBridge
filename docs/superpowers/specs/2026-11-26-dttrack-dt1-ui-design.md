# DT Track: screen follows the connected Digitakt, no MUTE (2026-11-26)

Approved by Dima on 2026-11-26. A small change, after DT1 support (`docs/feasibility.md` step 12).

## Why

With a first Digitakt connected, DT Track still shows the Digitakt II's controls the DT1 does not
have (pads 9-16, DELAY/REVERB/CHORUS, the Chorus send, LFO3). They do nothing there and confuse.
MUTE confuses on both models: it is one switch per instance, not tied to a track, so it shows a
state the Digitakt does not have after a track change (and the DT1 sends nothing when it mutes,
so DT Track cannot follow). Dima mutes by pulling the MPC channel down instead.

## Goals

- On a Digitakt 1: hide everything that can be hidden; where hiding is impossible, say
  "not supported" with the connected device's name.
- Remove MUTE entirely, on both models.

Non-goals: hiding a whole tab (the SDK has no way); a separate DT1 plugin or skin.

## Constraints

- No backward compatibility: there are no saved projects with DT Track (Dima). Parameters may be
  removed and indices may shift.
- MPC skin facts: no Text labels (Value/Name labels only); conditional visibility through
  `additionalInvalidatingHandles` with `IndexedEnabling/<i>/<n>/Parameter <p>` (ui-reference 7.4);
  display strings at most 31 ASCII characters.

## Approaches

1. **Chosen:** one hidden "Model" parameter (0 = Digitakt II or unknown, 1 = Digitakt 1) set by the
   plugin when it finds a device; the skin hides/shows entries by its value.
2. Separate DT1 skin or plugin: rejected, Dima wants it automatic.
3. Everything visible with "not supported" texts: rejected by Dima (hide what can be hidden).

## Design

- **Model parameter:** int 0..1, not automatable, not on any Q-Link. The plugin writes it from
  `dtb::device()` and notifies the host when it changes (as with the status line). Its display
  text is the "not supported" note: "Not supported on Digitakt 1" (device name from
  `deviceName`). Kept as int (not choice), so the skin gets no replacementStrings for it and a
  Value label shows the plugin's text.
- **Hidden on a DT1** (shown only when Model = 0): MAIN pads 9-16 and the DELAY, REVERB, CHORUS
  buses; the FX page's Chorus knob; the LFO3 page's four knobs. Delay and Reverb send knobs stay
  (the DT1 has them).
- **Shown only on a DT1** (Model = 1): on the LFO3 page, a Value label of the Model parameter
  ("Not supported on Digitakt 1") in place of the knobs.
- **Cannot hide, so the text says it:** the LFO3 tab itself (note above); MIDI choices Track 9-16
  (choice entries cannot be hidden): the sample line reads "T9: unsupported on Digitakt 1".
  LFO3's Q-Links stay bound but send nothing on a DT1.
- **MUTE removed:** the `mute` control leaves `cc_params.h` (no CC 94 out or in), the parameter is
  gone, the MAIN switch is gone (READ moves to its slot), program-mode Q-Links follow the new
  parameter order without it. README loses MUTE.

## Left to the builder

- Exact label bounds and text size on the LFO3 page; where READ sits.
- Order of the remaining parameters (any order; regenerate the skin and fix tests).
- First step: check on the MPC with the DT1 that a plugin-driven change of Model re-evaluates the
  visibility live (Model saved/defaulted 0, the DT1 detected → elements disappear without
  reloading the plugin). If not, report it; reloading the plugin on its track would be the fallback.
