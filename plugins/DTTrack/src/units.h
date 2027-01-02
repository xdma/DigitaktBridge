// units.h - several devices at once: who they are and which DT Track plays which.
//
// A unit is one Elektron device on USB. The bridge keeps each in one of kMaxUnits places for as long as
// it is plugged in (bridge.h). Its identity is its model and its USB serial number (or the port it is plugged
// into when the serial is empty or not its own), so a project finds the same unit again on another port,
// and two units of one model stay apart.
//
// Each DT Track remembers the identity it plays (its want; 0: none yet). resolve() says which place that
// is now:
//   - no want yet: the first unit there (the instance then remembers it);
//   - exactly the wanted unit;
//   - else a unit of the same model, unless another instance wants exactly that one (a project from
//     another studio, a replaced unit);
//   - else none: the instance is silent and waits. It never moves to another model by itself, or notes
//     and CC numbers meant for one device would reach another.
//
// Pure functions, any thread. The names allocate: not for the audio thread.
#pragma once

#include "device.h"

#include <cstdint>
#include <string>

namespace dtb {

constexpr int kMaxUnits = 8;   // far more than one USB 2.0 bus carries (docs/feasibility.md step 18)

// The model in the top byte, a hash of the serial (or port) below. 0: no unit.
using Ident = uint64_t;

inline Ident makeIdent(Device d, const std::string& key)
{
    if (d == kNoDevice) return 0;
    uint64_t h = 1469598103934665603ull;   // FNV-1a
    for (const char c : key) h = (h ^ (uint8_t) c) * 1099511628211ull;
    return ((uint64_t) d << 56) | ((h ^ (h >> 56)) & 0x00ffffffffffffffull);
}

inline Device identDevice(Ident i)
{
    const int d = (int) (i >> 56);
    return d <= kLastDevice ? (Device) d : kNoDevice;
}

// The units plugged in now, by place (0: the place is empty).
struct UnitList
{
    Ident ident[kMaxUnits] = {};

    int count() const
    {
        int n = 0;
        for (const Ident i : ident) n += i != 0;
        return n;
    }
};

// out[i]: the place instance i plays, or -1.
inline void resolve(const Ident* wants, int n, const UnitList& units, int* out)
{
    bool exact[kMaxUnits] = {};
    for (int i = 0; i < n; ++i)
    {
        out[i] = -1;
        for (int u = 0; u < kMaxUnits && out[i] < 0; ++u)
            if (units.ident[u] && (!wants[i] || units.ident[u] == wants[i])) out[i] = u;
        if (wants[i] && out[i] >= 0) exact[out[i]] = true;
    }
    for (int i = 0; i < n; ++i)
        for (int u = 0; u < kMaxUnits && out[i] < 0; ++u)
            if (units.ident[u] && !exact[u] && identDevice(units.ident[u]) == identDevice(wants[i])) out[i] = u;
}

// DEVICE: the next unit there after place `u` (-1: the first), or -1.
inline int nextUnit(const UnitList& units, int u)
{
    for (int k = 1; k <= kMaxUnits; ++k)
    {
        const int v = (u + k) % kMaxUnits;
        if (units.ident[v]) return v;
    }
    return -1;
}

// Is there another unit than the one at place `u` (-1: the wanted one is missing)?
inline bool canSwitch(const UnitList& units, int u)
{
    const int next = nextUnit(units, u);
    return next >= 0 && next != u;
}

// "A", "B", ... with several units of this one's model, else "". By identity, so a unit keeps its letter
// whatever the order they were plugged in.
inline std::string unitLetter(const UnitList& units, int u)
{
    if (u < 0 || u >= kMaxUnits || !units.ident[u]) return "";
    int same = 0, before = 0;
    for (const Ident i : units.ident)
        if (i && identDevice(i) == identDevice(units.ident[u]))
        {
            ++same;
            before += i < units.ident[u];
        }
    return same > 1 ? std::string(1, (char) ('A' + before)) : "";
}

// "Digitakt II", "Digitakt II A" with two of them; "" for an empty place.
inline std::string unitName(const UnitList& units, int u)
{
    if (u < 0 || u >= kMaxUnits || !units.ident[u]) return "";
    const std::string letter = unitLetter(units, u);
    return deviceName(identDevice(units.ident[u])) + (letter.empty() ? "" : " " + letter);
}

// "2/3" with several units, else "".
inline std::string unitPlace(const UnitList& units, int u)
{
    const int n = units.count();
    if (u < 0 || u >= kMaxUnits || !units.ident[u] || n < 2) return "";
    int before = 0;
    for (int v = 0; v < u; ++v) before += units.ident[v] != 0;
    return std::to_string(before + 1) + "/" + std::to_string(n);
}

// Short, for file and track names: "DT2", "DT1", "DN2", "DN1", "AR", "TV", with the letter ("DT2A").
inline std::string unitTag(const UnitList& units, int u)
{
    if (u < 0 || u >= kMaxUnits || !units.ident[u]) return "";
    const Device d = identDevice(units.ident[u]);
    const char* tag = d == kDigitakt1 ? "DT1" : d == kDigitone2 ? "DN2" : d == kDigitone1 ? "DN1" : d == kRytm2 ? "AR" : d == kTonverk ? "TV" : "DT2";
    return tag + unitLetter(units, u);
}

// For BUILD's track names: "DT", "DN", "AR" or "TV"; the full tag ("DT2", "ARB") when another unit there would get the same;
// "" for a place without a unit (trackName() then goes by the device).
inline std::string trackPrefix(Device d) { return d == kDigitone2 || d == kDigitone1 ? "DN" : d == kRytm2 ? "AR" : d == kTonverk ? "TV" : "DT"; }
inline std::string trackPrefix(const UnitList& units, int u)
{
    if (u < 0 || u >= kMaxUnits || !units.ident[u]) return "";
    const std::string mine = trackPrefix(identDevice(units.ident[u]));
    for (int v = 0; v < kMaxUnits; ++v)
        if (v != u && units.ident[v] && trackPrefix(identDevice(units.ident[v])) == mine) return unitTag(units, u);
    return mine;
}

} // namespace dtb
