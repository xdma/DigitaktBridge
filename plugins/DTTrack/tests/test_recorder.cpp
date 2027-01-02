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

// ---- the fake bridge: two units, each with its own ring and frame numbers ----
namespace {
std::vector<float> g_rings[2] = {std::vector<float>((size_t) dtb::kRingFrames * dtb::kChannels, 0.0f),
                                 std::vector<float>((size_t) dtb::kRingFrames * dtb::kChannels, 0.0f)};
std::atomic<uint64_t> g_writtens[2] = {{0}, {0}};
std::atomic<bool> g_streamings[2] = {{true}, {false}};
std::atomic<uint64_t>& g_written = g_writtens[0];
std::atomic<bool>& g_streaming = g_streamings[0];
}
namespace dtb {
State state(int u) { return u >= 0 && u < 2 && g_streamings[u].load() ? kStreaming : kSearching; }
UnitList units() { UnitList l; l.ident[0] = makeIdent(kDigitakt2, "a"); l.ident[1] = makeIdent(kRytm2, "b"); return l; }
const float* ring(int u) { return g_rings[u].data(); }
uint64_t written(int u) { return g_writtens[u].load(); }
}
namespace dtb::midi {
bool sampleName(int u, int track, char* out, int cap, uint32_t*)
{
    if (u != 0 || track != 0 || !out) return false;
    std::snprintf(out, (size_t) cap, "Kick/Hard");
    return true;
}
}

namespace {

// Pair p's L and R at stream frame f: distinct per pair and frame, small enough to sum.
float value(int p, uint64_t f) { return (float) ((f % 1000) + 1) / 1000.0f * 0.1f * (float) (p + 1) / 8.0f; }

// Write frames [from, to) into unit u's ring and publish them.
void produce(uint64_t from, uint64_t to, int u = 0)
{
    for (uint64_t f = from; f < to; ++f)
    {
        float* fr = &g_rings[u][(size_t) (f & (dtb::kRingFrames - 1)) * dtb::kChannels];
        for (int p = 0; p < dtb::kNumSources; ++p) { fr[2 * p] = value(p, f); fr[2 * p + 1] = -value(p, f); }
    }
    g_writtens[u].store(to);
}

std::vector<dtb::rec::Slot*> g_playing;   // the instances whose blocks run while the stream does
std::vector<dtb::rec::Slot*> g_playing1;  // ... on unit 1

// Run the stream from g_written to `to`, 512 frames every ~2 ms (4x real time); after each delivery the
// playing instances run a block that reads the 512 stream frames just delivered (470 host frames), so
// the blocks played reach `to`.
void streamTo(uint64_t to)
{
    while (g_written.load() < to)
    {
        const uint64_t w = g_written.load();
        produce(w, std::min<uint64_t>(to, w + 512));
        for (dtb::rec::Slot* s : g_playing) dtb::rec::onBlock(s, 0, true, true, (double) (g_written.load() - 512), 470);
        if (g_streamings[1].load())   // unit 1's clock runs faster: 513 frames for unit 0's 512
        {
            const uint64_t w1 = g_writtens[1].load();
            produce(w1, w1 + 513, 1);
            for (dtb::rec::Slot* s : g_playing1) dtb::rec::onBlock(s, 1, true, true, (double) (w1 + 513 - 512), 470);
        }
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
void block(dtb::rec::Slot* s, bool playing, double pos, int unit = 0) { dtb::rec::onBlock(s, unit, playing, true, pos, 512); }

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
    CHECK(fileName(1u << 9, nullptr, dtb::kTonverk) == "Bus 1" && fileName(1u << 2 | 1u << 19, nullptr, dtb::kTonverk) == "T02+Send 3" &&
          fileName(1u << 9, nullptr, dtb::kDigitone2) == "T09");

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

    // Review #3: the copy window never wraps when the cursor is past the end.
    {
        const uint64_t R = (uint64_t) dtb::kRingFrames;
        Window w = copyWindow(100000, 90000, 200000, 200000);   // cursor past end, far behind the ring
        CHECK(w.lost == 0 && w.limit <= 100000);
        w = copyWindow(100000, ~0ull, 200000, 150000);          // behind the ring: frames up to oldest lost
        CHECK(w.lost == 200000 - (R - 512) - 100000 && w.limit == 150000);
        w = copyWindow(100000, 120000, 200000, 200000);         // lost only up to the end
        CHECK(w.lost == 20000 && w.limit == 120000);
    }

    // Review #4: with no take running, blocks write nothing shared.
    {
        const uint64_t rp = testReadPos();
        Slot* q = join();
        for (int i = 0; i < 10; ++i) onBlock(q, 0, false, true, (double) (1000 + 512 * i), 470);
        CHECK(testReadPos() == rp);
        CHECK(!takeActive());
        leave(q);
    }

    // Review #1: Play right after Stop while the last take is still being written: both takes kept.
    {
        testHoldDisk(true);
        const uint64_t s1 = g_written.load() - 512;
        block(a, true, (double) s1); block(b, true, (double) s1);
        CHECK(waitLine("REC 0:"));
        g_playing = {a, b};
        streamTo(s1 + 24000);
        g_playing.clear();
        block(a, false, (double) (s1 + 24000)); block(b, false, (double) (s1 + 24000));
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const uint64_t s2 = g_written.load() - 512;
        block(a, true, (double) s2); block(b, true, (double) s2);
        g_playing = {a, b};
        streamTo(s2 + 12000);
        g_playing.clear();
        block(a, false, (double) (s2 + 12000)); block(b, false, (double) (s2 + 12000));
        testHoldDisk(false);
        CHECK(waitLine("Saved 1 file"));
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const std::string base = g_root + "/DT Track Recordings";
        const auto takes = list(base);
        CHECK(takes.size() == 2);
        if (takes.size() == 2)
        {
            const size_t n1 = readWav(base + "/" + takes[0] + "/T04.wav").size() / 2;
            const size_t n2 = readWav(base + "/" + takes[1] + "/T04.wav").size() / 2;
            CHECK((n1 == 24000 && n2 == 12000) || (n1 == 12000 && n2 == 24000));
        }
        clearRoot();
    }

    // Review #6: the disk falls behind a small FIFO: silence for what was dropped, the length kept.
    {
        testFifoFrames(9600);   // (0.2 s: at 4x real time the disk can still pay back the owed silence)
        testHoldDisk(true);
        const uint64_t s0 = g_written.load() - 512;
        block(a, true, (double) s0); block(b, true, (double) s0);
        CHECK(waitLine("REC 0:"));
        g_playing = {a, b};
        streamTo(s0 + 20000);
        testHoldDisk(false);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));   // (the disk catches up; the stream
        streamTo(s0 + 48000);                                          //  then pays back the owed silence)
        g_playing.clear();
        block(a, false, (double) (s0 + 48000)); block(b, false, (double) (s0 + 48000));
        CHECK(waitLine("REC: gap in take"));
        const auto t = readWav(takeFolder() + "/T04.wav");
        CHECK(t.size() == 2 * 48000);
        if (t.size() == 2 * 48000)
        {
            CHECK(std::fabs(t[2 * 100] - value(4, s0 + 100)) < 2e-6f);    // in the FIFO before the stall
            CHECK(t[2 * 15000] == 0.0f);                                  // dropped: silence
            CHECK(std::fabs(t[2 * 47000] - value(4, s0 + 47000)) < 2e-6f);
        }
        testFifoFrames(0);
        clearRoot();
    }

    // ---- two devices in one take ----
    Slot* c = join();
    arm(a, 1u << 4);
    arm(b, 1u << 1, 0);
    arm(c, 1u << 3, 2);
    auto frames = [](const std::string& path) { return readWav(path).size() / 2; };
    auto wait = [](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
    // Unit 1's block that starts at its last delivery.
    auto at1 = [] { return g_writtens[1].load() - 512; };
    g_streamings[1].store(true);
    produce(900000, 903000, 1);
    block(c, false, (double) at1(), 1);
    {
        // Both from one Play to one Stop: each file cut from its own device's frames, named after it.
        const uint64_t s0 = g_written.load() - 512, s1 = at1();
        block(a, true, (double) s0); block(b, true, (double) s0); block(c, true, (double) s1, 1);
        CHECK(waitLine("REC 0:"));
        CHECK(lineText().rfind("REC 0:00 x3", 0) == 0);
        g_playing = {a, b};
        g_playing1 = {c};
        streamTo(s0 + 51200);
        g_playing.clear();
        g_playing1.clear();
        const uint64_t e1 = g_writtens[1].load();   // (like unit 0: the end of what was played)
        block(a, false, (double) (s0 + 51200)); block(b, false, (double) (s0 + 51200)); block(c, false, (double) e1, 1);
        CHECK(waitLine("Saved 3 files"));
        const std::string take = takeFolder();
        const auto files = list(take);
        CHECK(files.size() == 3 && files[0] == "AR T03 RS_CP.wav" && files[1] == "DT2 T01 Kick_Hard.wav" && files[2] == "DT2 T04.wav");
        const auto t4 = readWav(take + "/DT2 T04.wav"), r3 = readWav(take + "/AR T03 RS_CP.wav");
        CHECK(t4.size() == 2 * 51200);
        CHECK(r3.size() == 2 * (e1 - s1) && e1 - s1 > 51200);   // its own clock's frames
        bool ok4 = t4.size() == 2 * 51200, ok3 = !r3.empty();
        for (size_t k = 0; ok4 && k < t4.size() / 2; ++k) ok4 = std::fabs(t4[2 * k] - value(4, s0 + k)) < 2e-6f;
        for (size_t k = 0; ok3 && k < r3.size() / 2; ++k) ok3 = std::fabs(r3[2 * k] - value(3, s1 + k)) < 2e-6f;
        CHECK(ok4 && ok3);
        clearRoot();
    }
    {
        // One device is lost during the take: only its file ends there.
        wait(100);
        const uint64_t s0 = g_written.load() - 512, s1 = at1();
        block(c, true, (double) s1, 1); block(a, true, (double) s0); block(b, true, (double) s0);
        CHECK(waitLine("REC 0:"));
        g_playing = {a, b};
        g_playing1 = {c};
        streamTo(s0 + 20480);
        wait(100);
        g_playing1.clear();
        g_streamings[1].store(false);
        streamTo(s0 + 51200);
        g_playing.clear();
        CHECK(takeActive());
        block(a, false, (double) (s0 + 51200)); block(b, false, (double) (s0 + 51200));
        CHECK(waitLine("Saved 3 files, USB lost"));
        const std::string take = takeFolder();
        CHECK(frames(take + "/DT2 T04.wav") == 51200 && frames(take + "/DT2 T01 Kick_Hard.wav") == 51200);
        const size_t n = frames(take + "/AR T03 RS_CP.wav");
        CHECK(n >= 19000 && n <= 22000);
        clearRoot();
        dtb::rec::onBlock(c, 1, false, false, 0.0, 470);
    }
    {
        // It is not there when the take starts: the others record under their usual names. An edge its instance
        // sees much later (it comes back mid-song) does not get into the take.
        wait(100);
        const uint64_t s0 = g_written.load() - 512;
        block(a, true, (double) s0); block(b, true, (double) s0);
        CHECK(waitLine("REC 0:"));
        g_playing = {a, b};
        streamTo(s0 + 10240);
        g_streamings[1].store(true);
        block(c, true, (double) at1(), 1);
        g_playing1 = {c};
        streamTo(s0 + 20480);
        g_playing.clear();
        g_playing1.clear();
        block(a, false, (double) (s0 + 20480)); block(b, false, (double) (s0 + 20480)); block(c, false, (double) at1(), 1);
        CHECK(waitLine("Saved 2 files"));
        const auto files = list(takeFolder());
        CHECK(files.size() == 2 && files[0] == "T01 Kick_Hard.wav" && files[1] == "T04.wav");
        clearRoot();
    }
    {
        // DEVICE pressed during a take: that instance's file ends, the rest goes on.
        wait(100);
        const uint64_t s0 = g_written.load() - 512;
        block(a, true, (double) s0); block(b, true, (double) s0); block(c, true, (double) at1(), 1);
        CHECK(waitLine("REC 0:"));
        g_playing = {a, b};
        g_playing1 = {c};
        streamTo(s0 + 10240);
        wait(50);
        g_playing = {a};
        g_playing1 = {c, b};   // b plays the other device from here on
        streamTo(s0 + 30720);
        g_playing.clear();
        g_playing1.clear();
        block(a, false, (double) (s0 + 30720)); block(b, false, (double) at1(), 1); block(c, false, (double) at1(), 1);
        CHECK(waitLine("Saved 3 files"));
        const std::string take = takeFolder();
        CHECK(frames(take + "/DT2 T04.wav") == 30720);
        const size_t n = frames(take + "/DT2 T01 Kick_Hard.wav");
        CHECK(n >= 9000 && n <= 12000);
        CHECK(frames(take + "/AR T03 RS_CP.wav") > 30000);
        clearRoot();
    }
    {
        // One device's instances never see the Stop: its files end shortly after the others'.
        wait(100);
        const uint64_t s0 = g_written.load() - 512;
        block(a, true, (double) s0); block(c, true, (double) at1(), 1);
        CHECK(waitLine("REC 0:"));
        g_playing = {a};
        g_playing1 = {c};
        streamTo(s0 + 10240);
        g_playing.clear();
        g_playing1.clear();
        block(a, false, (double) (s0 + 10240));
        CHECK(waitLine("Saved", 3000));
        CHECK(!takeActive());
        clearRoot();
        block(c, false, (double) at1(), 1);
    }
    g_streamings[1].store(false);
    leave(c);
    wait(100);
    block(b, false, (double) (g_written.load() - 512));

    leave(b);
    // Review #2: the last instance leaves mid-take with the disk stuck: leave() returns quickly and the
    // file has a valid header.
    {
        const uint64_t s0 = g_written.load() - 512;
        testHoldDisk(true);
        block(a, true, (double) s0);
        CHECK(waitLine("REC 0:"));
        g_playing = {a};
        streamTo(s0 + 20000);
        g_playing.clear();
        const auto t0 = std::chrono::steady_clock::now();
        leave(a);
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        CHECK(secs < 1.5);
        testHoldDisk(false);
        const std::string take = takeFolder();
        struct stat st;
        CHECK(!take.empty() && stat((take + "/T04.wav").c_str(), &st) == 0);
        const auto t = readWav(take + "/T04.wav");
        CHECK(st.st_size == (off_t) (44 + t.size() * 3));   // the header counts what the file holds
        clearRoot();
    }

    // Review #7: a take requested just before the last instance leaves does not block later takes.
    {
        Slot* d = join();
        arm(d, 1u << 6);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        block(d, false, 1000.0);
        block(d, true, (double) (g_written.load() - 512));
        leave(d);
        Slot* e = join();
        arm(e, 1u << 6);
        block(e, false, 1000.0);
        block(e, true, (double) (g_written.load() - 512));
        CHECK(waitLine("REC 0:"));
        g_playing = {e};
        streamTo(g_written.load() + 4800);
        g_playing.clear();
        block(e, false, (double) g_written.load());
        CHECK(waitLine("Saved 1 file"));
        leave(e);
        clearRoot();
    }
    std::string cmd = "rm -rf '" + g_root + "'";
    CHECK(std::system(cmd.c_str()) == 0);
    std::printf(g_fail ? "%d FAILED\n" : "ok\n", g_fail);
    return g_fail ? 1 : 0;
}
