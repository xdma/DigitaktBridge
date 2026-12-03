// test_take_mix.cpp - the recorder's mix of one instance's pairs, straight from the 48 kHz ring.
// Run: plugins/DTTrack/tests/run.sh
#include "take_mix.h"

#include <cmath>
#include <cstdio>
#include <vector>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

static bool near(float a, float b) { return std::fabs(a - b) < 1e-5f; }

int main()
{
    std::vector<float> ring((size_t) dtb::kRingFrames * dtb::kChannels, 0.0f);
    for (int f = 0; f < dtb::kRingFrames; ++f)
    {
        float* fr = &ring[(size_t) f * dtb::kChannels];
        fr[2] = 0.25f; fr[3] = -0.25f;   // pair 1 (Track 1)
        fr[6] = 0.5f;  fr[7] = -0.5f;    // pair 3 (Track 3)
        fr[4] = 9.0f;  fr[5] = 9.0f;     // pair 2: not in the mask
    }
    const uint32_t both = (1u << 1) | (1u << 3);

    // Steady: the sum times the gain.
    dtb::rec::TakeMix m;
    m.start(both, 2.0f);
    std::vector<float> out(2 * 1000);
    m.mix(ring.data(), 5000, 1000, both, 2.0f, out.data());
    bool steady = true;
    for (int i = 0; i < 1000; ++i) steady = steady && near(out[2 * i], 1.5f) && near(out[2 * i + 1], -1.5f);
    CHECK(steady);

    // Pair 3 off: from 1.5 to 0.5 over exactly 240 frames, monotonic.
    m.mix(ring.data(), 6000, 1000, 1u << 1, 2.0f, out.data());
    bool mono = true;
    for (int i = 1; i < 1000; ++i) mono = mono && out[2 * i] <= out[2 * (i - 1)] + 1e-6f;
    CHECK(mono);
    CHECK(out[2 * 238] > 0.5f + 1e-4f);
    CHECK(near(out[2 * 239], 0.5f));
    CHECK(near(out[2 * 999], 0.5f));

    // Across the ring's wrap: the right frames.
    for (int f = 0; f < dtb::kRingFrames; ++f) ring[(size_t) f * dtb::kChannels + 2] = (float) f;
    dtb::rec::TakeMix w;
    w.start(1u << 1, 1.0f);
    std::vector<float> o(2 * 20);
    const uint64_t from = 3ull * dtb::kRingFrames - 10;   // stream frames grow past the ring size
    w.mix(ring.data(), from, 20, 1u << 1, 1.0f, o.data());
    bool wrap = true;
    for (int i = 0; i < 20; ++i) wrap = wrap && near(o[2 * i], (float) ((from + i) & (dtb::kRingFrames - 1)));
    CHECK(wrap);

    // Gain moves smoothly toward a new target.
    dtb::rec::TakeMix g;
    for (int f = 0; f < dtb::kRingFrames; ++f) ring[(size_t) f * dtb::kChannels + 2] = 0.25f;
    g.start(1u << 1, 1.0f);
    g.mix(ring.data(), 0, 1000, 1u << 1, 2.0f, out.data());
    CHECK(out[0] > 0.25f && out[0] < 0.26f);
    CHECK(out[2 * 999] > out[2 * 500] && out[2 * 999] < 0.5f);

    std::printf(g_fail ? "%d FAILED\n" : "ok\n", g_fail);
    return g_fail ? 1 : 0;
}
