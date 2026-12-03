// test_recorder.cpp - takes from Play to Stop into WAV files, against a fake bridge (our own ring,
// write counter and state) and a temp folder ($DTTRACK_REC_DIR).
// Run: plugins/DTTrack/tests/run.sh
#include "recorder.h"
#include "bridge.h"
#include "midi.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

// ---- the fake bridge ----
namespace {
std::vector<float> g_ring((size_t) dtb::kRingFrames * dtb::kChannels, 0.0f);
std::atomic<uint64_t> g_written{0};
std::atomic<bool> g_streaming{true};
}
namespace dtb {
State state() { return g_streaming.load() ? kStreaming : kSearching; }
const float* ring() { return g_ring.data(); }
uint64_t written() { return g_written.load(); }
}
namespace dtb::midi {
bool sampleName(int track, char* out, int cap, uint32_t*)
{
    if (track != 0 || !out) return false;
    std::snprintf(out, (size_t) cap, "Kick/Hard");
    return true;
}
}

namespace {

// Pair p's L and R at stream frame f: distinct per pair and frame, small enough to sum.
float value(int p, uint64_t f) { return (float) ((f % 1000) + 1) / 1000.0f * 0.1f * (float) (p + 1) / 8.0f; }

// Write frames [from, to) into the ring and publish them.
void produce(uint64_t from, uint64_t to)
{
    for (uint64_t f = from; f < to; ++f)
    {
        float* fr = &g_ring[(size_t) (f & (dtb::kRingFrames - 1)) * dtb::kChannels];
        for (int p = 0; p < dtb::kNumSources; ++p) { fr[2 * p] = value(p, f); fr[2 * p + 1] = -value(p, f); }
    }
    g_written.store(to);
}

std::vector<dtb::rec::Slot*> g_playing;   // the instances whose blocks run while the stream does

// Run the stream from g_written to `to`, 512 frames every ~2 ms (4x real time); after each delivery the
// playing instances run a block that reads the 512 stream frames just delivered (470 host frames), so
// the blocks played reach `to`.
void streamTo(uint64_t to)
{
    while (g_written.load() < to)
    {
        const uint64_t w = g_written.load();
        produce(w, std::min<uint64_t>(to, w + 512));
        for (dtb::rec::Slot* s : g_playing) dtb::rec::onBlock(s, true, true, (double) (g_written.load() - 512), 470);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

bool waitLine(const char* prefix, int ms = 5000)
{
    for (int i = 0; i < ms / 10; ++i)
    {
        if (dtb::rec::lineText().rfind(prefix, 0) == 0) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::printf("  line is \"%s\", wanted \"%s...\"\n", dtb::rec::lineText().c_str(), prefix);
    return false;
}

std::string g_root;

std::vector<std::string> list(const std::string& dir)
{
    std::vector<std::string> out;
    if (DIR* d = opendir(dir.c_str()))
    {
        while (dirent* e = readdir(d))
            if (e->d_name[0] != '.') out.push_back(e->d_name);
        closedir(d);
    }
    std::sort(out.begin(), out.end());
    return out;
}

// The one take folder under the root (empty if none or several).
std::string takeFolder()
{
    const std::string base = g_root + "/DT Track Recordings";
    const auto takes = list(base);
    return takes.size() == 1 ? base + "/" + takes[0] : std::string();
}

void clearRoot()
{
    std::string cmd = "rm -rf '" + g_root + "/DT Track Recordings'";
    CHECK(std::system(cmd.c_str()) == 0);
}

// Frames of a 24-bit stereo WAV and its samples (L, R as floats).
std::vector<float> readWav(const std::string& path)
{
    std::vector<float> out;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return out;
    unsigned char h[44];
    if (std::fread(h, 1, 44, f) != 44) { std::fclose(f); return out; }
    const uint32_t data = h[40] | h[41] << 8 | h[42] << 16 | (uint32_t) h[43] << 24;
    std::vector<unsigned char> b(data);
    const size_t got = std::fread(b.data(), 1, data, f);
    std::fclose(f);
    for (size_t i = 0; i + 2 < got; i += 3)
    {
        int32_t v = b[i] | b[i + 1] << 8 | b[i + 2] << 16;
        if (v & 0x800000) v -= 0x1000000;
        out.push_back((float) v / 8388607.0f);
    }
    return out;
}

// One block of an instance: playing or not at stream position pos.
void block(dtb::rec::Slot* s, bool playing, double pos) { dtb::rec::onBlock(s, playing, true, pos, 512); }

void arm(dtb::rec::Slot* s, uint32_t mask, int midiTrack = -1)
{
    s->mask.store(mask);
    s->gain.store(1.0f);
    s->midiTrack.store(midiTrack);
    s->wants.store(1);
}

} // namespace

int main()
{
    char tmpl[] = "/tmp/dtt_rec_XXXXXX";
    g_root = mkdtemp(tmpl);
    setenv("DTTRACK_REC_DIR", g_root.c_str(), 1);
    produce(0, 2000);

    using namespace dtb::rec;
    CHECK(fileName(1u << 1, nullptr) == "T01");
    CHECK(fileName((1u << 1) | (1u << 3), nullptr) == "T01+T03");
    CHECK(fileName(1u, nullptr) == "Main");
    CHECK(fileName(1u << 17, nullptr) == "Delay");
    CHECK(fileName((1u << 18) | (1u << 19) | (1u << 20), nullptr) == "Reverb+Chorus+Input");
    CHECK(fileName(1u << 1, "Kick/Hard") == "T01 Kick_Hard");
    CHECK(fileName((1u << 1) | (1u << 2), "Kick") == "T01+T02");
    CHECK(fileName(1u << 16, "") == "T16");

    Slot* a = join();
    Slot* b = join();
    CHECK(a && b && a != b);
    CHECK(lineText().empty());

    // Nothing armed: Play starts no take.
    block(a, false, 1000); block(b, false, 1000);
    block(a, true, 1000); block(b, true, 1000);
    streamTo(6000);
    block(a, false, 5000); block(b, false, 5000);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(list(g_root).empty());

    // A take: A plays Track 1 (with its sample name), B Track 2 + Track 3.
    arm(a, 1u << 1, 0);
    arm(b, (1u << 2) | (1u << 3));
    CHECK(waitLine("REC -> Internal"));
    const uint64_t start = g_written.load() - 512;
    block(a, true, (double) start); block(b, true, (double) start);
    CHECK(waitLine("REC 0:"));
    g_playing = {a, b};
    streamTo(start + 48000);
    g_playing.clear();
    block(a, false, (double) (start + 48000)); block(b, false, (double) (start + 48000));
    CHECK(waitLine("Saved 2 files"));
    {
        const std::string take = takeFolder();
        CHECK(!take.empty());
        const auto files = list(take);
        CHECK(files.size() == 2);
        if (files.size() == 2)
        {
            CHECK(files[0] == "T01 Kick_Hard.wav");
            CHECK(files[1] == "T02+T03.wav");
            const auto t1 = readWav(take + "/" + files[0]);
            const auto t23 = readWav(take + "/" + files[1]);
            CHECK(t1.size() == 2 * 48000);
            CHECK(t23.size() == 2 * 48000);
            bool ok1 = t1.size() == 2 * 48000, ok23 = t23.size() == 2 * 48000;
            for (size_t k = 0; ok1 && k < 48000; ++k)
                ok1 = std::fabs(t1[2 * k] - value(1, start + k)) < 2e-6f && std::fabs(t1[2 * k + 1] + value(1, start + k)) < 2e-6f;
            for (size_t k = 0; ok23 && k < 48000; ++k)
                ok23 = std::fabs(t23[2 * k] - (value(2, start + k) + value(3, start + k))) < 2e-6f;
            CHECK(ok1);
            CHECK(ok23);
        }
    }
    clearRoot();

    // A member leaves during the take: its file ends there; the other goes on.
    {
        Slot* c = join();
        arm(c, 1u << 5);
        a->wants.store(0);
        b->wants.store(0);
        arm(a, 1u << 4);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const uint64_t s0 = g_written.load() - 512;
        block(a, true, (double) s0); block(b, true, (double) s0); block(c, true, (double) s0);
        CHECK(waitLine("REC 0:"));
        g_playing = {a, b, c};
        streamTo(s0 + 20000);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        g_playing = {a, b};
        leave(c);
        streamTo(s0 + 48000);
        g_playing.clear();
        block(a, false, (double) (s0 + 48000)); block(b, false, (double) (s0 + 48000));
        CHECK(waitLine("Saved 2 files"));
        const std::string take = takeFolder();
        const auto files = list(take);
        CHECK(files.size() == 2);
        if (files.size() == 2)
        {
            CHECK(files[0] == "T04.wav" && files[1] == "T05.wav");
            CHECK(readWav(take + "/T04.wav").size() == 2 * 48000);
            const size_t n5 = readWav(take + "/T05.wav").size() / 2;
            CHECK(n5 >= 19000 && n5 < 48000);
        }
        clearRoot();
    }

    // The copy falls behind the ring: the gap is silence, the file still has the take's length.
    {
        const uint64_t s0 = g_written.load() - 512;
        block(a, true, (double) s0); block(b, true, (double) s0);
        CHECK(waitLine("REC 0:"));
        g_playing = {a, b};
        streamTo(s0 + 4000);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        testHoldCopy(true);
        streamTo(s0 + 4000 + 30000);
        testHoldCopy(false);
        streamTo(s0 + 48000);
        g_playing.clear();
        block(a, false, (double) (s0 + 48000)); block(b, false, (double) (s0 + 48000));
        CHECK(waitLine("REC: gap in take"));
        const std::string take = takeFolder();
        const auto t = readWav(take + "/T04.wav");
        CHECK(t.size() == 2 * 48000);
        if (t.size() == 2 * 48000)
        {
            CHECK(std::fabs(t[2 * 1000] - value(4, s0 + 1000)) < 2e-6f);   // before the gap: audio
            CHECK(t[2 * 10000] == 0.0f);                                  // in it: silence (the ring keeps ~15900 frames)
            CHECK(std::fabs(t[2 * 47000] - value(4, s0 + 47000)) < 2e-6f); // after it: audio again
        }
        clearRoot();
    }

    // The Digitakt is lost during a take: the take ends there.
    {
        const uint64_t s0 = g_written.load() - 512;
        block(a, true, (double) s0); block(b, true, (double) s0);
        CHECK(waitLine("REC 0:"));
        g_playing = {a, b};
        streamTo(s0 + 10000);
        g_playing.clear();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        g_streaming.store(false);
        CHECK(waitLine("REC stopped: USB lost"));
        g_streaming.store(true);
        block(a, false, (double) (s0 + 12000)); block(b, false, (double) (s0 + 12000));
        const auto t = readWav(takeFolder() + "/T04.wav");
        CHECK(t.size() >= 2 * 9000 && t.size() <= 2 * 12000);
        clearRoot();
    }

    leave(a);
    leave(b);
    std::string cmd = "rm -rf '" + g_root + "'";
    CHECK(std::system(cmd.c_str()) == 0);
    std::printf(g_fail ? "%d FAILED\n" : "ok\n", g_fail);
    return g_fail ? 1 : 0;
}
