// cc_params.h - the Digitakt II controls DT Track puts on Q-Links, and when they are sent.
//
// CC numbers: Digitakt II manual OS 1.17, appendix B, as transcribed in Digitakt AI
// Performer (docs/knowledge/digitakt-2.md, devices/digitakt2/cc.json: "verified": false,
// only a few checked on a DT2). All go to the track's own channel.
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

#include <cstdint>

namespace dtb::cc {

enum class Kind : uint8_t { Value, Bipolar, HiRes, Switch, Dest, Wave };

struct Def
{
    const char* id;
    const char* name;   // screen name, about 8 characters
    int cc;
    int lsb;            // HiRes: the LSB CC; else -1
    Kind kind;
    int def;            // starting value (0..127, 0..16383 for HiRes, a choice index for Dest/Wave)
};

// Append only: the order is the controls' order (DTTrack.cpp maps it to parameter indices).
constexpr Def kDefs[] = {
    {"mute", "Mute", 94, -1, Kind::Switch, 0},
    // SOUND: FILTER
    {"f_freq", "Freq", 74, -1, Kind::Value, 127},
    {"f_reso", "Reso", 75, -1, Kind::Value, 0},
    {"f_env", "Env Depth", 77, -1, Kind::Bipolar, 64},
    {"f_decay", "F.Decay", 71, -1, Kind::Value, 64},
    // SOUND: AMP
    {"a_attack", "Attack", 79, -1, Kind::Value, 0},
    {"a_decay", "Decay", 81, -1, Kind::Value, 64},
    {"a_pan", "Pan", 90, -1, Kind::Bipolar, 64},
    {"a_volume", "Amp Vol", 89, -1, Kind::Value, 100},
    // SOUND: SRC
    {"s_tune", "Tune", 16, -1, Kind::Bipolar, 64},
    {"s_start", "Start", 20, -1, Kind::Value, 0},
    {"s_length", "Length", 21, -1, Kind::Value, 127},
    {"s_level", "Level", 23, -1, Kind::Value, 100},
    // SOUND: FX sends and drive
    {"x_delay", "Delay", 84, -1, Kind::Value, 0},
    {"x_reverb", "Reverb", 85, -1, Kind::Value, 0},
    {"x_chorus", "Chorus", 12, -1, Kind::Value, 0},
    {"x_drive", "Drive", 57, -1, Kind::Value, 0},
    // LFO 1 and 2
    {"l1_speed", "LFO1 Spd", 102, 58, Kind::HiRes, 8192},
    {"l1_depth", "LFO1 Dep", 109, 59, Kind::HiRes, 8192},
    {"l1_dest", "LFO1 Dst", 105, -1, Kind::Dest, 0},
    {"l1_wave", "LFO1 Wav", 106, -1, Kind::Wave, 0},
    {"l2_speed", "LFO2 Spd", 112, 60, Kind::HiRes, 8192},
    {"l2_depth", "LFO2 Dep", 119, 61, Kind::HiRes, 8192},
    {"l2_dest", "LFO2 Dst", 115, -1, Kind::Dest, 0},
    {"l2_wave", "LFO2 Wav", 116, -1, Kind::Wave, 0},
    // LFO 3 (added 2026-11-25; its parameters come after Read, see kLegacyCount)
    {"l3_speed", "LFO3 Spd", 78, 62, Kind::HiRes, 8192},
    {"l3_depth", "LFO3 Dep", 86, 63, Kind::HiRes, 8192},
    {"l3_dest", "LFO3 Dst", 28, -1, Kind::Dest, 0},
    {"l3_wave", "LFO3 Wav", 29, -1, Kind::Wave, 0},
};
constexpr int kCount = (int) (sizeof kDefs / sizeof kDefs[0]);
// The first kLegacyCount controls' parameters follow Transpose directly; the later ones were
// added after Status, Sample and Read existed, so their parameters come after Read (DTTrack.cpp).
constexpr int kLegacyCount = 25;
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

constexpr const char* kWaveNames[] = {"Tri", "Sine", "Square", "Saw", "Exp", "Ramp", "Random"};
constexpr int kWaveCount = 7;

inline int maxValue(const Def& d)
{
    switch (d.kind)
    {
        case Kind::HiRes: return 16383;
        case Kind::Switch: return 1;
        case Kind::Dest: return kDestCount - 1;
        case Kind::Wave: return kWaveCount - 1;
        default: return 127;
    }
}

// The CC value(s) for a parameter value: msb (and lsb for HiRes, else -1).
inline void toCC(const Def& d, int v, int& msb, int& lsb)
{
    lsb = -1;
    switch (d.kind)
    {
        case Kind::HiRes: msb = (v >> 7) & 127; lsb = v & 127; break;
        case Kind::Switch: msb = v ? 127 : 0; break;
        case Kind::Dest: msb = kDestCodes[v < 0 ? 0 : v >= kDestCount ? kDestCount - 1 : v]; break;
        default: msb = v & 127;
    }
}

// A CC from the Digitakt into a parameter value, given the current one. False: not this control.
inline bool fromCC(const Def& d, int ccNum, int value, int current, int& out)
{
    if (ccNum == d.cc)
    {
        switch (d.kind)
        {
            case Kind::HiRes: out = (value << 7) | (current & 127); return true;   // the LSB follows
            case Kind::Switch: out = value >= 64 ? 1 : 0; return true;
            case Kind::Dest:
                for (int i = 0; i < kDestCount; ++i)
                    if (kDestCodes[i] == value) { out = i; return true; }
                return false;
            case Kind::Wave: if (value >= kWaveCount) return false; out = value; return true;
            default: out = value; return true;
        }
    }
    if (d.kind == Kind::HiRes && ccNum == d.lsb)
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
    template <class Sink>
    void process(const int* values, int channel, int frames, Sink& sink)
    {
        now_ += frames;
        if (channel != channel_)
        {
            channel_ = channel;
            takeBaseline(values);   // a new target keeps its sound; turns from now on go out at once
        }
        if (quiet_ > 0 || channel < 0)
        {
            quiet_ = quiet_ > frames ? quiet_ - frames : 0;
            for (int i = 0; i < kCount; ++i) baseline_[i] = values[i];
            return;
        }
        for (int i = 0; i < kCount; ++i)
        {
            if (values[i] == baseline_[i] || now_ - lastSent_[i] < kMinFrames) continue;
            int msb, lsb;
            toCC(kDefs[i], values[i], msb, lsb);
            bool ok = sink.cc(channel, kDefs[i].cc, msb);
            if (lsb >= 0) ok = sink.cc(channel, kDefs[i].lsb, lsb) && ok;
            if (!ok) continue;   // the ring was full: try again next block
            baseline_[i] = values[i];
            lastSent_[i] = now_;
        }
    }

    // A CC the Digitakt sent on this instance's channel. Returns the parameter index it sets
    // and its new value in `value`, or -1 (not ours, or inside the echo guard).
    int inbound(int ccNum, int ccValue, const int* values, int& value)
    {
        for (int i = 0; i < kCount; ++i)
        {
            int v;
            if (!fromCC(kDefs[i], ccNum, ccValue, values[i], v)) continue;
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
};

} // namespace dtb::cc
