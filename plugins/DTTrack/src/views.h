// views.h - which frame of each page's picture to show, from the controls' values.
//
// The pictures are film strips drawn by tools/make_views.py, which reads the constants
// below (one `constexpr int kName = N;` per line) so plugin and pictures agree. A picture
// that depends on one control binds that control directly in the skin; the ones here
// depend on two or three and go through hidden frame parameters (DTTrack.cpp).
//
// Inputs are parameter values: 0..127, Bipolar 64 = 0, HiRes 0..16383 with 8192 = 0, Wave 0..6.
#pragma once

#include "cc_params.h"

namespace dtb::views {

constexpr int kSrcStartSteps = 16;
constexpr int kSrcLengthSteps = 16;
constexpr int kFltrFreqSteps = 32;
constexpr int kFltrResoSteps = 4;
constexpr int kFenvDepthLevels = 9;
constexpr int kFenvDecaySteps = 16;
constexpr int kLfoWaves = 7;
constexpr int kLfoDepthLevels = 9;
constexpr int kLfoSpeedSteps = 3;
constexpr int kFrameParams = 6;

static_assert(kLfoWaves == cc::kWaveCount, "one picture per LFO wave");

inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
inline int steps(int v0_127, int n) { return clampi(v0_127, 0, 127) * n / 128; }

// A signed amount (value - centre, over +-range) as one of `levels` (odd) levels. Only the exact
// centre is the middle (flat) level: any other amount shows at least one step, so a small depth
// that is heard is also seen.
inline int level(int value, int centre, int range, int levels)
{
    const int half = levels / 2;
    if (value == centre) return half;
    const double x = (double) (value - centre) / range * half;
    int n = (int) (x < 0 ? -x + 0.5 : x + 0.5);
    if (n < 1) n = 1;
    return clampi(half + (x < 0 ? -n : n), 0, levels - 1);
}

// SRC: the played window over the waveform, Start x Length.
inline int srcWindowFrame(int start, int length)
{
    return steps(start, kSrcStartSteps) * kSrcLengthSteps + steps(length, kSrcLengthSteps);
}

// FLTR: the response curve, Freq x Reso.
inline int filterCurveFrame(int freq, int reso)
{
    return steps(freq, kFltrFreqSteps) * kFltrResoSteps + steps(reso, kFltrResoSteps);
}

// FLTR: the filter envelope, Env Depth (bipolar) x F.Decay.
inline int filterEnvFrame(int envDepth, int fDecay)
{
    return level(envDepth, 64, 64, kFenvDepthLevels) * kFenvDecaySteps + steps(fDecay, kFenvDecaySteps);
}

// LFOn: the wave, Wave x Depth (hi-res, bipolar) x Speed (1, 2 or 4 periods by |speed|).
inline int lfoFrame(int wave, int depth, int speed)
{
    const int s = speed - 8192 < 0 ? 8192 - speed : speed - 8192;
    const int periods = s < 2731 ? 0 : s < 5461 ? 1 : 2;
    return (clampi(wave, 0, kLfoWaves - 1) * kLfoDepthLevels + level(depth, 8192, 8192, kLfoDepthLevels)) * kLfoSpeedSteps +
           periods;
}

struct Frames
{
    int src, fltrCurve, fltrEnv, lfo[3];
};

constexpr int control(const char* id)
{
    for (int i = 0; i < cc::kCount; ++i)
    {
        const char* a = cc::kDefs[i].id;
        const char* b = id;
        while (*a && *a == *b) { ++a; ++b; }
        if (*a == *b) return i;
    }
    return -1;
}

// All frames from the controls' values (indexed like cc::kDefs).
inline Frames compute(const int* c)
{
    constexpr int start = control("s_start"), length = control("s_length"), freq = control("f_freq"),
                  reso = control("f_reso"), env = control("f_env"), fdec = control("f_decay");
    constexpr int lfo[3][3] = {{control("l1_wave"), control("l1_depth"), control("l1_speed")},
                               {control("l2_wave"), control("l2_depth"), control("l2_speed")},
                               {control("l3_wave"), control("l3_depth"), control("l3_speed")}};
    static_assert(start >= 0 && length >= 0 && freq >= 0 && reso >= 0 && env >= 0 && fdec >= 0 && lfo[2][2] >= 0,
                  "every picture's control exists");
    Frames f{};
    f.src = srcWindowFrame(c[start], c[length]);
    f.fltrCurve = filterCurveFrame(c[freq], c[reso]);
    f.fltrEnv = filterEnvFrame(c[env], c[fdec]);
    for (int i = 0; i < 3; ++i) f.lfo[i] = lfoFrame(c[lfo[i][0]], c[lfo[i][1]], c[lfo[i][2]]);
    return f;
}

} // namespace dtb::views
