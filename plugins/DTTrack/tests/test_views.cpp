// test_views.cpp - which picture frame each page shows for the controls' values (views.h).
#include "views.h"
#include "cc_params.h"

#include <cstdio>
#include <string>

using namespace dtb;

namespace {

int g_failures = 0;
void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

} // namespace

int main()
{
    using namespace views;
    check(filterCurveFrame(0, 0) == 0 && filterCurveFrame(127, 127) == 127 && filterCurveFrame(64, 0) == 64,
          "filter_corners: (0,0)->0, (127,127)->127, (64,0)->64");

    bool centre = true;
    for (int d = 0; d < 128; ++d) centre &= filterEnvFrame(64, d) / kFenvDecaySteps == 4;
    check(centre, "env_depth_centre: Env Depth 64 is level 4 for any decay");
    check(filterEnvFrame(0, 0) / kFenvDecaySteps == 0 && filterEnvFrame(127, 0) / kFenvDecaySteps == 8,
          "env_depth_centre: 0 -> level 0, 127 -> level 8");
    check(filterEnvFrame(127, 127) == kFenvDepthLevels * kFenvDecaySteps - 1, "env frames end at the last frame");

    const auto depthLevel = [](int f) { return (f / kLfoSpeedSteps) % kLfoDepthLevels; };
    const auto speedStep = [](int f) { return f % kLfoSpeedSteps; };
    check(depthLevel(lfoFrame(0, 8192, 8192)) == 4 && speedStep(lfoFrame(0, 8192, 8192)) == 0,
          "lfo_centre: depth 8192 -> level 4, speed 8192 -> 1 period");
    check(speedStep(lfoFrame(0, 8192, 0)) == 2 && speedStep(lfoFrame(0, 8192, 16383)) == 2,
          "lfo_centre: speed 0 and 16383 -> 4 periods");
    check(depthLevel(lfoFrame(0, 0, 8192)) == 0 && depthLevel(lfoFrame(0, 16383, 8192)) == 8,
          "lfo_centre: depth extremes -> levels 0 and 8");

    check(filterEnvFrame(65, 0) / kFenvDecaySteps == 5 && filterEnvFrame(63, 0) / kFenvDecaySteps == 3,
          "small_depth_not_flat: Env Depth +-1 is level 3/5, not the flat line");
    check(depthLevel(lfoFrame(0, 8193, 8192)) == 5 && depthLevel(lfoFrame(0, 8191, 8192)) == 3,
          "small_depth_not_flat: LFO Depth +-1 is level 3/5, not the flat line");

    const int count = kLfoWaves * kLfoDepthLevels * kLfoSpeedSteps;
    bool inRange = true;
    for (int w = 0; w < kLfoWaves; ++w)
        for (int d : {0, 1, 8191, 8192, 8193, 16383})
            for (int s : {0, 2730, 2731, 8192, 13653, 16383})
                inRange &= lfoFrame(w, d, s) >= 0 && lfoFrame(w, d, s) < count;
    check(inRange && lfoFrame(kLfoWaves - 1, 16383, 0) == count - 1, "lfo_counts: every frame < 189, last is 188");

    check(srcWindowFrame(0, 0) == 0 && srcWindowFrame(127, 127) == kSrcStartSteps * kSrcLengthSteps - 1 &&
              srcWindowFrame(8, 0) == kSrcLengthSteps,
          "src_window: corners and one Start step");

    int c[cc::kCount];
    for (int i = 0; i < cc::kCount; ++i) c[i] = cc::kDefs[i].def;
    const Frames a = compute(c);
    c[control("f_freq")] = 10;
    c[control("l3_depth")] = 0;
    const Frames b = compute(c);
    check(a.fltrCurve != b.fltrCurve && b.fltrCurve == filterCurveFrame(10, c[control("f_reso")]),
          "compute_uses_controls: Freq moves the filter curve frame");
    check(a.lfo[2] != b.lfo[2] && a.lfo[0] == b.lfo[0], "compute_uses_controls: LFO3 depth moves only LFO3's frame");

    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
