# DT Track: pages per Digitakt section, with small Digitakt-like views (design, 2026-11-25)

## Intent

Dima wants DT Track to look nicer and to behave like the Digitakt II itself: turn a knob and a small picture
above the knobs shows what changes (the filter curve, the envelope, the LFO wave, the FX sends), as the
Digitakt's own screen does. Pictures are still; they change only while a knob turns, so they must cost
nothing when idle.

The spike (docs/feasibility.md step 8, branch `feat/dttrack-views`, commit 2afb9ba) proved the mechanism on
the Live III: a film strip bound to a hidden "frame" parameter that the plugin computes, and the MPC's native
`Envelope` widget bound to parameters, both render and follow the knobs; no measurable memory or CPU cost;
the hidden parameter is not recorded as automation.

## Goals

- One page per Digitakt section, as on the Digitakt: **MAIN, SRC, FLTR, AMP, FX, LFO1, LFO2, LFO3**
  (8 tabs). Each section page: a view area on top, one row of four knobs at the bottom.
- Add the Digitakt II's **third LFO** (Speed, Depth, Destination, Wave), which DT Track did not have
  (Tasker T-1806 is absorbed by this work).
- Views (Dima picked the page split and the LFO pages; the picture contents are Claude's proposal, shown to
  Dima as text sketches and not objected to):

| Page | Knobs (bottom row) | View |
| --- | --- | --- |
| MAIN | unchanged: Source, Volume, Extra, Transpose · Mute, Read · status and sample lines | none |
| SRC | Tune, Start, Length, Level | a stylised (not the real) sample waveform; Start and Length highlight the played window; Level scales the waveform's height; Tune as a value label (e.g. "+7") |
| FLTR | Freq, Reso, Env Depth, F.Decay | left: the response curve (Freq x Reso, lowpass-shaped as in the spike); right: the filter envelope's shape (height and sign from Env Depth, fall from F.Decay) |
| AMP | Attack, Decay, Pan, Amp Vol | left: native `Envelope` widget, type `AD`, bound to Attack and Decay (its handles can be dragged on the touch screen); right: Pan as a dot on an L-R line and Amp Vol as a bar |
| FX | Delay, Reverb, Chorus, Drive | left: three send bars (Delay, Reverb, Chorus); right: Drive as a transfer curve, from a straight line to a flattened S |
| LFOn | Speed, Depth, Dest, Wave | the LFO's wave: shape from Wave, amplitude and sign from Depth, number of periods from Speed |

- Look: the current skin's look (dark background, MPC red accent `ffd31145`, Titillium Web). Grid lines and
  frames in muted greys, as in the spike's `view_filter.png`.

## Non-goals

- The real sample waveform (the plugin has no sample data).
- Moving animation (e.g. an LFO running in time). Views change only with parameters.
- Parameters DT Track does not have (filter type, the full ADSR of amp and filter envelopes, LFO multiplier,
  fade, phase, trig mode). Views show what DT Track's knobs actually move.
- Any change to audio, MIDI behaviour, the CC map of existing controls, or the MAIN page.

## Anti-goals (failure even if it works)

- Any cost while idle, or a visible UI or audio hiccup while turning.
- Anything recorded as automation except the knob that was turned. Hidden frame parameters must never be.
- Breaking saved projects: parameter `id`s and the order of existing parameters must not change.
- A skin the MPC refuses (grey screen); pages that open on an empty Q-Link bank.

## Constraints

- **The plugin cannot draw on the MPC.** Everything visual is the skin (`Plugin Skins/TUI.json`), from the
  widgets in `deps/mpc-plugin-sdk/docs/ui-reference.md`.
- **Parameter order is append-only.** Current order: Volume, Source, Extra, Transpose, the 25 controls of
  `cc_params.h` `kDefs` (Mute, 16 SOUND, 8 LFO), Status, Sample, Read. LFO3 and the hidden frame parameters
  are appended **after Read**. Because `kStatus = kAfterCc` in `DTTrack.cpp`, LFO3 cannot simply be appended
  to `kDefs`; the Sender (`cc::Sender`, inbound/outbound logic) must cover the LFO3 controls too, so the
  builder restructures how CC controls map to parameter indices (e.g. a second defs block, or a table of
  parameter indices) while keeping every existing index.
- LFO3 CCs (Digitakt II OS 1.17 manual, from Digitakt AI Performer `docs/knowledge/digitakt-2.md` B.8):
  Speed 78 (LSB 62, hi-res), Depth 86 (LSB 63, hi-res), Destination 28, Waveform 29. Same kinds as LFO1/2
  (`HiRes`, `HiRes`, `Dest`, `Wave`), same defaults. Unverified on the DT2: check each on its screen.
- **Hidden frame parameters**: like the spike's `View`: `displayParam` (int, not automatable), text `" "`
  (host_sim's state round-trip compares text; a computed number fails it), computed in `process()` from the
  current control values, told to the MPC with `notifyHostParameterChanged` only when the frame changes,
  within the shared per-block budget (`kMaxNotifications`, 24), re-told after `reset()` like Status and
  Sample.
- A view that depends on one control binds that control's parameter directly (no hidden parameter). A view
  that depends on two or more uses a hidden frame parameter. Expected hidden parameters: SRC window
  (Start x Length), FLTR curve (Freq x Reso), FLTR envelope (Env Depth x F.Decay), one per LFO page
  (Wave x Depth x Speed). Six expected; that is an estimate, not a cap (Claude's call): the final list of
  hidden parameters is fixed only after the first device check, because each one is permanent once projects
  exist. If a direct binding fails there (alpha layering, Envelope dragging), a seventh may replace it.
- **Film strips**: vertical, frame 0 at the top, drawn at native size (the MPC does not scale film-strip
  frames), generated by `tools/make_views.py` (pure Python, no PIL on this Mac) into the skin folder; frame
  quantisation in the plugin and in the generator must agree (one shared description, or a unit test that
  checks both). Tested on the device: a 400 x 15360 px strip of 128 frames. **Taller strips are untested**:
  keep each strip at most 16384 px tall unless the first device check (below) shows taller ones work.
- **Layout**: the SDK generator (`gen_ui.py`) still makes the knobs from `ui.json`: on section pages the top
  three grid rows are `"empty"` and the four knobs sit in the bottom row (slot y 497, 107 px high). The view
  area is the 1280 x ~470 px above it. `tools/make_skin.py` inserts the view components (Image film strips,
  Envelope, value Labels) into each tab, as it inserts the MAIN text lines today (component entries are
  version 2; with version 1 the MPC shows a grey screen).
- **Q-Link banks**: `make_skin.py` currently sets `RowTopDown` (top row first) and row focus rectangles.
  With knobs only in the bottom row, the first bank of a section page may be empty. If so, section pages use
  `Row` (bottom row first); MAIN keeps `RowTopDown`. Either way each section page is one bank of four.
- The existing test build switches (`DTTRACK_TEST_INVERT`) keep working; the spike's `DTTRACK_TEST_VIEW`
  build and its VIEW tab go away.

## Approaches considered

1. **Extend what works (picked by Dima).** `ui.json` and gen_ui make the knobs; `make_skin.py` inserts the
   views; `make_views.py` draws the strips; the plugin computes a few hidden frame parameters. Everything
   in it was proven on the MPC today. Cost: `make_skin.py` keeps patching the generated TUI.json as text.
2. **Own generator for the whole skin.** Full freedom of layout, no empty rows or text patching. Rejected:
   re-implementing knob, focus and overlay templates in a format with hidden traps that only show on the
   hardware (this morning's grey screen).
3. **Only directly bound pictures, no plugin computation.** Rejected: loses the filter curve, the filter
   envelope and the LFO wave, the core of the request.

## Verification

- Mac: unit tests for frame computation and the LFO3 controls (send on turn, follow the Digitakt, echo
  guard), existing tests unchanged, `host_sim` over several seeds, `validate.py`, `check_undefined.sh`.
- Device, first (before drawing everything and before fixing the parameter list):
  - one section page with an empty top area and knobs in the bottom row: which Q-Link bank opens?
  - a film strip taller than 16384 px: does it render?
  - two film strips layered with PNG alpha (`make_views.py` writes RGB today; add RGBA): is the lower one
    visible through the upper one? (SRC's Level-scaled waveform under the Start/Length window depends on it;
    the fallback is folding Level into the SRC frame.)
  - dragging the AMP Envelope's handles on the touch screen: does it move Attack and Decay sanely? (Fallback:
    a computed Attack x Decay strip.)
  - memory with several instances: MPC RSS and `free` with 1 and with 4 DT Tracks, every page visited.
- **Memory budget (Claude's call):** the whole set of views may add at most ~100 MB to the system with 16
  instances (the Live III has 8 GB, ~5.5 GB free with the MPC app running). If images turn out to be decoded
  per instance and the budget is exceeded, shrink frames (fewer, smaller) before dropping views. The three
  LFO pages share one strip file (same picture, different hidden parameter) so the MPC can decode it once.
  For the LFO, smoothness gives way to the budget: quantise Wave (7) x Depth (about 9 levels, with sign) x
  Speed (about 3 period counts), around 190 frames of up to 80 px height, rather than one strip per wave.
- Device, at the end, with Dima: every page renders; every view follows its knobs; LFO3's four controls
  change the right parameters on the DT2's screen; turning while recording records only the knob; reload
  sends nothing; MPC CPU and memory unchanged.

## Left to the builder

- Exact view bounds, frame sizes and quantisation (within the strip height limit), colours of secondary
  elements, the stylised SRC waveform's look, how the filter envelope is drawn.
- How the CC control table is restructured for LFO3, as long as existing parameter indices stay.
- Whether `make_views.py` draws everything in one run or per view, and how its output is versioned (it is
  generated; committing the PNGs under `plugins/DTTrack/skins/` like the rest of the skin is the default).
