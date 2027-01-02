// cc_params.h - the Digitakt controls DT Track puts on Q-Links, and when they are sent.
//
// CC numbers: Digitakt II manual OS 1.17, appendix B, as transcribed in Digitakt AI
// Performer (docs/knowledge/digitakt-2.md, devices/digitakt2/cc.json: "verified": false,
// only a few checked on a DT2). All go to the track's own channel.
// The first Digitakt (cc1, kDestCodes1): AMP, the FX sends and both LFOs were read off a DT1
// (OS 1.54) on 2026-11-26 by turning its encoders. SRC and FILTER
// (the same numbers as on the Digitakt II) come from Performer's echo check of a DT1 (2026-10-30,
// docs/hardware-notes.md). It sends no LSBs, so DT Track sends it the MSB only. It has no chorus
// and no LFO3: those send nothing.
// The Analog Rytm MKII (Def::ar, beta, 2026-12-24): never checked on a unit. From the Analog Rytm MKI manual
// (OS 1.71, appendix C), which midi.guide's Rytm MKII table repeats number for number. One LFO, no chorus; Length is
// its sample END. Its LFO destination codes (0-41) are published nowhere, so LFO1 Dst sends nothing. CCs 16-23
// are the SYNTH page there, a different parameter on every machine: no control uses them.
// The first Digitone (Def::dn, 2026-12-29): read off a unit by turning its encoders (Performer, 2026-11-08,
// devices/digitone/cc.json); its manual (OS 1.44, appendix B) has the same numbers. It sends an
// LSB (32 above) with every continuous one, so the LFOs' speed and depth go out with theirs.
// SRC's four controls and LFO3 have no counterpart. Its LFO destinations are its own (FM operators) and their codes are
// not checked, so LFO1 Dst and LFO2 Dst send nothing. Its CC 74 is the filter's type, not Freq.
// The Digitone II (Def::dn2, beta, 2027-01-01): never checked on a unit. Its manual (OS 1.12, appendix C) and midi.guide agree
// on every number. It has NO LSBs: 58-63, a Digitakt II's LFO LSBs, are SYN knobs there. Pan and Volume are swapped against the
// Digitakt II. SRC has no counterpart, LFO3 has no CCs, and the codes of its LFO destinations are published nowhere
// (probably the Digitakt II's + 31: Freq would read 67 on CC 105), so the LFO Dst controls send nothing.
// The Tonverk (Def::tv, beta, 2027-01-01): never checked on a unit. From its manual (OS 1.5.2, appendix D). No LSBs. Delay, Reverb and
// Chorus are its Send 1-3, Level is the track's. Start and Length differ between its machines, and an LFO's wave and destination
// have no CCs: those send nothing. On a track with subtracks most of its voice's CCs do nothing.
//
// When a value goes out (Dima's rule, 2026-11-25): only when it changes after load. The
// current values become the baseline, without sending, after construction, state or
// program load and prepare, and for kQuietFrames after those (the MPC writes loaded values
// again shortly after a project load); and on a Source change (no quiet time then: a turn
// right after the switch must reach the new track). A value that differs from
// its baseline is sent and becomes the baseline; at most every kMinFrames per control, the
// newest value winning. Values the Digitakt sends (its encoders) become value and baseline
// both, so they are not sent back; and for kGuardFrames after DT Track sent a control, what
// the Digitakt sends for it is ignored (a late echo must not pull the knob back).
//
// Audio thread only, no allocation.
#pragma once

#include <cstddef>
#include <cstdint>

#include "device.h"

namespace dtb::cc {

enum class Kind : uint8_t { Value, Bipolar, HiRes, Dest, Wave };

// A control on the Analog Rytm MKII: its CC (-1: it has none), LSB, and the range it takes.
struct Rytm
{
    int cc = -1, lsb = -1, lo = 0, hi = 127;
};

struct Def
{
    const char* id;
    const char* name;   // screen name, about 8 characters
    int cc;
    int lsb;            // HiRes: the LSB CC; else -1
    Kind kind;
    int def;            // starting value (0..127, 0..16383 for HiRes, a choice index for Dest/Wave)
    int cc1;            // the first Digitakt's CC (no LSB); -1: it has no such control
    Rytm ar;
    int dn = -1;        // the first Digitone's CC (HiRes: its LSB is 32 above); -1: it has no such control
    int dn2 = -1;       // the Digitone II's CC (no LSB); -1: it has no such control
    int tv = -1;        // the Tonverk's CC (no LSB); -1: it has no such control
};

// The order is the controls' order (DTTrack.cpp maps it to parameter indices).
// No Mute (removed 2026-11-26): one switch per instance cannot show a per-track state, and the
// Digitakt does not report its mutes. Mute with the MPC channel instead.
constexpr Def kDefs[] = {
    // SOUND: FILTER
    {"f_freq", "Freq", 74, -1, Kind::Value, 127, 74, {74}, 23, 16, 74},
    {"f_reso", "Reso", 75, -1, Kind::Value, 0, 75, {75}, 24, 17, 75},
    {"f_env", "Env Depth", 77, -1, Kind::Bipolar, 64, 77, {77}, 25, 24, 77},
    {"f_decay", "F.Decay", 71, -1, Kind::Value, 64, 71, {71}, 71, 21, 71},
    // SOUND: AMP
    {"a_attack", "Attack", 79, -1, Kind::Value, 0, 78, {78}, 104, 84, 83},
    {"a_decay", "Decay", 81, -1, Kind::Value, 64, 80, {80}, 105, 86, 85},
    {"a_pan", "Pan", 90, -1, Kind::Bipolar, 64, 10, {10}, 10, 89, 10},
    {"a_volume", "Amp Vol", 89, -1, Kind::Value, 100, 7, {7}, 7, 90, 89},
    // SOUND: SRC
    {"s_tune", "Tune", 16, -1, Kind::Bipolar, 64, 16, {24, -1, 40, 88}, -1, -1, 16},
    {"s_start", "Start", 20, -1, Kind::Value, 0, 20, {28, -1, 0, 120}, -1, -1, -1},
    {"s_length", "Length", 21, -1, Kind::Value, 127, 21, {29, -1, 0, 120}, -1, -1, -1},
    {"s_level", "Level", 23, -1, Kind::Value, 100, 23, {31}, -1, -1, 95},
    // SOUND: FX sends and drive
    {"x_delay", "Delay", 84, -1, Kind::Value, 0, 82, {82}, 13, 30, 44},
    {"x_reverb", "Reverb", 85, -1, Kind::Value, 0, 83, {83}, 14, 31, 45},
    {"x_chorus", "Chorus", 12, -1, Kind::Value, 0, -1, {}, 12, 29, 46},
    {"x_drive", "Drive", 57, -1, Kind::Value, 0, 81, {81}, 9, 81, 88},
    // LFO 1 and 2
    {"l1_speed", "LFO1 Spd", 102, 58, Kind::HiRes, 8192, 102, {102}, 28, 102, 102},
    {"l1_depth", "LFO1 Dep", 109, 59, Kind::HiRes, 8192, 109, {109, 118}, 29, 109, 104},
    {"l1_dest", "LFO1 Dst", 105, -1, Kind::Dest, 0, 105, {}, -1, -1, -1},
    {"l1_wave", "LFO1 Wav", 106, -1, Kind::Wave, 0, 106, {106}, 111, 106, -1},
    {"l2_speed", "LFO2 Spd", 112, 60, Kind::HiRes, 8192, 112, {}, 30, 111, 105},
    {"l2_depth", "LFO2 Dep", 119, 61, Kind::HiRes, 8192, 119, {}, 31, 118, 107},
    {"l2_dest", "LFO2 Dst", 115, -1, Kind::Dest, 0, 115, {}, -1, -1, -1},
    {"l2_wave", "LFO2 Wav", 116, -1, Kind::Wave, 0, 116, {}, 117, 115, -1},
    // LFO 3 (added 2026-11-25; its parameters come after Read, see kLegacyCount)
    {"l3_speed", "LFO3 Spd", 78, 62, Kind::HiRes, 8192, -1, {}, -1, -1, -1},
    {"l3_depth", "LFO3 Dep", 86, 63, Kind::HiRes, 8192, -1, {}, -1, -1, -1},
    {"l3_dest", "LFO3 Dst", 28, -1, Kind::Dest, 0, -1, {}, -1, -1, -1},
    {"l3_wave", "LFO3 Wav", 29, -1, Kind::Wave, 0, -1, {}, -1, -1, -1},
};
constexpr int kCount = (int) (sizeof kDefs / sizeof kDefs[0]);
// The first kLegacyCount controls' parameters follow Transpose directly; the later ones were
// added after Status, Sample and Read existed, so their parameters come after Read (DTTrack.cpp).
constexpr int kLegacyCount = 24;
static_assert(kCount == kLegacyCount + 4, "LFO3 appended after the legacy controls");

// LFO destinations: screen label and the CC value the Digitakt II takes for it (codes read
// off the DT2's screen on 2026-11-02, Performer's Digitakt2Ob.kt).
constexpr const char* kDestNames[] = {
    "None",
    "Tune", "Play Md", "Bank", "Slot", "Start", "Length", "Loop", "Level",
    "Flt Type", "Freq", "Reso", "Env Dep", "Env Dly", "F.Atk", "F.Dec", "F.Sus", "F.Rel", "Env Rst",
    "Base", "Width", "BW Rte", "Key Trk",
    "A.Atk", "A.Hold", "A.Dec", "A.Sus", "A.Rel", "Dly Snd", "Rev Snd", "Cho Snd", "Pan", "Volume",
    "Bit Red", "SRR", "SRR Rte", "Drive", "OD Rte",
};
constexpr uint8_t kDestCodes[] = {
    0,
    25, 26, 29, 30, 31, 32, 33, 34,
    35, 36, 37, 38, 39, 40, 41, 42, 43, 44,
    45, 46, 47, 48,
    50, 51, 52, 53, 54, 55, 56, 57, 58, 59,
    64, 65, 66, 67, 68,
};
constexpr int kDestCount = (int) (sizeof kDestCodes / sizeof kDestCodes[0]);
static_assert(sizeof kDestNames / sizeof kDestNames[0] == kDestCount, "one name per destination");

// The same destinations on the first Digitakt (the codes its LFO1/LFO2 DEST encoders send; names
// from Performer's DigitaktOb.kt, checked against the DT1 screen). -1: a Digitakt (1) has no such
// destination (it is not sent; the knob shows "n/a"). Its LFO2 can also aim at LFO1 (codes 1-8):
// not offered, as on the Digitakt II.
constexpr int8_t kDestCodes1[] = {
    0,
    17, 18, -1, 20, 21, 22, 23, 24,
    -1, 26, 27, 28, 35, 29, 30, 31, 32, -1,
    33, 34, -1, -1,
    38, 39, 40, -1, -1, 42, 43, -1, 44, 45,
    19, 36, 37, 41, -1,
};
static_assert(sizeof kDestCodes1 == (size_t) kDestCount, "one DT1 code per destination");

constexpr const char* kWaveNames[] = {"Tri", "Sine", "Square", "Saw", "Exp", "Ramp", "Random"};
constexpr int kWaveCount = 7;

inline int maxValue(const Def& d)
{
    switch (d.kind)
    {
        case Kind::HiRes: return 16383;
        case Kind::Dest: return kDestCount - 1;
        case Kind::Wave: return kWaveCount - 1;
        default: return 127;
    }
}

// The control's CC numbers on this device (an unknown one counts as a Digitakt II).
// -1: none (no such control; no LSB).
inline int ccOf(const Def& d, Device dev)
{
    switch (dev)
    {
        case kDigitakt1: return d.cc1;
        case kRytm2: return d.ar.cc;
        case kDigitone1: return d.dn;
        case kDigitone2: return d.dn2;
        case kTonverk: return d.tv;
        default: return d.cc;
    }
}
inline int lsbOf(const Def& d, Device dev)
{
    if (dev == kDigitone1) return d.kind == Kind::HiRes && d.dn >= 0 ? d.dn + 32 : -1;
    return dev == kDigitakt1 || dev == kDigitone2 || dev == kTonverk ? -1 : dev == kRytm2 ? d.ar.lsb : d.lsb;
}

// A 7-bit value as this device takes it (a Rytm's Tune is 40-88, its Start and End 0-120).
inline int inRange(const Def& d, int v, Device dev)
{
    if (dev != kRytm2 || d.kind == Kind::HiRes) return v;
    return v < d.ar.lo ? d.ar.lo : v > d.ar.hi ? d.ar.hi : v;
}

inline int destCode(int choice, Device dev)
{
    const int i = choice < 0 ? 0 : choice >= kDestCount ? kDestCount - 1 : choice;
    return dev == kDigitakt1 ? kDestCodes1[i] : kDestCodes[i];
}

// Does this Digitakt have the control at this value? (No: nothing is sent, the knob shows "n/a".)
inline bool available(const Def& d, int v, Device dev)
{
    return ccOf(d, dev) >= 0 && (d.kind != Kind::Dest || destCode(v, dev) >= 0);
}

// The CC value(s) for a parameter value: msb (and lsb for HiRes where the device has one, else -1).
// False: this Digitakt has no such control or destination (nothing to send).
inline bool toCC(const Def& d, int v, int& msb, int& lsb, Device dev = kDigitakt2)
{
    lsb = -1;
    if (!available(d, v, dev)) return false;
    switch (d.kind)
    {
        case Kind::HiRes: msb = (v >> 7) & 127; if (lsbOf(d, dev) >= 0) lsb = v & 127; break;
        case Kind::Dest: msb = destCode(v, dev); break;
        default: msb = inRange(d, v & 127, dev);
    }
    return true;
}

// A CC from the Digitakt into a parameter value, given the current one. False: not this control.
inline bool fromCC(const Def& d, int ccNum, int value, int current, int& out, Device dev = kDigitakt2)
{
    const int cc = ccOf(d, dev), lsb = lsbOf(d, dev);
    if (cc >= 0 && ccNum == cc)
    {
        switch (d.kind)
        {
            case Kind::HiRes: out = (value << 7) | (current & 127); return true;   // the LSB follows
            case Kind::Dest:
                for (int i = 0; i < kDestCount; ++i)
                    if (destCode(i, dev) == value) { out = i; return true; }
                return false;
            case Kind::Wave: if (value >= kWaveCount) return false; out = value; return true;
            default: out = value; return true;
        }
    }
    if (d.kind == Kind::HiRes && lsb >= 0 && ccNum == lsb)
    {
        out = (current & ~127) | value;
        return true;
    }
    return false;
}

class Sender
{
public:
    static constexpr int kQuietFrames = 22050;   // 0.5 s at 44.1 kHz
    static constexpr int kMinFrames = 441;       // 10 ms: at most 100 sends per second per control
    static constexpr int kGuardFrames = 2205;    // 50 ms

    // After construction, state/program load, prepare: take values as the baseline, quietly.
    void rebaseline(const int* values)
    {
        takeBaseline(values);
        quiet_ = kQuietFrames;
    }

    // Once per block: values = the parameters now. Sink: bool cc(ch, cc, value).
    // dev: the Digitakt on the port (kNoDevice: none found yet, nothing goes out).
    template <class Sink>
    void process(const int* values, int channel, int frames, Sink& sink, Device dev = kDigitakt2)
    {
        now_ += frames;
        if (channel != channel_ || dev != dev_)
        {
            channel_ = channel;
            dev_ = dev;
            takeBaseline(values);   // a new target keeps its sound; turns from now on go out at once
        }
        if (quiet_ > 0 || channel < 0 || dev == kNoDevice)
        {
            quiet_ = quiet_ > frames ? quiet_ - frames : 0;
            for (int i = 0; i < kCount; ++i) baseline_[i] = values[i];
            return;
        }
        for (int i = 0; i < kCount; ++i)
        {
            if (values[i] == baseline_[i] || now_ - lastSent_[i] < kMinFrames) continue;
            int msb, lsb;
            if (!toCC(kDefs[i], values[i], msb, lsb, dev))
            {
                baseline_[i] = values[i];   // not on this Digitakt: nothing to send
                continue;
            }
            bool ok = sink.cc(channel, ccOf(kDefs[i], dev), msb);
            if (lsb >= 0) ok = sink.cc(channel, lsbOf(kDefs[i], dev), lsb) && ok;
            if (!ok) continue;   // the ring was full: try again next block
            baseline_[i] = values[i];
            lastSent_[i] = now_;
        }
    }

    // A CC the Digitakt sent on this instance's channel. Returns the parameter index it sets
    // and its new value in `value`, or -1 (not ours, or inside the echo guard).
    int inbound(int ccNum, int ccValue, const int* values, int& value, Device dev = kDigitakt2)
    {
        if (dev == kNoDevice) return -1;   // which numbers mean what depends on the model
        for (int i = 0; i < kCount; ++i)
        {
            int v;
            if (!fromCC(kDefs[i], ccNum, ccValue, values[i], v, dev)) continue;
            if (now_ - lastSent_[i] < kGuardFrames) return -1;
            baseline_[i] = v;
            value = v;
            return i;
        }
        return -1;
    }

private:
    void takeBaseline(const int* values)
    {
        for (int i = 0; i < kCount; ++i) baseline_[i] = values[i];
    }

    int baseline_[kCount] = {};
    int64_t lastSent_[kCount] = {};
    int64_t now_ = 1 << 20;   // (so the guard and rate limit start open)
    int quiet_ = kQuietFrames;
    int channel_ = -2;
    Device dev_ = kDigitakt2;
};

} // namespace dtb::cc
