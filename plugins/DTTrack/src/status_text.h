// status_text.h - what DT Track's two text lines on MAIN say.
//
// Line 1 (status): the connection (and which device), a warning that a source this device
// does not have is on (a first Digitakt: Track 9-16, Delay, Reverb, Chorus), or a warning that a
// source of this instance is doubled by another live DT Track (the same pair on both, or Main on one and a track or return on the
// other: Main holds them already). Line 2 (sample): the MIDI track's sample name, or why no MIDI
// goes out. The MPC copies display text into 32 bytes: every text here is ASCII and at most 31.
//
// With several devices connected the first line names the unit and its place ("Digitakt II A 1/2", units.h).
//
// Each line is shown through a display parameter whose value changes whenever the text could: the MPC then asks for
// the text again.
#pragma once

#include "device.h"
#include "source_set.h"

#include <cstdint>
#include <cstdio>
#include <string>

namespace dtb::status {

enum Msg : int
{
    kStopped = 0, kSearching, kStarting, kUsbError, kConnected, kNoMidiPort, kNoSource,
    kAlsoOnOther, kAlsoInMain, kMainDoubles,
    kConnectedDt1, kNotOnDt1,   // (appended 2026-11-26: codes are append-only) kNotOnDt1: on a Rytm and a Digitone (1) too
    kRetiredAudioOnly,          // (appended 2026-12-12, unused since 2027-01-01: no device is audio only)
    kBuildPick,                 // (appended 2026-12-18) BUILD mode: pair = how many tracks are picked
    kBuilding,                  //   a build runs: pair = tracks made so far
    kBuilt,                     //   the build ended: pair = tracks made
    kBuildFailed,               //   ... stopped early (the MPC's screen says why): pair = tracks made
    kBuildNoScript,             //   CREATE without the script (mpc_link.h)
    kConnectedRytm,             // (appended 2026-12-24)
    kNotConnected,              // (appended 2026-12-25) the device this instance plays is not there
    kUsbRefused,                //   it is, but got no USB stream while others run (bridge.h, refused())
    kConnectedDn1,              // (appended 2026-12-29)
    kConnectedDn2,              // (appended 2027-01-01)
    kConnectedTonverk,
    kNumMsg
};

struct Status
{
    Msg msg;
    int pair;   // the doubled (or missing) pair for the warnings, else 0
};

// The returns and the tracks: what Main already holds. (Input reaches Main only if the Digitakt
// routes it there, so it is not counted.)
constexpr uint32_t kInMain = sources::kTracks | (1u << 17) | (1u << 18) | (1u << 19);

inline int lowest(uint32_t m)
{
    int s = 0;
    while (!((m >> s) & 1u)) ++s;
    return s;
}

// bridgeState: dtb::State (0 stopped, 1 searching, 2 starting, 3 streaming, 4 error).
inline Status compute(int bridgeState, bool midiPortUp, int midiTrack, uint32_t mask, uint32_t others,
                      Device dev = kDigitakt2)
{
    switch (bridgeState)
    {
        case 1: return {kSearching, 0};
        case 2: return {kStarting, 0};
        case 3: break;
        case 4: return {kUsbError, 0};
        default: return {kStopped, 0};
    }
    if (mask == 0) return {kNoSource, 0};
    if (const uint32_t missing = mask & ~pairsOf(dev)) return {kNotOnDt1, lowest(missing)};
    if (const uint32_t d = mask & others) return {kAlsoOnOther, lowest(d)};
    if ((mask & sources::kMain) && (others & kInMain)) return {kMainDoubles, lowest(others & kInMain)};
    if ((others & sources::kMain) && (mask & kInMain)) return {kAlsoInMain, lowest(mask & kInMain)};
    if (midiTrack >= 0 && !midiPortUp) return {kNoMidiPort, 0};
    switch (dev)
    {
        case kDigitakt1: return {kConnectedDt1, 0};
        case kRytm2: return {kConnectedRytm, 0};
        case kDigitone1: return {kConnectedDn1, 0};
        case kDigitone2: return {kConnectedDn2, 0};
        case kTonverk: return {kConnectedTonverk, 0};
        default: return {kConnected, 0};
    }
}

inline int code(Status s) { return (int) s.msg * 32 + s.pair; }
inline Status decode(int c)
{
    if (c < 0 || c >= kNumMsg * 32) return {kStopped, 0};
    return {(Msg) (c / 32), c % 32};
}

// On a Rytm the pads are named after its outputs; a Tonverk has buses and sends.
inline std::string pairName(int pair, Device dev = kDigitakt2)
{
    if (dev == kRytm2 && pair >= 1 && pair <= 8) return ar2::kPadNames[pair - 1];
    if (const char* name = dev == kTonverk ? tv::pairName(pair) : nullptr) return name;
    static const char* kNames[] = {"Main", "Delay", "Reverb", "Chorus", "Input"};
    if (pair >= 1 && pair <= 16) return "Track " + std::to_string(pair);
    if (pair == 0) return kNames[0];
    if (pair >= 17 && pair <= 20) return kNames[pair - 16];
    return "?";
}

// dev: the device, for the messages that name it or its tracks. name, place: this unit's (unitName(), unitPlace());
// place is empty with one device.
inline std::string text(Status s, Device dev = kDigitakt2, const std::string& name = "", const std::string& place = "")
{
    if (!place.empty() && (s.msg == kConnected || s.msg == kConnectedDt1 || s.msg == kConnectedRytm || s.msg == kConnectedDn1 ||
                           s.msg == kConnectedDn2 || s.msg == kConnectedTonverk))
        return "Connected: " + name + " " + place;
    switch (s.msg)
    {
        case kStopped: return "Not running";
        case kSearching: return "Looking for an Elektron unit";
        case kStarting: return "Starting Overbridge...";
        case kUsbError: return "USB error: replug the device";
        case kConnected: return "Connected: Digitakt II";
        case kConnectedDt1: return "Connected: Digitakt 1";
        case kConnectedDn1: return "Connected: Digitone 1";
        case kConnectedRytm: return "Connected: Rytm MKII (beta)";
        case kConnectedDn2: return "Connected: Digitone II (beta)";
        case kConnectedTonverk: return "Connected: Tonverk (beta)";
        case kNotOnDt1: return pairName(s.pair, dev) + ": not on " + deviceName(smallLayout(dev) ? dev : kDigitakt1);
        case kNoMidiPort: return "Connected, MIDI port not found";
        case kNoSource: return "No source on";
        case kAlsoOnOther: return pairName(s.pair, dev) + " also on another DT";
        case kAlsoInMain: return pairName(s.pair, dev) + " also in a Main DT";
        case kBuildPick: return "Pick tracks, then CREATE: " + std::to_string(s.pair);
        case kBuilding: return "Building tracks: " + std::to_string(s.pair) + " made";
        case kBuilt: return "Built " + std::to_string(s.pair) + (s.pair == 1 ? " track" : " tracks");
        case kBuildFailed: return "BUILD stopped after " + std::to_string(s.pair);
        case kBuildNoScript: return "BUILD needs the DT Track script";
        case kNotConnected: return std::string(deviceName(dev)) + " not connected";
        case kUsbRefused: return (name.empty() ? deviceName(dev) : name) + ": USB refused";
        case kMainDoubles: return "Main doubles " + pairName(s.pair, dev);
        default: return " ";
    }
}

// midiChoice: 0 Auto, 1 Off, 2.. Track n. name: the MIDI track's sample name, or nullptr.
inline std::string sampleLine(int midiChoice, uint32_t mask, int midiTrack, const char* name, Device dev = kDigitakt2)
{
    if (dev == kRytm2 && midiTrack >= 0 && midiTrack < ar2::kTracks)
    {
        // Two tracks share an output: Auto plays the first one, and the line says how to reach the other.
        std::string line = std::string("MIDI: ") + ar2::kTrackNames[midiTrack];
        const int other = midiChoice == 0 ? ar2::partner(midiTrack) : -1;
        if (other >= 0) line += std::string(" (") + ar2::kTrackNames[other] + ": MIDI Track " + std::to_string(other + 1) + ")";
        return line;
    }
    if (midiTrack >= 0)
    {
        std::string line = "T" + std::to_string(midiTrack + 1);
        if (!name) return line;
        line += ": ";
        line += name;
        if (line.size() > 31) line.resize(31);
        return line;
    }
    if (midiChoice == 1) return "MIDI off";
    if (midiChoice >= 2 && midiChoice - 2 >= trackCount(dev))
        return "T" + std::to_string(midiChoice - 1) + ": unsupported on " + deviceName(dev);
    const uint32_t t = mask & trackPairs(dev);
    if (midiChoice == 0 && (t & (t - 1)) != 0) return "MIDI off: several tracks";
    return " ";
}

} // namespace dtb::status
