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

constexpr uint64_t kNoEnd = ~0ull, kNoStart = ~0ull;
constexpr double kRatio = 48000.0 / 44100.0;    // stream frames per host frame (nominal)
constexpr int kChunk = 1024;                     // frames mixed at a time
constexpr int kFifoFrames = 8 * 48000;           // per file: 8 s of disk stall
constexpr uint64_t kRingMargin = 512;            // frames kept clear of the writer
constexpr int kIdleMs = 50, kTakeMs = 10, kDiskMs = 20;
constexpr double kJoinSeconds = 0.025;           // the other devices' instances see the same Play within this ...
constexpr double kSettleSeconds = 0.035;         // ... and the recorder looks which did after this
constexpr double kStopSeconds = 0.25;            // a device whose instances saw no Stop ends this long after another's
constexpr double kScanSeconds = 3.0, kResultSeconds = 10.0, kHeaderSeconds = 2.0;

Slot g_slots[kMaxSlots];
std::mutex g_life;          // join/leave (UI thread)
int g_joined = 0;
std::thread g_thread;
std::atomic<bool> g_run{false};

// The take: opened by the first audio thread that sees Play (g_active false -> true), finished by the recorder.
// Each device's part is set by the first of its instances that sees that Play, and that Stop.
struct Part
{
    std::atomic<uint64_t> start{kNoStart};   // its first stream frame; kNoStart: not in the take
    std::atomic<uint64_t> end{kNoEnd};
    std::atomic<uint64_t> readPos{0};        // during a take: the end of the last block its readers played
};
Part g_parts[kMaxUnits];
std::atomic<bool> g_active{false};
std::atomic<double> g_openedAt{0.0};         // when (0: just now, the opener has not stored it yet)
std::atomic<uint32_t> g_takeSerial{0};
std::atomic<uint64_t> g_members{0};          // the slots that wanted recording at Play

// The take is over: clean parts first, so that the next Play finds them clean the moment it opens a take.
void clearTake()
{
    for (Part& p : g_parts)
    {
        p.start.store(kNoStart, std::memory_order_relaxed);
        p.end.store(kNoEnd, std::memory_order_relaxed);
    }
    g_openedAt.store(0.0, std::memory_order_relaxed);
    g_active.store(false, std::memory_order_release);
}

std::atomic<bool> g_internal{false};
std::atomic<TakeSaved> g_takeSaved{nullptr};
std::atomic<bool> g_hold{false};
std::atomic<bool> g_holdDisk{false};
std::atomic<int> g_fifoFrames{0};      // tests: FIFO size for the next take (0: kFifoFrames)
constexpr double kLeaveSeconds = 0.5;   // the last instance left mid-take: the disk gets this long to finish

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
    explicit Fifo(int frames) : frames_((uint64_t) frames), buf_((size_t) frames * 2) {}
    int push(const float* lr, int n)
    {
        const uint64_t w = w_.load(std::memory_order_relaxed), r = r_.load(std::memory_order_acquire);
        const int room = (int) std::min<uint64_t>((uint64_t) n, frames_ - (w - r));
        for (int i = 0; i < room; ++i)
        {
            const size_t at = (size_t) ((w + (uint64_t) i) % frames_) * 2;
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
            const size_t at = (size_t) ((r + (uint64_t) i) % frames_) * 2;
            lr[2 * i] = buf_[at];
            lr[2 * i + 1] = buf_[at + 1];
        }
        r_.store(r + (uint64_t) got, std::memory_order_release);
        return got;
    }
    bool empty() const { return r_.load(std::memory_order_acquire) == w_.load(std::memory_order_acquire); }

private:
    uint64_t frames_;
    std::vector<float> buf_;
    std::atomic<uint64_t> w_{0}, r_{0};
};

struct Member
{
    explicit Member(int fifoFrames) : fifo(fifoFrames) {}
    Slot* slot = nullptr;
    int unit = 0;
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
    std::atomic<bool> diskDone{false};   // the disk thread has finished (it can be joined at once)
    bool gap = false;                    // set by the recorder before `finished`, like the next two
    int parts = 0, lost = 0;             // devices in the take, and those lost during it
};

bool makeDir(const std::string& p) { return mkdir(p.c_str(), 0777) == 0 || errno == EEXIST; }

// Make <drive>/DT Track Recordings/<stamp>[ (n)]; "" on failure.
std::string makeTakeFolder(const std::string& drive, const std::string& stamp)
{
    const std::string base = drive + "/DT Track Recordings";
    if (!makeDir(base)) return "";
    for (int n = 1; n < 100; ++n)
    {
        const std::string f = base + "/" + stamp + (n > 1 ? " (" + std::to_string(n) + ")" : "");
        if (mkdir(f.c_str(), 0777) == 0) return f;
        if (errno != EEXIST) return "";
    }
    return "";
}

void diskWork(Take* t)
{
    const std::vector<Drive> drives = scanDrives();
    int i = pick(drives, t->internal);
    if (i < 0) { t->error.store(kNoDrive); return; }
    std::string folder = makeTakeFolder(drives[(size_t) i].path, t->stamp);
    if (folder.empty() && drives[(size_t) i].external)   // the external drive failed: try the internal one
    {
        i = pick(drives, true);
        if (i >= 0) folder = makeTakeFolder(drives[(size_t) i].path, t->stamp);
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
    double lastHeader = now(), deadline = 0.0;
    for (;;)
    {
        // The last instance left (the MPC is waiting in its destructor): finish within kLeaveSeconds with
        // what is already here, without the trailing silence. The files stay valid, just shorter.
        if (!g_run.load() && deadline == 0.0) deadline = now() + kLeaveSeconds;
        if (deadline > 0.0 && now() >= deadline) return;   // (the writers close themselves)
        if (g_holdDisk.load() && g_run.load()) { sleepMs(kDiskMs); continue; }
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
        for (uint64_t z = t->members[k]->pendingZeros; z > 0 && deadline == 0.0;)
        {
            const int n = (int) std::min<uint64_t>(z, kChunk);
            if (!files[k]->write(buf.data(), n)) { fail(); return; }
            z -= (uint64_t) n;
        }
        if (!files[k]->close()) { fail(); return; }
    }
    const TakeSaved saved = g_takeSaved.load();
    if (saved && deadline == 0.0)
    {
        const std::string time = t->stamp.size() >= 19 ? t->stamp.substr(11, 8) : t->stamp;
        std::vector<std::pair<std::string, std::string>> list;
        for (auto& m : t->members) list.push_back({folder + "/" + m->name + ".wav", "DT " + time + " " + m->name});
        saved(list);
    }
}

void diskMain(Take* t)
{
    nameThread("DTTrack disk");
    diskWork(t);
    t->diskDone.store(true, std::memory_order_release);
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

// Takes that have ended, still being written by their disk threads (recorder thread only).
struct Closing
{
    std::unique_ptr<Take> take;
    std::thread disk;
};
std::vector<Closing> g_closing;
double g_resultUntil = -1e9;

std::string resultText(const Take& t)
{
    switch (t.error.load())
    {
        case kNoDrive: return "REC: no drive";
        case kCannotWrite: return "REC: cannot write";
        case kDiskFull: return "REC: disk full";
        default: break;
    }
    const size_t n = t.members.size();
    if (t.lost && t.lost == t.parts) return "REC stopped: USB lost";
    if (t.lost) return "Saved " + std::to_string(n) + (n == 1 ? " file" : " files") + ", USB lost";
    if (t.gap) return "REC: gap in take";
    return n == 1 ? "Saved 1 file" : "Saved " + std::to_string(n) + " files";
}

// Join the disk threads that are done (all of them with wait). A result is shown unless a newer take
// is running (its own line wins).
void reap(bool wait)
{
    for (size_t k = 0; k < g_closing.size();)
    {
        Closing& c = g_closing[k];
        if (!wait && !c.take->diskDone.load(std::memory_order_acquire)) { ++k; continue; }
        c.disk.join();
        if (!g_active.load(std::memory_order_acquire) && g_run.load())
        {
            setLine(resultText(*c.take));
            g_resultUntil = now() + kResultSeconds;
        }
        g_closing.erase(g_closing.begin() + (long) k);
    }
}

// One device's part of a running take (the recorder thread's).
struct Cut
{
    int unit = 0;
    uint64_t start = 0, cursor = 0;
    bool over = false;
};

// Copy what device `cut.unit` delivered and its readers played into its members' FIFOs.
void copyPart(Take& t, Cut& cut, uint64_t end, uint64_t readPos, float* mixed, const float* zeros)
{
    const float* ring = dtb::ring(cut.unit);
    const Window win = copyWindow(cut.cursor, end, written(cut.unit), readPos);
    if (win.lost > 0)   // fell behind the ring: those frames are gone
    {
        for (auto& m : t.members)
            if (m->unit == cut.unit && !m->done) m->pendingZeros += win.lost;
        cut.cursor += win.lost;
        t.gap = true;
    }
    while (cut.cursor < win.limit)
    {
        const int n = (int) std::min<uint64_t>(win.limit - cut.cursor, kChunk);
        for (auto& m : t.members)
        {
            if (m->unit != cut.unit || m->done) continue;
            m->mix.mix(ring, cut.cursor, n, m->slot->mask.load(std::memory_order_relaxed),
                       m->slot->gain.load(std::memory_order_relaxed), mixed);
            std::atomic_thread_fence(std::memory_order_acquire);
            // Torn by the writer (it fills a whole USB delivery before it counts it)?
            const bool overwritten = written(cut.unit) + (uint64_t) kBurstFrames > cut.cursor + (uint64_t) kRingFrames;
            if (overwritten) t.gap = true;
            if (!push(*m, overwritten ? zeros : mixed, n, zeros)) t.gap = true;
        }
        cut.cursor += (uint64_t) n;
    }
}

// A member's file name, unique in the take.
std::string memberName(const Take& t, const Slot& s, int unit, const UnitList& list, bool several)
{
    const uint32_t mask = s.mask.load(std::memory_order_relaxed);
    char sample[64] = "";
    const int track = s.midiTrack.load(std::memory_order_relaxed);
    if (track >= 0 && !dtb::midi::sampleName(unit, track, sample, sizeof sample, nullptr)) sample[0] = 0;
    // A Rytm: the output's name ("T03 RS_CP"); it has no sample names.
    if (identDevice(list.ident[unit]) == kRytm2)
        for (int pad = 1; pad <= 8; ++pad)
            if (mask == (1u << pad)) std::snprintf(sample, sizeof sample, "%s", ar2::kPadNames[pad - 1]);
    const std::string base = (several ? unitTag(list, unit) + " " : "") + fileName(mask, sample, identDevice(list.ident[unit]));
    std::string name = base;
    for (int n = 2;; ++n)
    {
        bool clash = false;
        for (auto& o : t.members) clash = clash || o->name == name;
        if (!clash) return name;
        name = base + " (" + std::to_string(n) + ")";
    }
}

// One take, from the starts the audio threads set to its end. Its disk thread goes on writing after the
// copy ends; the take is cleared at once so the next Play can start a new one.
void runTake()
{
    auto t = std::make_unique<Take>();
    t->internal = g_internal.load();
    t->stamp = timeStamp();
    // Every device's instances see the Play in the same host cycle, one after another: let them all have it.
    while (g_run.load() && now() - g_openedAt.load() < kSettleSeconds) sleepMs(5);
    const uint64_t members = g_members.load(std::memory_order_acquire);
    const UnitList list = units();
    std::vector<Cut> cuts;
    for (int u = 0; u < kMaxUnits; ++u)
    {
        const uint64_t start = g_parts[u].start.load(std::memory_order_acquire);
        bool any = false;
        for (int i = 0; i < kMaxSlots; ++i)
            any = any || (((members >> i) & 1u) && g_slots[i].used.load() && g_slots[i].unit.load() == u);
        if (start != kNoStart && any) cuts.push_back({u, start, start, false});
    }
    const int fifoFrames = g_fifoFrames.load() > 0 ? g_fifoFrames.load() : kFifoFrames;
    for (int i = 0; i < kMaxSlots; ++i)
    {
        Slot& s = g_slots[i];
        const int unit = s.unit.load();
        const bool in = std::any_of(cuts.begin(), cuts.end(), [&](const Cut& c) { return c.unit == unit; });
        if (!((members >> i) & 1u) || !s.used.load() || !in) continue;
        auto m = std::make_unique<Member>(fifoFrames);
        m->slot = &s;
        m->unit = unit;
        m->gen = s.gen.load();
        m->mix.start(s.mask.load(std::memory_order_relaxed), s.gain.load(std::memory_order_relaxed));
        m->name = memberName(*t, s, unit, list, cuts.size() > 1);
        t->members.push_back(std::move(m));
    }
    if (t->members.empty())
    {
        clearTake();
        return;
    }
    t->parts = (int) cuts.size();

    Take* tp = t.get();
    std::thread disk(diskMain, tp);
    const int count = (int) t->members.size();
    std::vector<float> mixed((size_t) kChunk * 2), zeros((size_t) kChunk * 2, 0.0f);
    double firstEnd = 0.0;   // when the first device's Stop was seen
    long shownSeconds = -1;
    bool shownReady = false;
    for (;;)
    {
        reap(false);
        if (t->error.load() != kNone || !g_run.load()) break;
        for (auto& m : t->members)
            if (!m->done && (m->slot->gen.load() != m->gen || !m->slot->used.load() || m->slot->unit.load() != m->unit))
                m->done = true;   // gone, or on another device now

        bool running = false;
        uint64_t longest = 0;
        for (Cut& cut : cuts)
        {
            if (!cut.over && state(cut.unit) != kStreaming)
            {
                cut.over = true;
                ++t->lost;
            }
            if (!cut.over)
                cut.over = std::none_of(t->members.begin(), t->members.end(),
                                        [&](const std::unique_ptr<Member>& m) { return m->unit == cut.unit && !m->done; });
            if (!cut.over)
            {
                // The read position first, then the end: Stop stores its end before it moves the read position,
                // so a read position seen here never runs past an end not yet seen.
                const Part& part = g_parts[cut.unit];
                const uint64_t readPos = part.readPos.load(std::memory_order_acquire);
                const uint64_t end = part.end.load(std::memory_order_acquire);
                if (!g_hold.load(std::memory_order_relaxed)) copyPart(*t, cut, end, readPos, mixed.data(), zeros.data());
                if (end != kNoEnd && firstEnd == 0.0) firstEnd = now();
                cut.over = end != kNoEnd ? cut.cursor >= end : firstEnd > 0.0 && now() - firstEnd > kStopSeconds;
            }
            running = running || !cut.over;
            longest = std::max(longest, cut.cursor - cut.start);
        }
        if (!running) break;

        const bool ready = t->ready.load(std::memory_order_acquire);
        const long seconds = (long) (longest / 48000);
        if (seconds != shownSeconds || ready != shownReady)
        {
            shownSeconds = seconds;
            shownReady = ready;
            char buf[64];
            std::snprintf(buf, sizeof buf, "REC %ld:%02ld x%d", seconds / 60, seconds % 60, count);
            setLine(std::string(buf) + (ready ? " -> " + t->driveName : ""));
        }
        sleepMs(kTakeMs);
    }
    t->finished.store(true, std::memory_order_release);
    clearTake();
    g_closing.push_back({std::move(t), std::move(disk)});
}

// seen: the take serial when the thread was started (read in join(), before any block of the joining
// instance can request a take).
void recorderMain(uint32_t seen)
{
    nameThread("DTTrack rec");
    double lastScan = -1e9;
    bool scannedInternal = false;
    while (g_run.load())
    {
        reap(false);
        const uint32_t serial = g_takeSerial.load(std::memory_order_acquire);
        if (serial != seen)
        {
            seen = serial;
            runTake();
            lastScan = -1e9;
            continue;
        }
        if (now() >= g_resultUntil && g_closing.empty())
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
    reap(true);   // (the disk threads finish within kLeaveSeconds now that g_run is false)
    clearTake();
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
    got->unit.store(-1);
    got->known = got->lastPlaying = got->havePos = false;
    got->gen.fetch_add(1);
    if (g_joined++ == 0)
    {
        clearTake();   // (a Play edge seen just before the last leave)
        g_run.store(true);
        g_thread = std::thread(recorderMain, g_takeSerial.load(std::memory_order_acquire));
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

namespace {

// This instance saw Play on device `unit` at stream frame `pos`: open a take, or, if another device's instance just
// opened it for this same Play, add this device to it.
void seePlay(int unit, double pos)
{
    const uint64_t start = (uint64_t) std::llround(pos);
    if (!g_active.load(std::memory_order_acquire))
    {
        uint64_t members = 0;
        for (int i = 0; i < kMaxSlots; ++i)
            if (g_slots[i].used.load(std::memory_order_relaxed) && g_slots[i].wants.load(std::memory_order_relaxed))
                members |= 1ull << i;
        bool expected = false;
        if (members && g_active.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
        {
            g_openedAt.store(now(), std::memory_order_relaxed);
            g_parts[unit].start.store(start, std::memory_order_relaxed);
            g_members.store(members, std::memory_order_relaxed);
            g_takeSerial.fetch_add(1, std::memory_order_release);
            return;
        }
        if (!members) return;
    }
    const double opened = g_openedAt.load(std::memory_order_relaxed);
    if (opened > 0.0 && now() - opened > kJoinSeconds) return;   // an older take, or this instance comes late
    for (const Part& p : g_parts)
        if (p.end.load(std::memory_order_relaxed) != kNoEnd) return;
    uint64_t expected = kNoStart;
    g_parts[unit].start.compare_exchange_strong(expected, start, std::memory_order_release);
}

} // namespace

void onBlock(Slot* s, int unit, bool playing, bool posValid, double pos, int frames)
{
    if (!s) return;
    if (unit != s->unit.load(std::memory_order_relaxed))   // (another device: its frames are its own)
    {
        s->unit.store(unit, std::memory_order_release);
        s->havePos = false;
    }
    const double here = posValid ? pos : s->nextPos;   // (a block that did not step: where it would be)
    const bool hereKnown = posValid || s->havePos;
    if (posValid)
    {
        s->havePos = true;
        s->nextPos = pos + frames * kRatio;
    }
    else if (s->havePos)
        s->nextPos += frames * kRatio;
    const bool known = s->known, was = s->lastPlaying;
    s->known = true;
    s->lastPlaying = playing;
    if (unit < 0) return;

    Part& part = g_parts[unit];
    if (known && was != playing)
    {
        if (playing)
        {
            if (posValid && state(unit) == kStreaming) seePlay(unit, pos);
        }
        else if (g_active.load(std::memory_order_acquire) && hereKnown)
        {
            const uint64_t start = part.start.load(std::memory_order_relaxed);
            uint64_t expected = kNoEnd;
            if (start != kNoStart)
                part.end.compare_exchange_strong(expected, std::max<uint64_t>(start, (uint64_t) std::llround(here)), std::memory_order_acq_rel);
        }
    }
    // Only during a take, and after any end above (the recorder reads this first, then the end).
    if (posValid && g_active.load(std::memory_order_acquire))
        part.readPos.store((uint64_t) std::llround(s->nextPos), std::memory_order_release);
}

void setInternal(bool internal) { g_internal.store(internal, std::memory_order_relaxed); }
void setTakeSaved(TakeSaved fn) { g_takeSaved.store(fn); }

bool takeActive() { return g_active.load(std::memory_order_acquire); }

Window copyWindow(uint64_t cursor, uint64_t end, uint64_t w, uint64_t readPos)
{
    Window win;
    win.limit = std::min({w, end, readPos});
    const uint64_t keep = (uint64_t) kRingFrames - kRingMargin;
    const uint64_t oldest = w > keep ? w - keep : 0;
    if (cursor < oldest && cursor < end) win.lost = std::min(oldest, end) - cursor;
    return win;
}

uint32_t lineSerial() { return g_lineSerial.load(std::memory_order_acquire); }

std::string lineText()
{
    std::lock_guard<std::mutex> lock(g_lineMutex);
    return g_line;
}

std::string fileName(uint32_t mask, const char* sample, Device dev)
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
            const char* bus = dev == kTonverk ? tv::pairName(t) : nullptr;
            add(bus ? bus : buf);
            ++tracks;
            track = t;
        }
    for (int r = 0; r < 4; ++r)
        if ((mask >> (17 + r)) & 1u)
        {
            const char* send = dev == kTonverk ? tv::pairName(17 + r) : nullptr;
            add(send ? send : kReturns[r]);
        }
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
void testHoldDisk(bool hold) { g_holdDisk.store(hold); }
void testFifoFrames(int frames) { g_fifoFrames.store(frames); }
uint64_t testReadPos() { return g_parts[0].readPos.load(); }

} // namespace dtb::rec
