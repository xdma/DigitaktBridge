// source_set.h - the rules of DT Track's source set: which Overbridge pairs an instance sums
// (bit s = pair s: 0 Main, 1-16 Track 1-16, 17 Delay, 18 Reverb, 19 Chorus, 20 Input) and which
// Digitakt track its MIDI goes to. Pure functions, any thread.
//
// Main holds every track already, so it is exclusive (Dima, 2026-11-25): Main on turns the others
// off, anything else on turns Main off.
#pragma once

#include <cstdint>

namespace dtb::sources {

constexpr int kNumSources = 21;
constexpr uint32_t kMain = 1u;
constexpr uint32_t kTracks = 0x1fffeu;                    // bits 1..16
constexpr uint32_t kAll = (1u << kNumSources) - 1;

inline uint32_t turnOn(uint32_t mask, int s)
{
    if (s == 0) return kMain;
    return (mask | (1u << s)) & ~kMain;
}

inline uint32_t turnOff(uint32_t mask, int s) { return mask & ~(1u << s); }

// Main together with anything else (writes from two threads crossed): the others win.
inline uint32_t sanitize(uint32_t mask) { return (mask & kMain) && (mask & ~kMain) ? mask & ~kMain : mask; }

// midiChoice: 0 Auto, 1 Off, 2..17 Track 1..16. Auto = the one Track on, if exactly one (returns,
// Input and Main do not count). Returns the track 0..15, or -1 for no MIDI.
inline int midiTrack(uint32_t mask, int midiChoice)
{
    if (midiChoice == 1) return -1;
    if (midiChoice >= 2 && midiChoice <= 17) return midiChoice - 2;
    const uint32_t t = mask & kTracks;
    if (t == 0 || (t & (t - 1)) != 0) return -1;
    int s = 0;
    while (!((t >> s) & 1u)) ++s;
    return s - 1;
}

} // namespace dtb::sources
