// device.h - which device is on the USB port, and what that changes.
//
// DT Track works with a Digitakt II and with the first Digitakt. Everything inside the plugin
// speaks the Digitakt II's layout: 21 Overbridge pairs (Main, Track 1-16, Delay, Reverb, Chorus,
// Input) and its controls. A Digitakt (1) differs in (measured on a DT1, OS 1.54, 2026-11-26):
//   - Overbridge: 12 channels, protocol 2 (Overwitch's "Digitakt" entry): Main L/R, Track 1-8
//     MONO, Input L/R. No Delay, Reverb or Chorus outputs. The bridge writes its frames into the
//     42-channel ring in the Digitakt II's layout (toCanonical), each mono track on both sides of
//     its pair, so the readers and the source set do not change.
//   - 8 audio tracks (MIDI tracks 9-16 drive external gear: DT Track sends nothing there).
//   - Other CC numbers for AMP and the FX sends, two LFOs, no chorus (cc_params.h).
//   - SysEx (ping id 12, sample names) and USB interfaces as on the Digitakt II.
//
// Audio-only devices (beta, 2026-12-12): units DT Track has never been tested on. Only their
// Overbridge audio is played; no notes, CCs or SysEx go to them and the skin hides the knobs and
// says so (status_text.h, kAudioOnly). Their MIDI needs the unit on the desk to be checked.
//   - Digitone II: Overbridge protocol 2.1 with exactly the Digitakt II's 42-channel layout
//     (Overwitch's devices.json, pid 2868), so its frames go into the ring unchanged.
//
// Analog Rytm MKII (beta, 2026-12-24): never tested on a unit either, but with notes and knobs.
//   - Overbridge: 12 channels, protocol 2 (Overwitch's devices.json, pid 2888), laid out like a
//     Digitakt (1)'s: Main L/R, 8 mono outputs, Input L/R. So toCanonical() serves both.
//   - 12 drum tracks on those 8 outputs: RS/CP, MT/HT, CH/OH and CY/CB share a voice and an output.
//     An audio pad is therefore not a MIDI track (autoTrack(), kPadTrack).
//   - Notes: 0-11 trigger tracks 1-12 (Rytm manual, appendix C). 12-59 play the ACTIVE track
//     chromatically, whichever that is, so DT Track sends every note as the track's own trigger
//     (triggerNote()): Transpose and pitch do nothing.
//   - CC numbers: the MKI manual (OS 1.71, appendix C) and midi.guide's MKII table agree
//     (cc_params.h). One LFO; no chorus. No sample names (its SysEx was never tried): none is sent.
//
// The first Digitone (2026-12-29, measured on a unit):
//   - Overbridge: 12 channels, protocol 2 (Overwitch's devices.json, pid 2870): Main L/R, Track 1-4 STEREO, Input
//     L/R. No Delay, Reverb or Chorus outputs. dn1::toCanonical() puts them into the ring's layout.
//   - 4 synth tracks take notes (chords too) on MIDI channels 1-4; its MIDI tracks 5-8 drive external gear: DT Track
//     sends nothing there.
//   - Its own CC numbers, two LFOs, a chorus send; nothing like SRC's Tune, Start, Length, Level (cc_params.h). No
//     sample names.
//
// Pure functions, any thread.
#pragma once

#include <cstdint>

namespace dtb {

enum Device : int   // (projects hold these numbers, units.h: only add at the end)
{
    kNoDevice = 0,   // none seen yet
    kDigitakt1,
    kDigitakt2,
    kDigitone2,      // audio only (beta)
    kRytm2,          // Analog Rytm MKII (beta)
    kDigitone1,
    kLastDevice = kDigitone1,
};

// No MIDI to this device: Overbridge audio only.
inline bool audioOnly(Device d) { return d == kDigitone2; }

namespace dt1 {

constexpr int kOutputs = 12;            // Overbridge output channels
constexpr int kTracks = 8;
constexpr uint32_t kPairs = 0x1ffu | (1u << 20);   // Main, Track 1-8, Input

// One Digitakt (1) frame (Main L, Main R, Track 1..8, Input L, Input R) into the Digitakt II's
// 42 channels (Main, Track 1-16 L/R, Delay, Reverb, Chorus, Input). Channels it has no source
// for are zero.
inline void toCanonical(const float* in, float* out)
{
    out[0] = in[0];
    out[1] = in[1];
    for (int t = 0; t < kTracks; ++t) out[2 + 2 * t] = out[3 + 2 * t] = in[2 + t];
    for (int c = 2 + 2 * kTracks; c < 40; ++c) out[c] = 0.0f;
    out[40] = in[10];
    out[41] = in[11];
}

} // namespace dt1

namespace dn1 {

constexpr int kOutputs = 12;            // Overbridge output channels
constexpr int kTracks = 4;
constexpr uint32_t kPairs = 0x1fu | (1u << 20);    // Main, Track 1-4, Input

// One Digitone (1) frame (Main L/R, Track 1..4 L/R, Input L/R) into the Digitakt II's 42 channels.
inline void toCanonical(const float* in, float* out)
{
    for (int c = 0; c < 2 + 2 * kTracks; ++c) out[c] = in[c];
    for (int c = 2 + 2 * kTracks; c < 40; ++c) out[c] = 0.0f;
    out[40] = in[10];
    out[41] = in[11];
}

} // namespace dn1

namespace ar2 {

constexpr int kTracks = 12;
constexpr const char* kTrackNames[kTracks] = {"BD", "SD", "RS", "CP", "BT", "LT", "MT", "HT", "CH", "OH", "CY", "CB"};
constexpr const char* kPadNames[8] = {"BD", "SD", "RS/CP", "BT", "LT", "MT/HT", "CH/OH", "CY/CB"};
constexpr int kPadTrack[8] = {0, 1, 2, 4, 5, 6, 8, 10};   // the (first) track of each output

// The other track on this one's output, if this one is the pair's first; else -1.
constexpr int partner(int track) { return track == 2 || track == 6 || track == 8 || track == 10 ? track + 1 : -1; }

} // namespace ar2

// The tracks that take MIDI (channel = track): 8 on a Digitakt (1), 4 on a Digitone (1), 12 on a Rytm, 16 on a Digitakt II or
// Digitone II (or none known yet). On a Rytm these are more than its audio pads (see pairsOf).
inline int trackCount(Device d)
{
    return d == kDigitakt1 ? dt1::kTracks : d == kDigitone1 ? dn1::kTracks : d == kRytm2 ? ar2::kTracks : 16;
}

// The MIDI track of audio pad `pad` (0-based), for MIDI = Auto; -1: none.
inline int autoTrack(Device d, int pad)
{
    if (d != kRytm2 || pad < 0) return pad;
    return pad < 8 ? ar2::kPadTrack[pad] : -1;
}

// The one note that plays this MIDI track, or -1: notes go through as they are (pitched).
inline int triggerNote(Device d, int track) { return d == kRytm2 && track >= 0 && track < ar2::kTracks ? track : -1; }

// Does it answer the Digitakt's SysEx for sample names?
inline bool hasSampleNames(Device d) { return d != kRytm2 && d != kDigitone1 && !audioOnly(d); }

// 8 tracks at most and no FX returns: the screen of a Digitakt (1), a Rytm and a Digitone (1).
inline bool smallLayout(Device d) { return d == kDigitakt1 || d == kRytm2 || d == kDigitone1; }

// The Overbridge pairs this device has (bit s = pair s, as in source_set.h).
inline uint32_t pairsOf(Device d) { return d == kDigitone1 ? dn1::kPairs : smallLayout(d) ? dt1::kPairs : (1u << 21) - 1; }

// Make-up gain for every source but Main. A Digitakt's track outputs leave it before its master section, ~10 dB below
// Main (docs/feasibility.md step 13: kick -15 dBFS peak, Main -5.5): +9 dB puts a kick near -6 dBFS at Volume 0 dB.
// A Digitone (1)'s tracks are as loud as they are in its Main (step 18: one track alone 0.072 peak, Main 0.071).
inline float makeupDb(Device d) { return d == kDigitone1 ? 0.0f : 9.0f; }

inline const char* deviceName(Device d)
{
    return d == kDigitakt1 ? "Digitakt 1" : d == kDigitakt2 ? "Digitakt II" : d == kDigitone2 ? "Digitone II"
           : d == kRytm2 ? "Rytm MKII" : d == kDigitone1 ? "Digitone 1" : "Digitakt";
}

} // namespace dtb
