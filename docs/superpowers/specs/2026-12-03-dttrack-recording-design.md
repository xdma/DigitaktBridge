# DT Track: record instances to WAV files (2026-12-03)

Agreed with Dima on 2026-12-03 (start/stop by the MPC transport, 48 kHz files from the stream, file = what
the instance plays). Calls marked *(call)* are mine; Dima may correct them.

## Why

Someone asked Dima how to record DT Track's tracks on the MPC. There is no good way today: an MPC audio
track records only physical inputs (no plugin track or submix as input), Bounce to Sample / Audio Track
renders offline ("immediately renders", MPC 3.10 guide p. 160), which a live stream cannot feed, and the
Sampler/Looper's Resample takes only the master, one track per pass. DT Track itself sees the whole
stream, so it can write every instance to its own file in one pass.

## Goals

- Each instance can be armed (REC). An ALL switch, reachable from any instance, records every live
  instance instead of only the armed ones.
- One file per recorded instance, holding exactly what that instance plays: the sum of its source pairs
  (several pads on = one file), at its Volume.
- All files of a take start at the same stream frame and are sample-aligned with each other.
- Recording starts when the MPC starts playing and stops when it stops.

Non-goals: putting the files on MPC audio tracks (no host API; maybe later via a generated project),
recording MPC effects, a manual REC start button, 44.1 kHz files.

Anti-goals: anything that can glitch the live audio (file I/O or allocation on the audio thread), or
loses the take silently.

## Constraints

- Dima (2026-12-03): with nothing armed, DT Track behaves and costs exactly as before: no threads, no drive
  scans, nothing new on the audio thread beyond reading two switches. While recording, no added latency
  and nothing on the audio thread but atomic stores: the recorder reads frames the readers have already
  played, from the ring, and never touches the read position or the shared latency target.
- VST2 only: no host API to create tracks or show dialogs. UI is the skin (`tools/make_skin.py`): images
  at native size, no Text labels, display strings ≤ 31 ASCII characters.
- The ring holds ~340 ms (`kRingFrames` 16384 at 48 kHz): whatever copies from it must run at least
  every ~100 ms and never block on the disk.
- `ctx.transport.samplePos` is always 0 on the MPC; `ctx.transport.playing` is used already (notes.h).
- Pre-release: parameters may be added freely (no saved projects).

## Approaches

1. **Write from the 48 kHz stream by stream frame** (chosen). The file is the ring's pairs summed at the
   stream rate, between two stream frames shared by all instances. Exact alignment across files, no
   resampling cost, files at 48 kHz (the MPC converts on load).
2. Write each instance's 44.1 kHz output. Matches the MPC rate, but instances are aligned only to within
   their call-order spread, and the audio thread would have to hand off every block.
3. Resample the stream to 44.1 kHz on the recorder thread. Aligned and native rate, but adds a second
   resampler and CPU for no gain Dima asked for.

## Design

**Parameters** (MAIN page, the switch column under READ and GLOBAL): `rec` "Rec" (REC: arm this
instance) and `rec_all` "Rec All" (ALL). Both on/off, not automatable, saved with the project. ALL is
linked across instances like GLOBAL's Volume: turning it on or off in one turns it in all. *(call)*

**Takes.** A process-wide recorder (`recorder.h/.cpp`). Each block, every instance reports to it: its
playing flag, its read position on the shared timeline (stream frame of this block's first sample), its
source mask, its target gain, and whether it wants recording (REC, or ALL and a non-empty source set).
- Start: the first block in which the MPC transport goes from stopped to playing, while at least one
  instance wants recording and the Digitakt streams. The take's start frame is that block's read
  position; the instances wanting recording at that moment are the take's members. *(call: arming
  during a take counts from the next take)*
- Stop: the transport stops (or every member is removed). End frame = that block's read position.
- A member removed mid-take (plugin deleted) ends its file there; the others go on.

**Content.** Per member and stream frame: sum of its pairs (left, right) × its gain (Volume plus the
+9 dB make-up, as in `dbToGain`), smoothed. Pad changes during a take fade over 5 ms, as in the reader.
*(call: follow live mask and gain)* While the Digitakt is not streaming, silence is written so later audio
stays aligned.

**Threads.** The audio thread only stores atomics. A capture thread copies the ring into one in-memory
FIFO per file (10 s each, allocated at take start on the capture thread) every 10 ms; a disk thread drains
the FIFOs into the files. If the capture falls behind the ring or a FIFO overflows, the take goes on with
silence in the gap and the status line says so after the take.

**Where.** A `Drive` choice on MAIN: `Auto`, `Internal`, `External 1`, `External 2` (Dima has an internal
drive and a 1 TB SSD and wants takes on the SSD; the MPC has no folder picker for plugins and the skin no
text input, so a drive choice is what fits). Measured on the MPC (2026-12-03): Internal = `/nvme`
(exFAT "MPC User", 80 GB); external drives are mounted at `/media/<volume id>` (the SSD:
`/media/B6BF-BDE0`, exFAT, 954 GB, rw, noexec); `/synths` ("MPC Content") is read-only and never used.
External N = the Nth writable mount under `/media`, sorted by path. `Auto` (default) = the external drive
with the most free space, else Internal. A text line next to it says where the next take goes
(`-> B6BF-BDE0 898 GB free`, or `-> no drive`). The drive list is re-read at each take start and every
few seconds off the audio thread. Drive is saved per instance but linked across instances like ALL (one
take, one folder). *(call)*

**Files.** `<drive>/DT Track Recordings/<YYYY-MM-DD HH-MM-SS>/<name>.wav`, WAV 48 kHz 24-bit
stereo, header updated every few seconds and at the end (a crash leaves a readable file). Name from the
sources: `T01`, `T01+T03`, `Main`, `Delay`; with the MIDI track's sample name when there is one
(`T01 Kick`); a repeated name gets ` (2)`. *(call)* Desktop builds write under `$DTTRACK_REC_DIR` or the
temp folder.

**Status line** (status_text.h, new codes appended): while recording `REC 1:23 x5` (time, files); after a
take `Saved 5 files` for 10 s; on errors `REC: disk full` / `REC: gap in take` / `REC: cannot write`.
Takes priority over the connection message in every instance. *(call)*

## Left to the builder

Thread start/stop lifetime (first/last instance, like the bridge manager), the FIFO format, how to detect
the transport edge once per host cycle across instances, the tests (Mac: a fake ring and transport, file
contents checked frame by frame).
