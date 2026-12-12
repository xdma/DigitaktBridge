// device.h - which Digitakt is on the USB port, and what that changes.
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
// Pure functions, any thread.
#pragma once

#include <cstdint>

namespace dtb {

enum Device : int
{
    kNoDevice = 0,   // none seen yet
    kDigitakt1,
    kDigitakt2,
    kDigitone2,      // audio only (beta)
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

// Audio tracks: 8 on a Digitakt (1), 16 on a Digitakt II or Digitone II (or none known yet).
inline int trackCount(Device d) { return d == kDigitakt1 ? dt1::kTracks : 16; }

// The Overbridge pairs this Digitakt has (bit s = pair s, as in source_set.h).
inline uint32_t pairsOf(Device d) { return d == kDigitakt1 ? dt1::kPairs : (1u << 21) - 1; }

inline const char* deviceName(Device d)
{
    return d == kDigitakt1 ? "Digitakt 1" : d == kDigitakt2 ? "Digitakt II" : d == kDigitone2 ? "Digitone II" : "Digitakt";
}

} // namespace dtb
