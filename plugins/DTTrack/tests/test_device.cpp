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

    // Analog Rytm MKII: a DT1's channels, 12 MIDI tracks on 8 outputs.
    check(pairsOf(kRytm2) == pairsOf(kDigitakt1) && smallLayout(kRytm2) && !audioOnly(kRytm2), "Rytm: Main, 8 outputs, Input");
    check(trackCount(kRytm2) == 12, "Rytm: 12 MIDI tracks");
    const int want[8] = {0, 1, 2, 4, 5, 6, 8, 10};
    bool pads = autoTrack(kRytm2, -1) == -1 && autoTrack(kRytm2, 8) == -1;
    for (int p = 0; p < 8; ++p) pads &= autoTrack(kRytm2, p) == want[p] && autoTrack(kDigitakt1, p) == p && autoTrack(kDigitakt2, p + 8) == p + 8;
    check(pads, "Rytm: each pad's (first) MIDI track; a Digitakt's pads are its tracks");
    // Every one of the 12 tracks is a pad's first track or that one's partner, once.
    unsigned seen = 0;
    for (int p = 0; p < 8; ++p)
    {
        const int t = autoTrack(kRytm2, p), o = ar2::partner(t);
        seen += 1u << t;
        if (o >= 0) seen += 1u << o;
        const std::string name = std::string(ar2::kTrackNames[t]) + (o >= 0 ? std::string("/") + ar2::kTrackNames[o] : "");
        pads &= name == ar2::kPadNames[p];
    }
    check(seen == 0xfffu && pads, "Rytm: pads cover the 12 tracks once, names agree");
    check(triggerNote(kRytm2, 11) == 11 && triggerNote(kRytm2, -1) == -1 && triggerNote(kDigitakt2, 3) == -1 && triggerNote(kNoDevice, 3) == -1,
          "Rytm: a trigger note per track; a Digitakt has none");
    check(!hasSampleNames(kRytm2) && hasSampleNames(kDigitakt1) && hasSampleNames(kDigitakt2) && hasSampleNames(kNoDevice), "Rytm: no sample names");

    // The first Digitone: 4 stereo tracks between Main and Input (Overwitch's devices.json, pid 2870).
    for (int c = 0; c < dn1::kOutputs; ++c) in[c] = (float) (c + 1);
    for (float& x : out) x = -1.0f;
    dn1::toCanonical(in, out);
    bool same = true, none = true;
    for (int c = 0; c < 10; ++c) same &= out[c] == (float) (c + 1);
    for (int c = 10; c < 40; ++c) none &= out[c] == 0.0f;
    check(same, "Digitone 1: Main and Tracks 1-4 L/R in pairs 0-4");
    check(none && out[40] == 11 && out[41] == 12, "Digitone 1: Input in pair 20, the rest zero");
    check(trackCount(kDigitone1) == 4 && pairsOf(kDigitone1) == (sources::kMain | 0x1eu | (1u << 20)), "Digitone 1: Main, Track 1-4, Input");
    check(smallLayout(kDigitone1) && !audioOnly(kDigitone1) && !hasSampleNames(kDigitone1), "Digitone 1: small screen, MIDI, no sample names");
    check(autoTrack(kDigitone1, 3) == 3 && triggerNote(kDigitone1, 3) == -1, "Digitone 1: pads are its tracks, notes keep their pitch");
    check(makeupDb(kDigitone1) == 0.0f && makeupDb(kDigitakt1) == 9.0f && makeupDb(kDigitakt2) == 9.0f && makeupDb(kNoDevice) == 9.0f,
          "Digitone 1: its tracks are as loud as in its Main, no make-up gain");
    check(std::string(deviceName(kDigitone1)) == "Digitone 1", "Digitone 1: its name");

    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
