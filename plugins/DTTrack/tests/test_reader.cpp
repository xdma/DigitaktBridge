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

std::vector<float> g_ring(dtb::kRingFrames * dtb::kChannels, 0.0f);    // unit 0
std::vector<float> g_ring1(dtb::kRingFrames * dtb::kChannels, 0.0f);   // unit 1: its own frames and clock
uint64_t g_written1 = 0;
double g_modelFrames1 = 0.0;
double g_rate1 = 48000.0;
bool g_streaming1 = false;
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
State state(int u) { return (u == 0 ? g_streaming : u == 1 && g_streaming1) ? kStreaming : kSearching; }
const float* ring(int u) { return u == 0 ? g_ring.data() : u == 1 ? g_ring1.data() : nullptr; }
uint64_t written(int u) { return u == 0 ? g_written : g_written1; }
int g_modelFails = 0;   // the next N model reads fail (lost to the writer)
bool model(int u, Model& m)
{
    if (g_modelFails > 0) { --g_modelFails; return false; }
    m.time = g_now;
    m.frames = u == 0 ? g_modelFrames : g_modelFrames1;
    m.rate = u == 0 ? kStreamRate : g_rate1;
    return true;
}
double nowSeconds() { return g_now; }
Timeline g_timelines[2];
Timeline& timeline(int u) { return g_timelines[u]; }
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
    g_modelFrames1 += dt * g_rate1;
    g_written1 = (uint64_t) g_modelFrames1;
}

struct Rig
{
    dtb::StreamReader reader;
    float gain = 1.0f;
    std::vector<float> out;   // every left sample produced, silent blocks included
    int blocks = 0;

    float extra = 4.0f;
    int unit = 0;
    dtb::InstanceStats slot;
    Rig() { reader.prepare(kBlock); }

    // One host block: the stream advances by a block's worth (plus `jump` model frames),
    // with plenty written ahead of the read position.
    bool block(int source, double jump = 0.0)
    {
        advance(jump);
        return play(source);
    }
    bool blockMask(uint32_t mask)
    {
        advance();
        return playMask(mask);
    }

    // This instance's process() within the current cycle.
    bool play(int source) { return playMask(1u << source); }
    bool playMask(uint32_t mask)
    {
        float l[kBlock] = {}, r[kBlock] = {};
        const bool played = reader.process(unit, &slot, mask, l, r, kBlock, extra, &gain, 1.0f);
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
    for (dtb::Timeline& t : dtb::g_timelines) t.invalidate();
    dtb::g_maxTarget = 0.0;
    dtb::g_modelFails = 0;
    std::fill(g_ring.begin(), g_ring.end(), 0.0f);
    g_now = 100.0;
    g_modelFrames = 20000.0;
    g_written = 20000;
    g_streaming = true;
    std::fill(g_ring1.begin(), g_ring1.end(), 0.0f);
    g_modelFrames1 = 700000.0;
    g_written1 = 700000;
    g_rate1 = 48000.0;
    g_streaming1 = false;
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

// Noise in pairs 1 and 2: three readers on one timeline; {1,2} is {1} + {2}, sample for sample (1e-6).
void testSumTwoSources()
{
    reset();
    fillNoise();
    Rig both, one, two;
    bool same = true;
    for (int i = 0; i < 20; ++i)
    {
        advance();
        both.playMask(0b110);
        one.playMask(0b010);
        two.playMask(0b100);
    }
    for (size_t i = 0; i < both.out.size(); ++i)
        same &= std::fabs(both.out[i] - (one.out[i] + two.out[i])) < 1e-6f;
    check(same && both.blocks == 20, "sum_two_sources: {1,2} equals {1} + {2}");
}

// DC +1 in pairs 1 and 3: turning 3 on and off fades, no jump.
void testToggleFades()
{
    reset();
    fill(1, 0, dtb::kRingFrames, [](uint64_t) { return 1.0f; });
    fill(3, 0, dtb::kRingFrames, [](uint64_t) { return 1.0f; });
    Rig rig;
    for (int i = 0; i < 6; ++i) rig.blockMask(0b0010);
    const float stepLimit = 1.5f / dtb::StreamReader::kFadeFrames;
    size_t at = rig.out.size();
    for (int i = 0; i < 6; ++i) rig.blockMask(0b1010);
    check(maxStep(rig.out, at - 1, rig.out.size()) <= stepLimit && std::fabs(rig.out.back() - 2.0f) < 1e-3f,
          "toggle_on_fades: a source turned on fades in, the sum reaches 2");
    at = rig.out.size();
    for (int i = 0; i < 6; ++i) rig.blockMask(0b1000);
    check(maxStep(rig.out, at - 1, rig.out.size()) <= stepLimit && std::fabs(rig.out.back() - 1.0f) < 1e-3f,
          "toggle_off_fades: a source turned off fades out");
    at = rig.out.size();
    for (int i = 0; i < 6; ++i) rig.blockMask(0);
    check(maxStep(rig.out, at - 1, rig.out.size()) <= stepLimit && rig.out.back() == 0.0f,
          "toggle_to_empty_fades: the last source fades out to silence");
}

// Every pair DC 0.05: all 21 at once sum to 1.05.
void testSumAllSources()
{
    reset();
    for (int s = 0; s < dtb::kNumSources; ++s) fill(s, 0, dtb::kRingFrames, [](uint64_t) { return 0.05f; });
    Rig rig;
    for (int i = 0; i < 8; ++i) rig.blockMask((1u << dtb::kNumSources) - 1);
    bool finite = true;
    for (float v : rig.out) finite &= std::isfinite(v);
    check(finite && std::fabs(rig.out.back() - 1.05f) < 1e-3f, "sum_all_sources: 21 sources sum to 1.05");
}

void testEmptyMask()
{
    reset();
    fillDc();
    Rig rig;
    bool silent = true;
    for (int i = 0; i < 4; ++i) silent &= !rig.blockMask(0);
    for (float v : rig.out) silent &= v == 0.0f;
    check(silent, "empty_mask_silent: no source, no sound");
    const size_t at = rig.out.size();
    for (int i = 0; i < 6; ++i) rig.blockMask(0b10);
    check(std::fabs(rig.out[at]) < 0.02f && maxStep(rig.out, at, rig.out.size()) <= 1.5f / dtb::StreamReader::kFadeFrames &&
              std::fabs(rig.out.back() - 1.0f) < 1e-3f,
          "empty_mask_silent: then a source fades in from silence");
}

// A reader that goes empty for a while keeps its place on the shared timeline.
void testEmptyThenRejoinAligned()
{
    reset();
    fillNoise();
    Rig a, b;
    for (int i = 0; i < 10; ++i) { advance(); a.play(1); b.play(1); }
    for (int i = 0; i < 5; ++i) { advance(); a.play(1); b.playMask(0); }
    bool same = true;
    for (int i = 0; i < 10; ++i)
    {
        // b now runs 0.25 block earlier in the cycle than a: rejoining by the time guess would put it
        // one block behind (timeline.h), staying in step does not.
        advance();
        const double early = 0.25 * kBlock / 44100.0;
        g_now -= early;
        b.play(1);
        g_now += early;
        a.play(1);
        if (i >= 3 && !sameLastBlock(a, b)) same = false;
    }
    check(same, "empty_then_rejoin_aligned: back in step with the other reader");
}

// Two units, each with its own frame numbers and clock: each reader stays on its own unit's timeline, the
// latency is the same on both, and nothing resyncs in a minute.
void testTwoUnits()
{
    reset();
    g_streaming1 = true;
    g_rate1 = 48010.0;   // 208 ppm off the other: far more than two real units
    fill(1, 0, dtb::kRingFrames, [](uint64_t) { return 0.25f; });
    for (size_t f = 0; f < (size_t) dtb::kRingFrames; ++f) g_ring1[f * dtb::kChannels + 2] = g_ring1[f * dtb::kChannels + 3] = 0.75f;
    Rig a, b, c;
    b.unit = c.unit = 1;
    bool same = true;
    float worst = 0.0f;
    const int blocks = (int) (60.0 * 44100.0 / kBlock);
    for (int i = 0; i < blocks; ++i)
    {
        advance();
        a.play(1);
        b.play(1);
        c.play(1);
        same &= b.reader.lastPos() == c.reader.lastPos();
        if (i > 1000) worst = std::fmax(worst, std::fabs(a.slot.lagFrames.load() - b.slot.lagFrames.load()));
    }
    check(a.out.back() == 0.25f && b.out.back() == 0.75f, "two_units: each reader plays its own unit");
    check(same, "two_units: two readers of one unit read the same frames");
    check(a.slot.resyncs.load() <= 1 && b.slot.resyncs.load() <= 1 && !a.slot.underruns.load() && !b.slot.underruns.load(),
          "two_units: a minute without resyncs or underruns");
    if (worst > 24.0f) std::printf("      worst difference in lag: %.1f frames\n", worst);
    check(worst <= 24.0f, "two_units: the same latency on both, within half a millisecond");
    check(a.reader.lastPos() < 600000.0 + 60 * 48000.0 && b.reader.lastPos() > 700000.0, "two_units: positions are each stream's own");
}

// DEVICE: the old unit fades out, then the new one fades in; one that is gone is left at once.
void testUnitSwitch()
{
    reset();
    g_streaming1 = true;
    fillDc();
    for (size_t f = 0; f < (size_t) dtb::kRingFrames; ++f) g_ring1[f * dtb::kChannels + 2] = g_ring1[f * dtb::kChannels + 3] = -1.0f;
    Rig rig;
    for (int i = 0; i < 8; ++i) rig.block(1);
    const size_t at = rig.out.size();
    rig.unit = 1;
    int changedAt = -1;
    for (int i = 0; i < 12; ++i)
    {
        rig.block(1);
        if (changedAt < 0 && rig.reader.unit() == 1) changedAt = i;
    }
    check(maxStep(rig.out, at - 1, rig.out.size()) <= 1.5f / dtb::StreamReader::kFadeFrames,
          "unit_switch: fades out and in, no step");
    check(rig.out.back() < -0.99f && changedAt >= 1 && changedAt <= 3, "unit_switch: on the new unit within four blocks");
    rig.unit = -1;
    for (int i = 0; i < 6; ++i) rig.block(1);
    check(rig.out.back() == 0.0f && rig.reader.unit() == -1 && !rig.reader.lastPosValid(), "unit_switch: no unit, no sound");
    rig.unit = 0;
    for (int i = 0; i < 8; ++i) rig.block(1);
    check(std::fabs(rig.out.back() - 1.0f) < 1e-3f, "unit_switch: and back");
    g_streaming = false;   // unplugged
    rig.unit = 1;
    rig.block(1);
    check(rig.reader.unit() == 1, "unit_switch: a unit that is gone is left at once");
}

int main()
{
    testTwoUnits();
    testUnitSwitch();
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
    testSumTwoSources();
    testToggleFades();
    testSumAllSources();
    testEmptyMask();
    testEmptyThenRejoinAligned();
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
