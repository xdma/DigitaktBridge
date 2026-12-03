// recorder.cpp - REC's takes (recorder.h).
#include "recorder.h"

#include "bridge.h"
#include "drives.h"
#include "midi.h"
#include "take_mix.h"
#include "wav.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <sys/stat.h>
#include <thread>
#include <vector>

namespace dtb::rec {
namespace {

constexpr uint64_t kNoEnd = ~0ull;
constexpr double kRatio = 48000.0 / 44100.0;    // stream frames per host frame (nominal)
constexpr int kChunk = 1024;                     // frames mixed at a time
constexpr int kFifoFrames = 8 * 48000;           // per file: 8 s of disk stall
constexpr uint64_t kRingMargin = 512;            // frames kept clear of the writer
constexpr int kIdleMs = 50, kTakeMs = 10, kDiskMs = 20;
constexpr double kScanSeconds = 3.0, kResultSeconds = 10.0, kHeaderSeconds = 2.0;

Slot g_slots[kMaxSlots];
std::mutex g_life;          // join/leave (UI thread)
int g_joined = 0;
std::thread g_thread;
std::atomic<bool> g_run{false};

// The take: set by the audio thread that sees Play (g_active false -> true), finished by the recorder.
std::atomic<bool> g_active{false};
std::atomic<uint32_t> g_takeSerial{0};
std::atomic<uint64_t> g_startFrame{0};
std::atomic<uint64_t> g_endFrame{kNoEnd};
std::atomic<uint32_t> g_members{0};
std::atomic<uint64_t> g_readPos{0};   // the end of the last block the readers played (stream frames)

std::atomic<bool> g_internal{false};
std::atomic<bool> g_hold{false};

std::mutex g_lineMutex;
std::string g_line;
std::atomic<uint32_t> g_lineSerial{0};

double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

void setLine(std::string text)
{
    if (text.size() > 31) text.resize(31);
    std::lock_guard<std::mutex> lock(g_lineMutex);
    if (text == g_line) return;
    g_line = text;
    g_lineSerial.fetch_add(1, std::memory_order_release);
}

bool anyWants()
{
    for (Slot& s : g_slots)
        if (s.used.load(std::memory_order_relaxed) && s.wants.load(std::memory_order_relaxed)) return true;
    return false;
}

void nameThread(const char* name)
{
#if defined(__APPLE__)
    pthread_setname_np(name);
#else
    pthread_setname_np(pthread_self(), name);
#endif
}

// One file's frames, recorder thread -> disk thread. Single producer, single consumer.
class Fifo
{
public:
    Fifo() : buf_((size_t) kFifoFrames * 2) {}
    int push(const float* lr, int n)
    {
        const uint64_t w = w_.load(std::memory_order_relaxed), r = r_.load(std::memory_order_acquire);
        const int room = (int) std::min<uint64_t>((uint64_t) n, (uint64_t) kFifoFrames - (w - r));
        for (int i = 0; i < room; ++i)
        {
            const size_t at = (size_t) ((w + (uint64_t) i) % kFifoFrames) * 2;
            buf_[at] = lr[2 * i];
            buf_[at + 1] = lr[2 * i + 1];
        }
        w_.store(w + (uint64_t) room, std::memory_order_release);
        return room;
    }
    int pop(float* lr, int n)
    {
        const uint64_t r = r_.load(std::memory_order_relaxed), w = w_.load(std::memory_order_acquire);
        const int got = (int) std::min<uint64_t>((uint64_t) n, w - r);
        for (int i = 0; i < got; ++i)
        {
            const size_t at = (size_t) ((r + (uint64_t) i) % kFifoFrames) * 2;
            lr[2 * i] = buf_[at];
            lr[2 * i + 1] = buf_[at + 1];
        }
        r_.store(r + (uint64_t) got, std::memory_order_release);
        return got;
    }
    bool empty() const { return r_.load(std::memory_order_acquire) == w_.load(std::memory_order_acquire); }

private:
    std::vector<float> buf_;
    std::atomic<uint64_t> w_{0}, r_{0};
};

struct Member
{
    Slot* slot = nullptr;
    uint32_t gen = 0;
    std::string name;
    TakeMix mix;
    Fifo fifo;
    bool done = false;            // left the take (recorder thread)
    uint64_t pendingZeros = 0;    // silence still to go into the file, in order (recorder thread; the
                                  // disk thread reads it after Take::finished)
};

enum Error : int { kNone = 0, kNoDrive, kCannotWrite, kDiskFull };

struct Take
{
    std::vector<std::unique_ptr<Member>> members;
    bool internal = false;
    std::string stamp;
    std::string driveName;               // set by the disk thread before `ready`
    std::atomic<bool> ready{false};
    std::atomic<bool> finished{false};   // the recorder pushes nothing more
    std::atomic<int> error{kNone};
};

bool makeDir(const std::string& p) { return mkdir(p.c_str(), 0777) == 0 || errno == EEXIST; }

void diskMain(Take* t)
{
    nameThread("DTTrack disk");
    const std::vector<Drive> drives = scanDrives();
    const int i = pick(drives, t->internal);
    if (i < 0) { t->error.store(kNoDrive); return; }
    const std::string base = drives[(size_t) i].path + "/DT Track Recordings";
    if (!makeDir(base)) { t->error.store(kCannotWrite); return; }
    std::string folder;
    for (int n = 1; n < 100 && folder.empty(); ++n)
    {
        const std::string f = base + "/" + t->stamp + (n > 1 ? " (" + std::to_string(n) + ")" : "");
        if (mkdir(f.c_str(), 0777) == 0) folder = f;
        else if (errno != EEXIST) break;
    }
    if (folder.empty()) { t->error.store(kCannotWrite); return; }

    std::vector<std::unique_ptr<WavWriter>> files;
    for (auto& m : t->members)
    {
        files.push_back(std::make_unique<WavWriter>());
        if (!files.back()->open((folder + "/" + m->name + ".wav").c_str())) { t->error.store(kCannotWrite); return; }
    }
    t->driveName = drives[(size_t) i].name;
    t->ready.store(true, std::memory_order_release);

    std::vector<float> buf((size_t) kChunk * 2);
    auto fail = [&] { t->error.store(errno == ENOSPC ? kDiskFull : kCannotWrite); };
    double lastHeader = now();
    for (;;)
    {
        const bool finished = t->finished.load(std::memory_order_acquire);
        bool moved = false;
        for (size_t k = 0; k < files.size(); ++k)
        {
            int got;
            while ((got = t->members[k]->fifo.pop(buf.data(), kChunk)) > 0)
            {
                moved = true;
                if (!files[k]->write(buf.data(), got)) { fail(); return; }
            }
        }
        if (now() - lastHeader >= kHeaderSeconds)
        {
            lastHeader = now();
            for (auto& f : files)
                if (!f->updateHeader()) { fail(); return; }
        }
        if (finished)
        {
            bool empty = true;
            for (auto& m : t->members) empty = empty && m->fifo.empty();
            if (empty) break;
        }
        if (!moved) sleepMs(kDiskMs);
    }
    std::fill(buf.begin(), buf.end(), 0.0f);
    for (size_t k = 0; k < files.size(); ++k)
    {
        for (uint64_t z = t->members[k]->pendingZeros; z > 0;)
        {
            const int n = (int) std::min<uint64_t>(z, kChunk);
            if (!files[k]->write(buf.data(), n)) { fail(); return; }
            z -= (uint64_t) n;
        }
        if (!files[k]->close()) { fail(); return; }
    }
}

// Put a mixed chunk into a member's FIFO, after any silence it still owes. Whatever does not fit
// becomes owed silence (the disk is behind): the file keeps its length. Returns false on a drop.
bool push(Member& m, const float* lr, int n, const float* zeros)
{
    while (m.pendingZeros > 0)
    {
        const int want = (int) std::min<uint64_t>(m.pendingZeros, kChunk);
        const int got = m.fifo.push(zeros, want);
        m.pendingZeros -= (uint64_t) got;
        if (got < want) break;
    }
    if (m.pendingZeros > 0)
    {
        m.pendingZeros += (uint64_t) n;
        return false;
    }
    const int got = m.fifo.push(lr, n);
    m.pendingZeros += (uint64_t) (n - got);
    return got == n;
}

std::string timeStamp()
{
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_r(&t, &tm);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H-%M-%S", &tm);
    return buf;
}

// One take, from the start the audio thread set to its end. Returns the REC line's result text.
std::string runTake()
{
    Take t;
    t.internal = g_internal.load();
    t.stamp = timeStamp();
    const uint64_t start = g_startFrame.load(std::memory_order_acquire);
    const uint32_t members = g_members.load(std::memory_order_acquire);
    for (int i = 0; i < kMaxSlots; ++i)
    {
        Slot& s = g_slots[i];
        if (!((members >> i) & 1u) || !s.used.load()) continue;
        auto m = std::make_unique<Member>();
        m->slot = &s;
        m->gen = s.gen.load();
        const uint32_t mask = s.mask.load(std::memory_order_relaxed);
        m->mix.start(mask, s.gain.load(std::memory_order_relaxed));
        char sample[64] = "";
        const int track = s.midiTrack.load(std::memory_order_relaxed);
        if (track >= 0 && !dtb::midi::sampleName(track, sample, sizeof sample, nullptr)) sample[0] = 0;
        std::string name = fileName(mask, sample);
        for (int n = 2;; ++n)
        {
            bool clash = false;
            for (auto& o : t.members) clash = clash || o->name == name;
            if (!clash) break;
            name = fileName(mask, sample) + " (" + std::to_string(n) + ")";
        }
        m->name = name;
        t.members.push_back(std::move(m));
    }
    if (t.members.empty())
    {
        g_active.store(false, std::memory_order_release);
        return "";
    }

    std::thread disk(diskMain, &t);
    const int count = (int) t.members.size();
    std::vector<float> mixed((size_t) kChunk * 2), zeros((size_t) kChunk * 2, 0.0f);
    uint64_t cursor = start;
    bool gap = false, usb = false;
    long shownSeconds = -1;
    bool shownReady = false;
    for (;;)
    {
        if (t.error.load() != kNone || !g_run.load()) break;
        if (state() != kStreaming) { usb = true; break; }
        const uint64_t end = g_endFrame.load(std::memory_order_acquire);
        bool live = false;
        for (auto& m : t.members)
        {
            if (!m->done && (m->slot->gen.load() != m->gen || !m->slot->used.load())) m->done = true;
            live = live || !m->done;
        }
        if (!live) break;

        if (!g_hold.load(std::memory_order_relaxed))
        {
            const float* ring = dtb::ring();
            const uint64_t w = written();
            const uint64_t oldest = w > (uint64_t) kRingFrames - kRingMargin ? w - ((uint64_t) kRingFrames - kRingMargin) : 0;
            if (cursor < oldest)   // fell behind the ring: those frames are gone
            {
                const uint64_t lost = std::min(oldest, end) - cursor;
                for (auto& m : t.members)
                    if (!m->done) m->pendingZeros += lost;
                cursor += lost;
                gap = true;
            }
            // Never past what the readers have played: the file holds what was heard, up to Stop.
            const uint64_t limit = std::min({w, end, g_readPos.load(std::memory_order_acquire)});
            while (cursor < limit)
            {
                const int n = (int) std::min<uint64_t>(limit - cursor, kChunk);
                for (auto& m : t.members)
                {
                    if (m->done) continue;
                    m->mix.mix(ring, cursor, n, m->slot->mask.load(std::memory_order_relaxed),
                               m->slot->gain.load(std::memory_order_relaxed), mixed.data());
                    const bool overwritten = written() > cursor + (uint64_t) kRingFrames;   // torn by the writer
                    if (overwritten) gap = true;
                    if (!push(*m, overwritten ? zeros.data() : mixed.data(), n, zeros.data())) gap = true;
                }
                cursor += (uint64_t) n;
            }
        }
        if (end != kNoEnd && cursor >= end) break;

        const bool ready = t.ready.load(std::memory_order_acquire);
        const long seconds = (long) ((cursor - start) / 48000);
        if (seconds != shownSeconds || ready != shownReady)
        {
            shownSeconds = seconds;
            shownReady = ready;
            char buf[64];
            std::snprintf(buf, sizeof buf, "REC %ld:%02ld x%d", seconds / 60, seconds % 60, count);
            setLine(std::string(buf) + (ready ? " -> " + t.driveName : ""));
        }
        sleepMs(kTakeMs);
    }
    t.finished.store(true, std::memory_order_release);
    disk.join();
    g_active.store(false, std::memory_order_release);

    switch (t.error.load())
    {
        case kNoDrive: return "REC: no drive";
        case kCannotWrite: return "REC: cannot write";
        case kDiskFull: return "REC: disk full";
        default: break;
    }
    if (usb) return "REC stopped: USB lost";
    if (gap) return "REC: gap in take";
    return count == 1 ? "Saved 1 file" : "Saved " + std::to_string(count) + " files";
}

void recorderMain()
{
    nameThread("DTTrack rec");
    uint32_t seen = g_takeSerial.load(std::memory_order_acquire);
    double lastScan = -1e9, resultUntil = -1e9;
    bool scannedInternal = false;
    while (g_run.load())
    {
        const uint32_t serial = g_takeSerial.load(std::memory_order_acquire);
        if (serial != seen)
        {
            seen = serial;
            const std::string result = runTake();
            if (!result.empty())
            {
                setLine(result);
                resultUntil = now() + kResultSeconds;
            }
            lastScan = -1e9;
            continue;
        }
        if (now() >= resultUntil)
        {
            if (!anyWants())
            {
                setLine("");
                lastScan = -1e9;
            }
            else if (now() - lastScan >= kScanSeconds || g_internal.load() != scannedInternal)
            {
                lastScan = now();
                scannedInternal = g_internal.load();
                const std::vector<Drive> d = scanDrives();
                const int i = pick(d, scannedInternal);
                setLine(i < 0 ? "REC: no drive" : "REC " + driveLine(d[(size_t) i]));
            }
        }
        sleepMs(kIdleMs);
    }
    setLine("");
}

} // namespace

Slot* join()
{
    std::lock_guard<std::mutex> lock(g_life);
    Slot* got = nullptr;
    for (Slot& s : g_slots)
    {
        int expected = 0;
        if (s.used.compare_exchange_strong(expected, 1))
        {
            got = &s;
            break;
        }
    }
    if (!got) return nullptr;
    got->wants.store(0);
    got->mask.store(0);
    got->gain.store(1.0f);
    got->midiTrack.store(-1);
    got->known = got->lastPlaying = got->havePos = false;
    got->gen.fetch_add(1);
    if (g_joined++ == 0)
    {
        g_run.store(true);
        g_thread = std::thread(recorderMain);
    }
    return got;
}

void leave(Slot* s)
{
    if (!s) return;
    std::lock_guard<std::mutex> lock(g_life);
    s->wants.store(0);
    s->gen.fetch_add(1);
    s->used.store(0);
    if (--g_joined == 0)
    {
        g_run.store(false);
        if (g_thread.joinable()) g_thread.join();
    }
}

void onBlock(Slot* s, bool playing, bool posValid, double pos, int frames)
{
    if (!s) return;
    const double here = posValid ? pos : s->nextPos;   // (a block that did not step: where it would be)
    const bool hereKnown = posValid || s->havePos;
    if (posValid)
    {
        s->havePos = true;
        s->nextPos = pos + frames * kRatio;
        g_readPos.store((uint64_t) std::llround(s->nextPos), std::memory_order_release);
    }
    else if (s->havePos)
        s->nextPos += frames * kRatio;
    const bool known = s->known, was = s->lastPlaying;
    s->known = true;
    s->lastPlaying = playing;
    if (!known || was == playing) return;

    if (playing)
    {
        if (!posValid || g_active.load(std::memory_order_acquire) || state() != kStreaming) return;
        uint32_t members = 0;
        for (int i = 0; i < kMaxSlots; ++i)
            if (g_slots[i].used.load(std::memory_order_relaxed) && g_slots[i].wants.load(std::memory_order_relaxed))
                members |= 1u << i;
        if (!members) return;
        bool expected = false;
        if (!g_active.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) return;
        g_startFrame.store((uint64_t) std::llround(pos), std::memory_order_relaxed);
        g_endFrame.store(kNoEnd, std::memory_order_relaxed);
        g_members.store(members, std::memory_order_relaxed);
        g_takeSerial.fetch_add(1, std::memory_order_release);
    }
    else
    {
        if (!g_active.load(std::memory_order_acquire) || !hereKnown) return;
        const uint64_t start = g_startFrame.load(std::memory_order_relaxed);
        const uint64_t end = std::max<uint64_t>(start, (uint64_t) std::llround(here));
        uint64_t expected = kNoEnd;
        g_endFrame.compare_exchange_strong(expected, end, std::memory_order_acq_rel);
    }
}

void setInternal(bool internal) { g_internal.store(internal, std::memory_order_relaxed); }

uint32_t lineSerial() { return g_lineSerial.load(std::memory_order_acquire); }

std::string lineText()
{
    std::lock_guard<std::mutex> lock(g_lineMutex);
    return g_line;
}

std::string fileName(uint32_t mask, const char* sample)
{
    static const char* kReturns[4] = {"Delay", "Reverb", "Chorus", "Input"};
    std::string name;
    auto add = [&](const std::string& part) { name += (name.empty() ? "" : "+") + part; };
    if (mask & 1u) add("Main");
    int tracks = 0, track = -1;
    for (int t = 1; t <= 16; ++t)
        if ((mask >> t) & 1u)
        {
            char buf[8];
            std::snprintf(buf, sizeof buf, "T%02d", t);
            add(buf);
            ++tracks;
            track = t;
        }
    for (int r = 0; r < 4; ++r)
        if ((mask >> (17 + r)) & 1u) add(kReturns[r]);
    if (name.empty()) name = "Empty";
    if (tracks == 1 && mask == (1u << track) && sample && *sample) name += std::string(" ") + sample;
    for (char& c : name)
    {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == ' ' || c == '-' || c == '_' || c == '+' || c == '(' || c == ')' || c == '.';
        if (!ok) c = '_';
    }
    if (name.size() > 60) name.resize(60);
    return name;
}

void testHoldCopy(bool hold) { g_hold.store(hold); }

} // namespace dtb::rec
