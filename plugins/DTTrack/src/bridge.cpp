// bridge.cpp - see bridge.h.
//
// Licence: GPL-3.0-or-later (the plugin includes Overwitch's GPL headers).

#include "bridge.h"
#include "plugin_id.h"   // each plugin project has its own

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

namespace dtb {

const char* sourceName(int s)
{
    static const char* kNames[kNumSources] = {
        "Main", "Track 1", "Track 2", "Track 3", "Track 4", "Track 5", "Track 6", "Track 7", "Track 8",
        "Track 9", "Track 10", "Track 11", "Track 12", "Track 13", "Track 14", "Track 15", "Track 16",
        "Delay", "Reverb", "Chorus", "Input"};
    return (s >= 0 && s < kNumSources) ? kNames[s] : "?";
}

double nowSeconds()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}


// ---- instances and places ----

namespace {
InstanceStats g_slots[kMaxInstances];
std::atomic<uint64_t> g_idents[kMaxUnits];   // the unit at each place (0: none)
std::atomic<uint32_t> g_epoch{1};
Timeline g_timelines[kMaxUnits];

bool isPlace(int u) { return u >= 0 && u < kMaxUnits; }
void newEpoch() { g_epoch.fetch_add(1, std::memory_order_acq_rel); }

// A free slot, cleared (UI thread, under the life lock). nullptr: all taken.
InstanceStats* takeSlot()
{
    for (InstanceStats& s : g_slots)
        if (!s.used.load())
        {
            s.targetFrames = 0;   // (sharedTarget() must not see the last owner's latency)
            s.lagFrames = 0;
            s.ratio = 0;
            s.resyncs = 0;
            s.underruns = 0;
            s.blocks = 0;
            s.want.store(0);
            s.unit.store(-1);
            s.used.store(1);
            return &s;
        }
    return nullptr;
}

void freeSlot(InstanceStats* slot)
{
    if (!slot) return;
    slot->sourceMask.store(0);
    slot->othersMask.store(0);
    slot->want.store(0);
    slot->unit.store(-1);
    slot->used.store(0);
    newEpoch();   // (a unit it held exactly may be free for another now)
}
} // namespace

UnitList units()
{
    UnitList l;
    for (int u = 0; u < kMaxUnits; ++u) l.ident[u] = g_idents[u].load(std::memory_order_acquire);
    return l;
}

uint32_t unitsEpoch() { return g_epoch.load(std::memory_order_acquire); }

void setWant(InstanceStats* slot, Ident want)
{
    if (slot && slot->want.exchange(want, std::memory_order_acq_rel) != want) newEpoch();
}

void setFirstWant(InstanceStats* slot, Ident want)
{
    uint64_t none = 0;
    if (slot && slot->want.compare_exchange_strong(none, want, std::memory_order_acq_rel)) newEpoch();
}

int placeFor(const InstanceStats* slot, Ident want)
{
    Ident wants[kMaxInstances + 1];
    int places[kMaxInstances + 1];
    int n = 0;
    wants[n++] = want;
    for (const InstanceStats& s : g_slots)
        if (&s != slot && s.used.load(std::memory_order_relaxed))
            if (const Ident w = s.want.load(std::memory_order_acquire)) wants[n++] = w;
    resolve(wants, n, units(), places);
    return places[0];
}

Timeline& timeline(int u) { return g_timelines[u]; }

double sharedTarget(double own)
{
    double t = own;
    for (InstanceStats& s : g_slots)
        if (s.used.load(std::memory_order_relaxed))
        {
            const double v = s.targetFrames.load(std::memory_order_relaxed);
            if (v > t) t = v;
        }
    return t;
}

} // namespace dtb

#if !defined(__linux__)

// Desktop builds (host simulator): no Overbridge, the plugin outputs silence.
namespace dtb {
namespace {
float g_silence[kRingFrames * kChannels];
std::atomic<State> g_testState{kStopped};
InstanceStats* g_lastSlot = nullptr;
std::atomic<int> g_testRefused{-1};
const bool g_testInit = (g_idents[0].store(makeIdent(kDigitakt2, "stub")), true);
} // namespace
InstanceStats* acquire() { return g_lastSlot = takeSlot(); }
void release(InstanceStats* slot) { freeSlot(slot); }
void testSetState(State s) { g_testState.store(s); }
void testSetUnit(int u, Ident ident) { g_idents[u].store(ident); newEpoch(); }
void testSetDevice(Device d) { testSetUnit(0, makeIdent(d, "stub")); }
InstanceStats* testLastSlot() { return g_lastSlot; }
State bridgeState() { return g_testState.load() == kStopped ? kStopped : kSearching; }
State state(int u) { return refused(u) ? kError : isPlace(u) && g_idents[u].load() ? g_testState.load() : kSearching; }
bool refused(int u) { return isPlace(u) && g_testRefused.load() == u; }
void testSetRefused(int u, bool on) { g_testRefused.store(on ? u : -1); }
uint32_t usbAddress(int u) { return isPlace(u) ? (uint32_t) (1 << 8 | (u + 1)) : 0; }
const float* ring(int u) { return isPlace(u) ? g_silence : nullptr; }
uint64_t written(int) { return 0; }
bool model(int, Model&) { return false; }
} // namespace dtb

#else

#include <mutex>
#include <thread>
#include <pthread.h>
#include <sched.h>
#include <unistd.h>

#include "libusb.h"
#include "ow_engine.h"
#include "dt1_desc.h"
#include "dt2_desc.h"
#include "dn2_desc.h"
#include "ar2_desc.h"
#include "dn1_desc.h"
#include "tv_desc.h"
#include "usb_dl.h"
#include "usb_scan.h"

// ---- Pieces of Overwitch (overwitch.c / libsamplerate) the engine links to ----

int debug_level = 0;

void ow_set_thread_rt_priority(pthread_t thread, int p)
{
    sched_param param{};
    param.sched_priority = p;
    pthread_setschedparam(thread, SCHED_FIFO, &param);
}

size_t ow_get_frame_size_from_desc_tracks(unsigned int tracks, const struct ow_device_track* track)
{
    size_t s = 0;
    for (unsigned int i = 0; i < tracks; i++) s += track[i].size;
    return s;
}

// The engine resamples only on the host-to-device path, which DT Track never enables.
int src_simple(SRC_DATA*, int, int) { return 1; }
const char* src_strerror(int) { return "libsamplerate not linked"; }

namespace dtb {
namespace {

constexpr int kEnginePriority = 14;          // engine threads run at +1 = 15: below the MPC audio
                                             // threads (RR 20), above its MIDI threads (RR 10)
constexpr double kRetrySeconds = 2.0;        // after a failed start
constexpr double kSilentSeconds = 5.0;       // an Overbridge 3 stream that has delivered nothing by then is started again
constexpr double kRefusedRetrySeconds = 10.0;   // ... while other units play: starts cost USB time
const char* kStatusPath = DTB_STATUS_PATH;   // per plugin, from plugin_id.h

std::mutex g_life;             // UI-thread lifetime only
int g_refs = 0;
std::thread g_manager;
std::atomic<bool> g_run{false};
std::atomic<int> g_state{kStopped};     // the manager itself
char g_error[256] = "";                 // (manager thread)

// Overwitch's descriptions of the devices DT Track plays, by product id (usb_scan.h).
const ow_device_desc* descForPid(int pid)
{
    for (const ow_device_desc* d : {&DT2_DESC, &DT1_DESC, &DN2_DESC, &AR2_DESC, &DN1_DESC, &TV_DESC})
        if (d->pid == pid) return d;
    return nullptr;
}

// DLL state, the unit's USB thread only.
struct Dll
{
    bool init = false;
    double t = 0, frames = 0, rate = 0, b = 0, c = 0, period = 0;
};

// One device, at its place (its identity is g_idents[place]).
struct Unit
{
    // Any thread.
    std::atomic<int> state{kSearching};
    std::atomic<bool> refused{false};
    std::atomic<uint32_t> usb{0};
    std::atomic<float*> ring{nullptr};   // allocated with the place's first unit, never freed (readers may still look at it)
    std::atomic<uint64_t> written{0};
    // Write-position model, published with a sequence lock (the writer never waits).
    std::atomic<uint32_t> seq{0};
    std::atomic<double> mTime{0}, mFrames{0}, mRate{0};

    // The engine's USB thread.
    Dll dll;
    int outputs = kChannels;             // channels per frame (set before the engine starts, like the next)
    void (*toRing)(const float*, float*) = nullptr;   // a frame of another layout into the Digitakt II's layout (device.h)

    // The manager thread.
    UsbUnit where;
    const ow_device_desc* desc = nullptr;
    ow_engine* engine = nullptr;
    ow_context ctx{};                    // the engine keeps a pointer to it
    char error[256] = "";
    int missed = 0;                      // scans in a row that did not see it
    double retryAt = 0;
    double startedAt = 0;
    double lastT = 0;
    uint64_t lastW = 0;

    void publishModel(double t, double frames, double rate)
    {
        seq.fetch_add(1, std::memory_order_acq_rel);   // odd: writing
        mTime.store(t, std::memory_order_relaxed);
        mFrames.store(frames, std::memory_order_relaxed);
        mRate.store(rate, std::memory_order_relaxed);
        seq.fetch_add(1, std::memory_order_release);   // even: done
    }
    void resetModel()
    {
        dll = Dll();
        publishModel(0, 0, 0);
    }
};
Unit g_units[kMaxUnits];

// Called by a unit's USB thread for every delivery. The engine hands back the context's buffer pointer: the Unit.
size_t writeSpace(void*) { return (size_t) 1 << 30; }
size_t readSpace(void*) { return 0; }

size_t writeFrames(void* buffer, const char* buf, size_t size)
{
    Unit& unit = *(Unit*) buffer;
    float* ring = unit.ring.load(std::memory_order_relaxed);
    const int outputs = unit.outputs;
    const size_t frames = size / (outputs * sizeof(float));
    const float* src = (const float*) buf;
    uint64_t w = unit.written.load(std::memory_order_relaxed);
    if (outputs == kChannels)
    {
        size_t done = 0;
        while (done < frames)
        {
            size_t pos = (size_t) (w % kRingFrames);
            size_t n = frames - done;
            if (n > (size_t) kRingFrames - pos) n = kRingFrames - pos;
            memcpy(ring + pos * kChannels, src + done * kChannels, n * kChannels * sizeof(float));
            done += n;
            w += n;
        }
    }
    else
        for (size_t i = 0; i < frames; ++i, ++w)
            unit.toRing(src + i * outputs, ring + (size_t) (w % kRingFrames) * kChannels);
    unit.written.store(w, std::memory_order_release);

    // Delay-locked loop on (time, frames written). Bandwidth ~0.5 Hz.
    const double t = nowSeconds();
    Dll& d = unit.dll;
    if (!d.init)
    {
        d.init = true;
        d.period = (double) frames / kStreamRate;
        const double omega = 2.0 * M_PI * 0.5 * d.period;
        d.b = std::sqrt(2.0) * omega;
        d.c = omega * omega;
        d.t = t;
        d.frames = (double) w;
        d.rate = kStreamRate;
    }
    else
    {
        const double predicted = d.frames + d.rate * (t - d.t);
        const double e = (double) w - predicted;
        d.frames = predicted + d.b * e;
        d.rate += d.c * e / d.period;
        d.t = t;
    }
    unit.publishModel(d.t, d.frames, d.rate);
    unit.state.store(kStreaming, std::memory_order_relaxed);
    return size;
}

// For each instance, the pairs the other live instances on its unit play (its status line warns about doubles).
// Live: it processed since the last walk (a muted or stopped track's instance does not count).
void publishOthers()
{
    static uint32_t lastBlocks[kMaxInstances];
    uint32_t live[kMaxInstances];
    int unit[kMaxInstances];
    for (int i = 0; i < kMaxInstances; ++i)
    {
        InstanceStats& s = g_slots[i];
        const uint32_t b = s.blocks.load(std::memory_order_relaxed);
        unit[i] = s.unit.load(std::memory_order_relaxed);
        live[i] = s.used.load() && b != lastBlocks[i] ? s.sourceMask.load(std::memory_order_relaxed) : 0;
        lastBlocks[i] = b;
    }
    for (int i = 0; i < kMaxInstances; ++i)
    {
        uint32_t others = 0;
        for (int j = 0; j < kMaxInstances; ++j)
            if (j != i && unit[j] == unit[i]) others |= live[j];
        g_slots[i].othersMask.store(others, std::memory_order_relaxed);
    }
}

void writeStatus()
{
    publishOthers();
    char tmp[64];
    snprintf(tmp, sizeof tmp, "%s.tmp", kStatusPath);
    FILE* f = fopen(tmp, "w");
    if (!f) return;
    static const char* kStates[] = {"stopped", "searching", "starting", "streaming", "error"};
    const UnitList list = units();
    fprintf(f, "manager %s\ndevices %d\nerror %s\n", kStates[g_state.load()], list.count(), g_error);
    for (int i = 0; i < kMaxUnits; ++i)
    {
        Unit& u = g_units[i];
        if (!list.ident[i]) continue;
        const double t = nowSeconds();
        const uint64_t w = u.written.load(std::memory_order_acquire);
        const double measured = u.lastT > 0 && t > u.lastT ? (double) (w - u.lastW) / (t - u.lastT) : 0;
        u.lastT = t;
        u.lastW = w;
        Model m;
        model(i, m);
        fprintf(f, "unit %d device %s\nunit %d usb %d:%d port %s\nunit %d state %s\nunit %d error %s\n"
                   "unit %d written %llu rate_measured %.1f rate_model %.3f\n",
                i, unitName(list, i).c_str(), i, u.where.bus, u.where.address, u.where.path.c_str(), i,
                kStates[u.state.load()], i, u.error, i, (unsigned long long) w, measured, m.rate);
    }
    for (int i = 0; i < kMaxInstances; ++i)
    {
        InstanceStats& s = g_slots[i];
        if (!s.used.load()) continue;
        fprintf(f, "inst %d unit %d sources 0x%06x lag %.1f target %.1f ratio %.6f resyncs %u underruns %u blocks %u "
                   "block_frames %d samplePos %.0f host_nanos %.0f host_flags 0x%x call_time %.6f\n",
                i, s.unit.load(), (unsigned) s.sourceMask.load(), s.lagFrames.load(), s.targetFrames.load(), s.ratio.load(),
                s.resyncs.load(), s.underruns.load(), s.blocks.load(), s.blockFrames.load(), s.samplePos.load(),
                s.hostNanos.load(), s.hostFlags.load(), s.callTime.load());
    }
    fclose(f);
    rename(tmp, kStatusPath);
}

// ---- the manager thread: which units are there, an engine on each ----

bool othersStream(int me)
{
    for (int i = 0; i < kMaxUnits; ++i)
        if (i != me && g_units[i].engine && g_units[i].state.load() == kStreaming) return true;
    return false;
}

// The unit gave no stream. With others playing the likely reason is the USB bus: say so, and try again seldom.
void failed(int i)
{
    Unit& u = g_units[i];
    const bool refusedNow = othersStream(i);
    u.refused.store(refusedNow);
    u.state.store(kError);
    u.retryAt = nowSeconds() + (refusedNow ? kRefusedRetrySeconds : kRetrySeconds);
}

void stopUnit(int i)
{
    Unit& u = g_units[i];
    if (!u.engine) return;
    ow_engine_stop(u.engine);
    ow_engine_wait(u.engine);
    ow_engine_destroy(u.engine);
    u.engine = nullptr;
    u.resetModel();
    u.state.store(kSearching);
}

void startUnit(int i)
{
    Unit& u = g_units[i];
    if (!u.refused.load()) u.state.store(kStarting);   // (a refused one keeps saying so while it tries)
    u.outputs = (int) u.desc->outputs;                 // (the engine thread starts after this)
    u.toRing = u.desc == &DN1_DESC ? dn1::toCanonical : u.desc == &TV_DESC ? tv::toCanonical : dt1::toCanonical;   // (a Rytm MKII's 12 channels are a Digitakt (1)'s)
    ow_device* dev = (ow_device*) calloc(1, sizeof(ow_device));   // the engine frees it
    dev->desc = *u.desc;
    dev->vid = 0x1935;
    dev->pid = u.desc->pid;
    dev->bus = (uint8_t) u.where.bus;
    dev->address = (uint8_t) u.where.address;

    ow_engine* engine = nullptr;
    ow_err_t err = ow_engine_init_from_device(&engine, dev, kBlocksPerTransfer, OW_DEFAULT_XFR_TIMEOUT);
    if (err)
    {
        snprintf(u.error, sizeof u.error, "engine init: %s", ow_get_err_str(err));
        failed(i);
        return;
    }

    memset(&u.ctx, 0, sizeof u.ctx);
    u.ctx.write_space = writeSpace;
    u.ctx.write = writeFrames;
    u.ctx.read_space = readSpace;
    u.ctx.o2h_audio = &u;   // (handed to writeFrames; the engine itself never looks into it)
    u.ctx.options = OW_ENGINE_OPTION_O2H_AUDIO;
    u.ctx.set_rt_priority = ow_set_thread_rt_priority;
    u.ctx.priority = kEnginePriority;

    u.resetModel();
    timeline(i).invalidate();
    err = ow_engine_start(engine, &u.ctx);
    if (err)
    {
        snprintf(u.error, sizeof u.error, "engine start: %s", ow_get_err_str(err));
        ow_engine_destroy(engine);
        failed(i);
        return;
    }
    u.engine = engine;
    u.startedAt = nowSeconds();
    u.error[0] = 0;
}

// An engine that runs, or one that has stopped by itself.
void watchUnit(int i)
{
    Unit& u = g_units[i];
    const bool streamed = u.state.load() == kStreaming;
    const int status = (int) ow_engine_get_status(u.engine);
    if (status > OW_ENGINE_STATUS_STOP)
    {
        if (streamed) u.refused.store(false);
        // An engine whose packets it cannot read (a new OS) waits for ever without an error.
        else if (u.desc->version == OW_DEVICE_VERSION_3 && nowSeconds() - u.startedAt > kSilentSeconds)
        {
            stopUnit(i);
            snprintf(u.error, sizeof u.error, "no audio within %.0f s", kSilentSeconds);
            failed(i);
        }
        return;
    }
    snprintf(u.error, sizeof u.error, "stream stopped (status %d), reconnecting", status);
    stopUnit(i);
    if (streamed) u.retryAt = nowSeconds() + 1.0;
    else failed(i);
}

void removeUnit(int i)
{
    stopUnit(i);
    g_idents[i].store(0, std::memory_order_release);
    g_units[i].usb.store(0);
    g_units[i].refused.store(false);
    g_units[i].state.store(kSearching);
}

// Bring the places in line with what is on USB now.
void syncUnits()
{
    std::vector<UsbUnit> found = scanUsb();
    for (UsbUnit& f : found)
    {
        (void) f;
#ifdef DTTRACK_TEST_DEVICE
        // Test builds only (build.py --define DTTRACK_TEST_DEVICE=6, a number of device.h): any device plays as that
        // one (with its own frames), to see its screen, notes and CC numbers on the MPC without one.
        f.device = (Device) DTTRACK_TEST_DEVICE;
#endif
    }
    const std::vector<Ident> ids = identify(found);
    std::vector<bool> placed(found.size(), false);
    bool changed = false;
    for (int i = 0; i < kMaxUnits; ++i)
    {
        Unit& u = g_units[i];
        const Ident ident = g_idents[i].load();
        if (!ident) continue;
        bool there = false, moved = false;
        for (size_t k = 0; k < found.size(); ++k)
        {
            if (found[k].bus == u.where.bus && found[k].address == u.where.address && found[k].pid == u.where.pid)
                there = placed[k] = true;
            else
                moved = moved || ids[k] == ident;   // (plugged in again: a new address)
        }
        u.missed = there ? 0 : u.missed + 1;
        // One scan that misses a unit whose stream runs could be a bad read: look again first.
        if (there || (!moved && u.engine && u.state.load() == kStreaming && u.missed < 2)) continue;
        removeUnit(i);
        changed = true;
    }
    for (size_t k = 0; k < found.size(); ++k)
    {
        if (placed[k]) continue;
        const ow_device_desc* desc = descForPid(found[k].pid);
        int free = -1;
        bool taken = false;   // another unit has this serial and came first: tell them apart by the port
        for (int i = kMaxUnits - 1; i >= 0; --i)
        {
            const Ident at = g_idents[i].load();
            if (!at) free = i;
            taken = taken || at == ids[k];
        }
        if (free < 0 || !desc) continue;
        Unit& u = g_units[free];
        if (!u.ring.load()) u.ring.store(new float[(size_t) kRingFrames * kChannels](), std::memory_order_release);
        u.where = found[k];
        u.desc = desc;
        u.error[0] = 0;
        u.missed = 0;
        u.retryAt = 0;
        u.lastT = 0;
        u.usb.store((uint32_t) (found[k].bus << 8 | found[k].address));
        g_idents[free].store(taken ? portIdent(found[k]) : ids[k], std::memory_order_release);
        changed = true;
    }
    if (changed) newEpoch();
}

void managerMain()
{
    pthread_setname_np(pthread_self(), "DTTrack mgr");
    const bool usb = usb_dl_load(g_error, sizeof g_error);
    g_state.store(usb ? kSearching : kError);
    for (int tick = 0; g_run.load(); ++tick)
    {
        const bool second = tick % 10 == 0;
        if (usb)
        {
            if (second) syncUnits();
            for (int i = 0; i < kMaxUnits && g_run.load(); ++i)
            {
                if (!g_idents[i].load()) continue;
                if (g_units[i].engine) watchUnit(i);
                else if (nowSeconds() >= g_units[i].retryAt) startUnit(i);
            }
            snprintf(g_error, sizeof g_error, "%s", units().count() ? "" : "no device found (USB CONFIG = Overbridge?)");
        }
        if (second) writeStatus();
        usleep(100000);
    }
    for (int i = 0; i < kMaxUnits; ++i) removeUnit(i);
    newEpoch();
    g_state.store(kStopped);
    writeStatus();
}

} // namespace

InstanceStats* acquire()
{
    std::lock_guard<std::mutex> lock(g_life);
    InstanceStats* slot = takeSlot();
    if (g_refs++ == 0)
    {
        g_run.store(true);
        g_manager = std::thread(managerMain);
    }
    return slot;
}

void release(InstanceStats* slot)
{
    std::lock_guard<std::mutex> lock(g_life);
    freeSlot(slot);
    if (--g_refs == 0)
    {
        g_run.store(false);
        if (g_manager.joinable()) g_manager.join();
    }
}

State bridgeState() { return (State) g_state.load(std::memory_order_relaxed); }
State state(int u) { return isPlace(u) ? (State) g_units[u].state.load(std::memory_order_relaxed) : kSearching; }
bool refused(int u) { return isPlace(u) && g_units[u].refused.load(std::memory_order_relaxed); }
uint32_t usbAddress(int u) { return isPlace(u) ? g_units[u].usb.load(std::memory_order_acquire) : 0; }
const float* ring(int u) { return isPlace(u) ? g_units[u].ring.load(std::memory_order_acquire) : nullptr; }
uint64_t written(int u) { return isPlace(u) ? g_units[u].written.load(std::memory_order_acquire) : 0; }

bool model(int u, Model& out)
{
    if (!isPlace(u)) return false;
    const Unit& unit = g_units[u];
    for (int tries = 0; tries < 4; ++tries)
    {
        uint32_t s0 = unit.seq.load(std::memory_order_acquire);
        if (s0 & 1) continue;
        out.time = unit.mTime.load(std::memory_order_relaxed);
        out.frames = unit.mFrames.load(std::memory_order_relaxed);
        out.rate = unit.mRate.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (unit.seq.load(std::memory_order_relaxed) == s0) return out.rate > 0;
    }
    return false;
}

} // namespace dtb

#endif // __linux__
