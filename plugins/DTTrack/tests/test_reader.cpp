// test_reader.cpp - StreamReader fades and crossfades, against a fake bridge.
//
// The bridge's accessors (bridge.h) are defined here instead of linking bridge.cpp:
// a ring we fill ourselves, a model that says "the stream is at frame F now", and a
// clock we move by hand. Run: plugins/DTTrack/tests/run.sh
#include "reader.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>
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
int g_modelFails = 0;   // the next N model reads fail (lost to the writer)
bool model(Model& m)
{
    if (g_modelFails > 0) { --g_modelFails; return false; }
    m.time = g_now; m.frames = g_modelFrames; m.rate = kStreamRate;
    return true;
}
double nowSeconds() { return g_now; }
Timeline g_timeline;
Timeline& timeline() { return g_timeline; }
double g_maxTarget = 0.0;   // what the other (fake) instances ask for
double sharedTarget(double own) { return own > g_maxTarget ? own : g_maxTarget; }
} // namespace dtb

namespace {

constexpr int kBlock = 128;
int g_failures = 0;

void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// A new host cycle: time and stream advance by one block.
void advance(double jump = 0.0)
{
    const double dt = kBlock / 44100.0;
    g_now += dt;
    g_modelFrames += dt * dtb::kStreamRate + jump;
    g_written = (uint64_t) g_modelFrames;
}

struct Rig
{
    dtb::StreamReader reader;
    float gain = 1.0f;
    std::vector<float> out;   // every left sample produced, silent blocks included
    int blocks = 0;

    float extra = 4.0f;
    dtb::InstanceStats slot;
    Rig() { reader.prepare(kBlock); }

    // One host block: the stream advances by a block's worth (plus `jump` model frames),
    // with plenty written ahead of the read position.
    bool block(int source, double jump = 0.0)
    {
        advance(jump);
        return play(source);
    }

    // This instance's process() within the current cycle.
    bool play(int source)
    {
        float l[kBlock] = {}, r[kBlock] = {};
        float* outs[2] = {l, r};
        const float target = 1.0f;
        const bool played = reader.process(&slot, &source, 1, outs, kBlock, extra, &gain, &target);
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
    dtb::g_timeline.invalidate();
    dtb::g_maxTarget = 0.0;
    dtb::g_modelFails = 0;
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


// A signal that differs at every stream frame, so any misalignment shows.
void fillNoise()
{
    fill(1, 0, dtb::kRingFrames, [](uint64_t f) {
        uint32_t x = (uint32_t) (f * 2654435761u);
        x ^= x >> 13;
        return ((float) (x & 0xffff) / 32768.0f) - 1.0f;
    });
}

// Last block of each rig, compared sample by sample.
bool sameLastBlock(const Rig& a, const Rig& b)
{
    if (a.out.size() < kBlock || b.out.size() < kBlock) return false;
    for (int i = 0; i < kBlock; ++i)
        if (a.out[a.out.size() - kBlock + i] != b.out[b.out.size() - kBlock + i]) return false;
    return true;
}

void testTwoInstancesAligned()
{
    reset();
    fillNoise();
    Rig a, b;
    for (int i = 0; i < 10; ++i) { advance(); a.play(1); }
    // b joins later, called 0.2 ms after a in the same cycle (sequential calls on one thread).
    bool same = true;
    for (int i = 0; i < 20; ++i)
    {
        advance();
        a.play(1);
        g_now += 0.0002;
        b.play(1);
        if (i >= 2 && !sameLastBlock(a, b)) same = false;
    }
    check(same, "alignment: a later instance reads bit-identical samples");
}

void testCalledBeforeTheOther()
{
    reset();
    fillNoise();
    Rig a, b;
    for (int i = 0; i < 10; ++i) { advance(); a.play(1); }
    // b runs first in each cycle (0.2 ms before a): it computes the cycle, a copies it.
    bool same = true;
    for (int i = 0; i < 20; ++i)
    {
        advance();
        b.play(1);
        g_now += 0.0002;
        a.play(1);
        if (i >= 2 && !sameLastBlock(a, b)) same = false;
    }
    check(same, "alignment: order of calls within a cycle does not matter");
}

void testDifferentExtraShareLatency()
{
    reset();
    fillNoise();
    Rig a, b;
    a.extra = 2.0f;
    b.extra = 10.0f;
    dtb::g_maxTarget = b.reader.targetFrames(10.0f);   // what bridge.cpp's sharedTarget() would see
    bool same = true;
    for (int i = 0; i < 40; ++i)
    {
        advance();
        a.play(1);
        b.play(1);
        if (i >= 30 && !sameLastBlock(a, b)) same = false;
    }
    check(same, "alignment: different Extra, both use the largest");
}

void testMissedBlockRejoins()
{
    reset();
    fillNoise();
    Rig a, b;
    for (int i = 0; i < 10; ++i) { advance(); a.play(1); b.play(1); }
    advance();
    a.play(1);   // b is not called this cycle
    bool same = false;
    for (int i = 0; i < 10; ++i)
    {
        advance();
        a.play(1);
        b.play(1);
        same = sameLastBlock(a, b);
    }
    check(same, "alignment: an instance that missed a block finds its cycle again");
}

void testThreadsConcurrent()
{
    reset();
    fillNoise();
    constexpr int kRigs = 4, kCycles = 300;
    Rig rigs[kRigs];
    std::atomic<int> arrived{0}, cycle{0};
    std::atomic<bool> stop{false};
    std::vector<std::thread> threads;
    for (int r = 0; r < kRigs; ++r)
        threads.emplace_back([&, r] {
            int seen = 0;
            while (!stop.load())
            {
                const int c = cycle.load();
                if (c == seen) continue;
                rigs[r].play(1);
                seen = c;
                arrived.fetch_add(1);
            }
        });
    int mismatches = 0;
    for (int c = 1; c <= kCycles; ++c)
    {
        advance();
        arrived.store(0);
        cycle.store(c);
        while (arrived.load() < kRigs) {}
        if (c > 5)
            for (int r = 1; r < kRigs; ++r)
                if (!sameLastBlock(rigs[0], rigs[r])) ++mismatches;
    }
    stop.store(true);
    for (auto& t : threads) t.join();
    check(mismatches == 0, "alignment: 4 instances on 4 threads stay bit-identical");
}


void testLateInCycle()
{
    reset();
    fillNoise();
    Rig a, b;
    // b runs 80 % of a block after a, every cycle (after a heavy effect chain).
    const double late = 0.8 * kBlock / 44100.0;
    bool same = true;
    for (int i = 0; i < 60; ++i)
    {
        advance();
        a.play(1);
        g_now += late;
        b.play(1);
        g_now -= late;
        if (i >= 3 && !sameLastBlock(a, b)) same = false;
    }
    check(same && b.slot.resyncs.load() <= 1, "alignment: an instance late in the cycle stays aligned, no rejoins");
}

void testTargetChangeJumps()
{
    reset();
    fillNoise();
    Rig a;
    for (int i = 0; i < 40; ++i) a.block(1);
    const uint32_t before = a.slot.resyncs.load();
    dtb::g_maxTarget = a.reader.targetFrames(20.0f);   // another instance asks for Extra 20
    for (int i = 0; i < 3; ++i) a.block(1);
    const double nominal = dtb::kStreamRate / 44100.0;
    check(a.slot.resyncs.load() == before + 1, "a larger shared Extra: one jump (crossfaded) ...");
    check(std::fabs(a.slot.ratio.load() / nominal - 1.0) < 1e-4, "... and no long pitch bend after it");
}

void testModelReadFailureLocal()
{
    reset();
    fillNoise();
    Rig a, b;
    for (int i = 0; i < 20; ++i) { advance(); a.play(1); b.play(1); }
    const uint32_t ra = a.slot.resyncs.load(), rb = b.slot.resyncs.load();
    advance();
    dtb::g_modelFails = 1;   // a's read loses to the writer
    a.play(1);
    b.play(1);
    for (int i = 0; i < 5; ++i) { advance(); a.play(1); b.play(1); }
    check(a.slot.resyncs.load() == ra && b.slot.resyncs.load() == rb && sameLastBlock(a, b),
          "one instance's failed model read disturbs nobody");
}


void testUnevenCallSpacing()
{
    reset();
    fillNoise();
    Rig a, b;
    for (int i = 0; i < 20; ++i) { advance(); a.play(1); b.play(1); }
    const uint32_t ra = a.slot.resyncs.load();
    // The host catches up: this cycle's calls come only 0.8 block after the last ones,
    // the next ones 1.2 blocks later.
    const double dt = kBlock / 44100.0;
    bool same = true;
    for (int i = 0; i < 20; ++i)
    {
        const double step = (i % 2 == 0) ? 0.8 * dt : 1.2 * dt;
        g_now += step;
        g_modelFrames += step * dtb::kStreamRate;
        g_written = (uint64_t) g_modelFrames;
        a.play(1);
        b.play(1);
        if (!sameLastBlock(a, b)) same = false;
    }
    check(same && a.slot.resyncs.load() == ra, "uneven call spacing: no repeated or skipped blocks, still aligned");
    // Continuity: each block starts where the last one ended (no crossfade was needed).
    check(a.reader.debugContinuousBlocks() >= 20, "uneven call spacing: every block continues the last");
}

} // namespace

int main()
{
    testFadeInAtStart();
    testSourceChangeCrossfades();
    testJumpCrossfades();
    testUnderrunFadesBackIn();
    testTwoInstancesAligned();
    testCalledBeforeTheOther();
    testDifferentExtraShareLatency();
    testMissedBlockRejoins();
    testThreadsConcurrent();
    testLateInCycle();
    testTargetChangeJumps();
    testModelReadFailureLocal();
    testUnevenCallSpacing();
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
