// test_device.cpp - a first Digitakt's Overbridge frame in the Digitakt II's layout (device.h).
#include "device.h"
#include "source_set.h"

#include <cstdio>
#include <string>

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
    using namespace dtb;
    float in[dt1::kOutputs], out[42];
    for (int c = 0; c < dt1::kOutputs; ++c) in[c] = (float) (c + 1);
    for (float& x : out) x = -1.0f;
    dt1::toCanonical(in, out);
    check(out[0] == 1 && out[1] == 2, "main L/R in pair 0");
    bool tracks = true;
    for (int t = 1; t <= 8; ++t) tracks &= out[2 * t] == (float) (t + 2) && out[2 * t + 1] == (float) (t + 2);
    check(tracks, "mono Track n on both sides of pair n");
    bool silent = true;
    for (int c = 18; c < 40; ++c) silent &= out[c] == 0.0f;
    check(silent, "Track 9-16, Delay, Reverb, Chorus: zero");
    check(out[40] == 11 && out[41] == 12, "input L/R in pair 20");

    check(trackCount(kDigitakt1) == 8 && trackCount(kDigitakt2) == 16 && trackCount(kNoDevice) == 16, "track counts");
    check(pairsOf(kDigitakt1) == (sources::kMain | 0x1feu | (1u << 20)), "DT1 pairs: Main, Track 1-8, Input");
    check(pairsOf(kDigitakt2) == sources::kAll, "DT2 pairs: all 21");
    check(pairsOf(kDigitone2) == sources::kAll && trackCount(kDigitone2) == 16, "Digitone II: the Digitakt II's layout");
    check(audioOnly(kDigitone2) && !audioOnly(kDigitakt1) && !audioOnly(kDigitakt2) && !audioOnly(kNoDevice),
          "audio only: the Digitone II alone");
    check(std::string(deviceName(kDigitone2)) == "Digitone II", "Digitone II: its name");

    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
