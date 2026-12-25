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

Timeline& timeline()
{
    static Timeline t;
    return t;
}

double nowSeconds()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

} // namespace dtb

#if !defined(__linux__)

// Desktop builds (host simulator): no Overbridge, the plugin outputs silence.
namespace dtb {
namespace { float g_silence[kRingFrames * kChannels]; InstanceStats g_slot; std::atomic<State> g_testState{kStopped}; std::atomic<Device> g_testDevice{kDigitakt2}; }
InstanceStats* acquire() { return &g_slot; }
void release(InstanceStats*) {}
void testSetState(State s) { g_testState.store(s); }
void testSetDevice(Device d) { g_testDevice.store(d); }
Device device() { return g_testDevice.load(); }
Device liveDevice() { return g_testDevice.load(); }
State state() { return g_testState.load(); }
const float* ring() { return g_silence; }
uint64_t written() { return 0; }
bool model(Model&) { return false; }
double sharedTarget(double own) { return own; }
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
#include "usb_dl.h"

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

constexpr int kMaxSlots = 32;
constexpr int kEnginePriority = 14;          // engine thread runs at +1 = 15: below the MPC audio
                                             // threads (RR 20), above its MIDI threads (RR 10)
const char* kStatusPath = DTB_STATUS_PATH;   // per plugin, from plugin_id.h

std::mutex g_life;             // UI-thread lifetime only
int g_refs = 0;
std::thread g_manager;
std::atomic<bool> g_run{false};

float* g_ring = nullptr;       // allocated once, never freed (readers may still look at it)
std::atomic<uint64_t> g_written{0};
std::atomic<int> g_state{kStopped};
std::atomic<int> g_device{kNoDevice};   // the Digitakt last found
std::atomic<int> g_live{kNoDevice};     // the Digitakt found now: cleared while searching
int g_outputs = kChannels;              // the running engine's channels per frame (set before it starts)
InstanceStats g_slots[kMaxSlots];
char g_error[256] = "";

// Write-position model, published with a sequence lock (writer never waits).
std::atomic<uint32_t> g_seq{0};
std::atomic<double> g_mTime{0}, g_mFrames{0}, g_mRate{0};

// DLL state, writer thread only.
struct Dll
{
    bool init = false;
    double t = 0, frames = 0, rate = 0, b = 0, c = 0, period = 0;
} g_dll;

void publishModel(double t, double frames, double rate)
{
    g_seq.fetch_add(1, std::memory_order_acq_rel);   // odd: writing
    g_mTime.store(t, std::memory_order_relaxed);
    g_mFrames.store(frames, std::memory_order_relaxed);
    g_mRate.store(rate, std::memory_order_relaxed);
    g_seq.fetch_add(1, std::memory_order_release);   // even: done
}

void resetModel()
{
    g_dll = Dll();
    publishModel(0, 0, 0);
}

// Called by the engine's USB thread for every delivery.
size_t writeSpace(void*) { return (size_t) 1 << 30; }
size_t readSpace(void*) { return 0; }

size_t writeFrames(void*, const char* buf, size_t size)
{
    const int outputs = g_outputs;
    const size_t frames = size / (outputs * sizeof(float));
    const float* src = (const float*) buf;
    uint64_t w = g_written.load(std::memory_order_relaxed);
    if (outputs == kChannels)
    {
        size_t done = 0;
        while (done < frames)
        {
            size_t pos = (size_t) (w % kRingFrames);
            size_t n = frames - done;
            if (n > (size_t) kRingFrames - pos) n = kRingFrames - pos;
            memcpy(g_ring + pos * kChannels, src + done * kChannels, n * kChannels * sizeof(float));
            done += n;
            w += n;
        }
    }
    else   // a Digitakt (1) or a Rytm MKII (the same 12 channels): into the Digitakt II's layout, frame by frame (device.h)
        for (size_t i = 0; i < frames; ++i, ++w)
            dt1::toCanonical(src + i * outputs, g_ring + (size_t) (w % kRingFrames) * kChannels);
    g_written.store(w, std::memory_order_release);

    // Delay-locked loop on (time, frames written). Bandwidth ~0.5 Hz.
    const double t = nowSeconds();
    Dll& d = g_dll;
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
    publishModel(d.t, d.frames, d.rate);
    g_state.store(kStreaming, std::memory_order_relaxed);
    return size;
}

bool sleepWhileRunning(double seconds)
{
    for (int i = 0; i < (int) (seconds * 20) && g_run.load(); ++i) usleep(50000);
    return g_run.load();
}

// For each instance, the pairs the other live instances play (its status line warns about doubles).
// Live: it processed since the last walk (a muted or stopped track's instance does not count).
void publishOthers()
{
    static uint32_t lastBlocks[kMaxSlots];
    uint32_t live[kMaxSlots];
    for (int i = 0; i < kMaxSlots; ++i)
    {
        InstanceStats& s = g_slots[i];
        const uint32_t b = s.blocks.load(std::memory_order_relaxed);
        live[i] = s.used.load() && b != lastBlocks[i] ? s.sourceMask.load(std::memory_order_relaxed) : 0;
        lastBlocks[i] = b;
    }
    for (int i = 0; i < kMaxSlots; ++i)
    {
        uint32_t others = 0;
        for (int j = 0; j < kMaxSlots; ++j)
            if (j != i) others |= live[j];
        g_slots[i].othersMask.store(others, std::memory_order_relaxed);
    }
}

void writeStatus(double& lastT, uint64_t& lastW)
{
    publishOthers();
    const double t = nowSeconds();
    const uint64_t w = g_written.load(std::memory_order_acquire);
    const double measured = (lastT > 0 && t > lastT) ? (double) (w - lastW) / (t - lastT) : 0;
    lastT = t;
    lastW = w;
    Model m;
    model(m);

    char tmp[64];
    snprintf(tmp, sizeof tmp, "%s.tmp", kStatusPath);
    FILE* f = fopen(tmp, "w");
    if (!f) return;
    static const char* kStates[] = {"stopped", "searching", "starting", "streaming", "error"};
    fprintf(f, "state %s\ndevice %s\nerror %s\nwritten %llu\nrate_measured %.1f\nrate_model %.3f\n",
            kStates[g_state.load()], g_device.load() == kNoDevice ? "none" : deviceName(device()), g_error, (unsigned long long) w, measured, m.rate);
    for (int i = 0; i < kMaxSlots; ++i)
    {
        InstanceStats& s = g_slots[i];
        if (!s.used.load()) continue;
        fprintf(f, "inst %d sources 0x%06x lag %.1f target %.1f ratio %.6f resyncs %u underruns %u blocks %u "
                   "block_frames %d samplePos %.0f host_nanos %.0f host_flags 0x%x call_time %.6f\n",
                i, (unsigned) s.sourceMask.load(), s.lagFrames.load(), s.targetFrames.load(), s.ratio.load(),
                s.resyncs.load(), s.underruns.load(), s.blocks.load(), s.blockFrames.load(), s.samplePos.load(),
                s.hostNanos.load(), s.hostFlags.load(), s.callTime.load());
    }
    fclose(f);
    rename(tmp, kStatusPath);
}

// The devices DT Track plays (device.h).
struct Known { const ow_device_desc* desc; Device device; };
const Known kKnown[] = {{&DT2_DESC, kDigitakt2}, {&DT1_DESC, kDigitakt1}, {&DN2_DESC, kDigitone2}, {&AR2_DESC, kRytm2}};

// The first of them in Overbridge mode on USB.
bool findDevice(uint8_t& bus, uint8_t& address, const Known*& known)
{
    libusb_context* ctx = nullptr;
    if (libusb_init(&ctx)) return false;
    libusb_device** list = nullptr;
    ssize_t n = libusb_get_device_list(ctx, &list);
    bool found = false;
    for (ssize_t i = 0; i < n && !found; i++)
    {
        libusb_device_descriptor dd;
        if (libusb_get_device_descriptor(list[i], &dd)) continue;
        if (dd.idVendor != 0x1935) continue;
        for (const Known& k : kKnown)
        {
            if (dd.idProduct != k.desc->pid) continue;
            known = &k;
            bus = libusb_get_bus_number(list[i]);
            address = libusb_get_device_address(list[i]);
            found = true;
        }
    }
    if (n >= 0) libusb_free_device_list(list, 1);
    libusb_exit(ctx);
    return found;
}

void managerMain()
{
    pthread_setname_np(pthread_self(), "DTTrack mgr");
    double lastT = 0;
    uint64_t lastW = 0;

    if (!usb_dl_load(g_error, sizeof g_error))
    {
        g_state.store(kError);
        while (g_run.load())
        {
            writeStatus(lastT, lastW);
            sleepWhileRunning(1.0);
        }
        return;
    }

    while (g_run.load())
    {
        g_state.store(kSearching);
        uint8_t bus = 0, address = 0;
        const Known* known = nullptr;
        if (!findDevice(bus, address, known))
        {
            g_live.store(kNoDevice);
            snprintf(g_error, sizeof g_error, "Digitakt / Digitone II / Rytm MKII not found (USB CONFIG = Overbridge?)");
            writeStatus(lastT, lastW);
            sleepWhileRunning(1.0);
            continue;
        }

        const ow_device_desc* desc = known->desc;
        g_device.store(known->device);
#ifdef DTTRACK_TEST_AUDIO_ONLY
        // Test builds only (build.py --define DTTRACK_TEST_AUDIO_ONLY=1): any Digitakt plays as a
        // Digitone II (its own frames, its own layout), to see the audio-only screen and the no-MIDI
        // path on the MPC without one.
        g_device.store(kDigitone2);
#endif
#ifdef DTTRACK_TEST_RYTM
        // Test builds only (--define DTTRACK_TEST_RYTM=1): any Digitakt plays as an Analog Rytm MKII, to see
        // its screen, notes and CC numbers on the MPC without one (midi.cpp keeps the Digitakt's port).
        g_device.store(kRytm2);
#endif
        g_live.store(g_device.load());
        g_outputs = (int) desc->outputs;   // (the engine thread starts after this)
        g_state.store(kStarting);
        ow_device* dev = (ow_device*) calloc(1, sizeof(ow_device));   // the engine frees it
        dev->desc = *desc;
        dev->vid = 0x1935;
        dev->pid = desc->pid;
        dev->bus = bus;
        dev->address = address;

        ow_engine* engine = nullptr;
        ow_err_t err = ow_engine_init_from_device(&engine, dev, kBlocksPerTransfer, OW_DEFAULT_XFR_TIMEOUT);
        if (err)
        {
            snprintf(g_error, sizeof g_error, "engine init: %s", ow_get_err_str(err));
            g_state.store(kError);
            writeStatus(lastT, lastW);
            sleepWhileRunning(2.0);
            continue;
        }

        static ow_context ctx;   // the engine keeps a pointer to it
        memset(&ctx, 0, sizeof ctx);
        ctx.write_space = writeSpace;
        ctx.write = writeFrames;
        ctx.read_space = readSpace;
        ctx.o2h_audio = g_ring;
        ctx.options = OW_ENGINE_OPTION_O2H_AUDIO;
        ctx.set_rt_priority = ow_set_thread_rt_priority;
        ctx.priority = kEnginePriority;

        resetModel();
        err = ow_engine_start(engine, &ctx);
        if (err)
        {
            snprintf(g_error, sizeof g_error, "engine start: %s", ow_get_err_str(err));
            g_state.store(kError);
            ow_engine_destroy(engine);
            writeStatus(lastT, lastW);
            sleepWhileRunning(2.0);
            continue;
        }
        g_error[0] = 0;

        int ticks = 0;
        while (g_run.load() && ow_engine_get_status(engine) > OW_ENGINE_STATUS_STOP)
        {
            usleep(100000);
            if (++ticks % 10 == 0) writeStatus(lastT, lastW);
        }
        if (g_run.load())
            snprintf(g_error, sizeof g_error, "stream stopped (status %d), reconnecting",
                     (int) ow_engine_get_status(engine));
        g_live.store(kNoDevice);   // (the unit may be gone or swapped: found again before CCs go out)
        ow_engine_stop(engine);
        ow_engine_wait(engine);
        ow_engine_destroy(engine);
        resetModel();
        g_state.store(kSearching);
        writeStatus(lastT, lastW);
        sleepWhileRunning(1.0);
    }
    g_state.store(kStopped);
    writeStatus(lastT, lastW);
}

} // namespace

InstanceStats* acquire()
{
    std::lock_guard<std::mutex> lock(g_life);
    if (!g_ring) g_ring = new float[(size_t) kRingFrames * kChannels]();
    InstanceStats* slot = nullptr;
    for (InstanceStats& s : g_slots)
    {
        if (!s.used.load())
        {
            s.targetFrames = 0;   // (sharedTarget() must not see the last owner's latency)
            s.lagFrames = 0;
            s.ratio = 0;
            s.used.store(1);
            s.resyncs = 0;
            s.underruns = 0;
            s.blocks = 0;
            slot = &s;
            break;
        }
    }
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
    if (slot)
    {
        slot->sourceMask.store(0);
        slot->othersMask.store(0);
        slot->used.store(0);
    }
    if (--g_refs == 0)
    {
        g_run.store(false);
        if (g_manager.joinable()) g_manager.join();
    }
}

State state() { return (State) g_state.load(std::memory_order_relaxed); }
Device device() { return (Device) g_device.load(std::memory_order_relaxed); }
Device liveDevice() { return (Device) g_live.load(std::memory_order_relaxed); }
const float* ring() { return g_ring; }
uint64_t written() { return g_written.load(std::memory_order_acquire); }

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

bool model(Model& out)
{
    for (int tries = 0; tries < 4; ++tries)
    {
        uint32_t s0 = g_seq.load(std::memory_order_acquire);
        if (s0 & 1) continue;
        out.time = g_mTime.load(std::memory_order_relaxed);
        out.frames = g_mFrames.load(std::memory_order_relaxed);
        out.rate = g_mRate.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (g_seq.load(std::memory_order_relaxed) == s0) return out.rate > 0;
    }
    return false;
}

} // namespace dtb

#endif // __linux__
