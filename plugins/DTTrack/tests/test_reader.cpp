// test_reader.cpp - StreamReader fades and crossfades, against a fake bridge.
//
// The bridge's accessors (bridge.h) are defined here instead of linking bridge.cpp:
// a ring we fill ourselves, a model that says "the stream is at frame F now", and a
// clock we move by hand. Run: plugins/DTTrack/tests/run.sh
#include "reader.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

std::vector<float> g_ring(dtb::kRingFrames * dtb::kChannels, 0.0f);
uint64_t g_written = 0;      // frames written so far
double g_now = 100.0;        // seconds
double g_modelFrames = 0.0;  // the model: g_modelFrames at g_now, rate 48000
bool g_streaming = true;

// Fill channel pair `pair` (L and R) of frames [from, to) with fn(frame).
template <class Fn>
void fill(int pair, uint64_t from, uint64_t to, Fn fn)
{
    for (uint64_t f = from; f < to; ++f)
    {
        float* fr = &g_ring[(f & (dtb::kRingFrames - 1)) * dtb::kChannels];
        fr[pair * 2] = fr[pair * 2 + 1] = fn(f);
    }
}

} // namespace

namespace dtb {
State state() { return g_streaming ? kStreaming : kSearching; }
const float* ring() { return g_ring.data(); }
uint64_t written() { return g_written; }
bool model(Model& m) { m.time = g_now; m.frames = g_modelFrames; m.rate = kStreamRate; return true; }
double nowSeconds() { return g_now; }
} // namespace dtb

namespace {

constexpr int kBlock = 128;
int g_failures = 0;

void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

struct Rig
{
    dtb::StreamReader reader;
    float gain = 1.0f;
    std::vector<float> out;   // every left sample produced, silent blocks included
    int blocks = 0;

    Rig() { reader.prepare(kBlock); }

    // One host block: the stream advances by a block's worth (plus `jump` model frames),
    // with plenty written ahead of the read position.
    bool block(int source, double jump = 0.0)
    {
        const double dt = kBlock / 44100.0;
        g_now += dt;
        g_modelFrames += dt * dtb::kStreamRate + jump;
        g_written = (uint64_t) g_modelFrames;
        float l[kBlock] = {}, r[kBlock] = {};
        float* outs[2] = {l, r};
        const float target = 1.0f;
        const bool played = reader.process(nullptr, &source, 1, outs, kBlock, 4.0f, &gain, &target);
        out.insert(out.end(), l, l + kBlock);
        ++blocks;
        return played;
    }
};

float maxStep(const std::vector<float>& v, size_t from, size_t to)
{
    float m = 0.0f;
    for (size_t i = from + 1; i < to && i < v.size(); ++i) m = std::fmax(m, std::fabs(v[i] - v[i - 1]));
    return m;
}

void reset()
{
    std::fill(g_ring.begin(), g_ring.end(), 0.0f);
    g_now = 100.0;
    g_modelFrames = 20000.0;
    g_written = 20000;
    g_streaming = true;
}

// Source 1 (Track 1) = +1, Source 2 (Track 2) = -1, everywhere in the ring.
void fillDc()
{
    fill(1, 0, dtb::kRingFrames, [](uint64_t) { return 1.0f; });
    fill(2, 0, dtb::kRingFrames, [](uint64_t) { return -1.0f; });
}

void testFadeInAtStart()
{
    reset();
    fillDc();
    Rig rig;
    for (int i = 0; i < 6; ++i) rig.block(1);
    const float stepLimit = 1.5f / dtb::StreamReader::kFadeFrames;
    check(std::fabs(rig.out[0]) < 0.02f, "start: first sample is near silence");
    check(maxStep(rig.out, 0, rig.out.size()) <= stepLimit, "start: rises no faster than the 5 ms fade");
    check(std::fabs(rig.out.back() - 1.0f) < 1e-3f, "start: reaches full level");
}

void testSourceChangeCrossfades()
{
    reset();
    fillDc();
    Rig rig;
    for (int i = 0; i < 6; ++i) rig.block(1);
    const size_t at = rig.out.size();
    for (int i = 0; i < 6; ++i) rig.block(2);
    const float stepLimit = 2.5f / dtb::StreamReader::kFadeFrames;   // +1 -> -1 over the fade
    check(maxStep(rig.out, at - 1, rig.out.size()) <= stepLimit, "source change: crossfade, no jump");
    check(std::fabs(rig.out.back() + 1.0f) < 1e-3f, "source change: ends on the new source");
}

void testJumpCrossfades()
{
    reset();
    // A slow ramp along the stream: a jump of 100 ms lands on a very different value.
    fill(1, 0, dtb::kRingFrames, [](uint64_t f) { return (float) (f % 16384) / 16384.0f; });
    Rig rig;
    for (int i = 0; i < 8; ++i) rig.block(1);
    const size_t at = rig.out.size();
    rig.block(1, 4800.0);   // model jumps 100 ms ahead: resync
    for (int i = 0; i < 4; ++i) rig.block(1);
    // The ramp's own slope is ~1/16384 per stream frame; the jump is ~0.29. Crossfaded over
    // 220 frames it moves at most ~0.29/220 + slope per sample.
    check(maxStep(rig.out, at - 1, rig.out.size()) < 0.004f, "resync while playing: crossfade, no jump");
}

void testUnderrunFadesBackIn()
{
    reset();
    fillDc();
    Rig rig;
    for (int i = 0; i < 6; ++i) rig.block(1);
    g_streaming = false;
    check(!rig.block(1), "stream lost: block is silent");
    g_streaming = true;
    const size_t at = rig.out.size();
    for (int i = 0; i < 6; ++i) rig.block(1);
    const float stepLimit = 1.5f / dtb::StreamReader::kFadeFrames;
    check(std::fabs(rig.out[at]) < 0.02f, "recovery: starts near silence");
    check(maxStep(rig.out, at, rig.out.size()) <= stepLimit, "recovery: fades back in");
}

} // namespace

int main()
{
    testFadeInAtStart();
    testSourceChangeCrossfades();
    testJumpCrossfades();
    testUnderrunFadesBackIn();
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
