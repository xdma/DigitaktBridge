// midi.cpp - see midi.h. Licence: GPL-3.0-or-later.
#include "midi.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <system_error>

#if defined(__APPLE__) || defined(__linux__)
#include <pthread.h>
#endif

namespace dtb::midi {

namespace {

// Matched inside the ALSA client name: "Elektron Digitakt" (DT1), "Elektron Digitakt II". The Rytm's name was
// never seen; "Rytm" is in every product name it has.
const char* targetFor(int device)
{
#ifndef DTTRACK_TEST_RYTM   // (a test build's "Rytm" is a Digitakt, bridge.cpp)
    if (device == kRytm2) return "Rytm";
#endif
    (void) device;
    return "Digitakt";
}
constexpr int kTargetPort = 0;
constexpr int kMaxInput = 256;              // input events per poll at most

struct SystemClock : Clock
{
    double nowMs() override
    {
        using namespace std::chrono;
        return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
    }
    void sleepMs(int ms) override { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
};

void nameThread()
{
#if defined(__APPLE__)
    pthread_setname_np("DTTrack midi");
#elif defined(__linux__)
    pthread_setname_np(pthread_self(), "DTTrack midi");
#endif
}

} // namespace

Clock& systemClock()
{
    static SystemClock clock;
    return clock;
}

// ---- lifetime ----

void Worker::start()
{
    if (thread_.joinable()) return;
    quit_.store(false, std::memory_order_release);
    try
    {
        thread_ = std::thread([this] {
            nameThread();
            while (!quit_.load(std::memory_order_acquire))
            {
                pollOnce();
                clock_.sleepMs(api_.ok ? kPollMs : 100);
            }
            drainOut();   // the last instance's note-offs still go out
            closeSeq(clock_.nowMs());
        });
    }
    catch (const std::system_error&)
    {
        // no thread: DT Track plays audio without MIDI
    }
}

void Worker::stop()
{
    if (!thread_.joinable()) return;
    quit_.store(true, std::memory_order_release);
    thread_.join();
}

Port* Worker::acquirePort()
{
    for (Port& p : ports_)
    {
        int expected = 0;
        if (p.used.compare_exchange_strong(expected, 1))
        {
            p.channel.store(-1, std::memory_order_relaxed);
            p.in.clear();   // (its consumer, the new instance's audio thread, has not started)
            return &p;
        }
    }
    return nullptr;
}

void Worker::releasePort(Port* p)
{
    if (!p) return;
    p->channel.store(-1, std::memory_order_relaxed);
    p->used.store(0, std::memory_order_release);
}

// ---- the loop ----

void Worker::pollOnce()
{
    if (!loaded_)
    {
        api_ = alsa::loadAlsa();
        loaded_ = true;
    }
    const double now = clock_.nowMs();
    if (statusPath_ && now >= nextStatus_)
    {
        nextStatus_ = now + 1000;
        writeStatus(now);
    }
    if (!api_.ok)
    {
        state.store(kNoAlsa, std::memory_order_relaxed);
        OutEvent e;
        for (Port& p : ports_) while (p.out.pop(e)) {}   // nowhere to send: drop
        return;
    }
    const int dev = device.load(std::memory_order_relaxed);
    if (const char* want = targetFor(dev); !targetName_ || std::strcmp(want, targetName_) != 0)
    {
        if (target_ >= 0)   // another device now: what is queued still goes to the old one
        {
            drainOut();
            closeSeq(now);
        }
        targetName_ = want;
        nextTry_ = now;
    }
    if (target_ < 0)
    {
        if (now >= nextTry_) connect(now);
    }
    else if (now >= nextCheck_)
    {
        // The Digitakt unplugged (or re-enumerated) takes the connection with it, and
        // sends still succeed: look at the client list.
        nextCheck_ = now + kRetryMs;
        if (api_.findClient(targetName_) != target_) closeSeq(now);
    }
    drainOut();
    if (target_ >= 0)
    {
        readInput(now);
        if (hasSampleNames((Device) dev)) samples(now);
    }
}

void Worker::connect(double now)
{
    nextTry_ = now + kRetryMs;
    if (!h_)
    {
        void* h = nullptr;
        if (api_.open(&h, "default", alsa::kSeqOpenDuplex, 0) < 0 || !h) return;
        h_ = h;
        api_.setName(h_, "DT Track");
        const bool nonblocking = api_.nonblock(h_, 1) >= 0;
        const unsigned type = alsa::kSeqTypeMidiGeneric | alsa::kSeqTypeApplication;
        outPort_ = api_.createPort(h_, "DT Track out", alsa::kSeqCapRead, type);
        inPort_ = api_.createPort(h_, "DT Track in", alsa::kSeqCapWrite, type);
        if (!nonblocking || outPort_ < 0 || inPort_ < 0)
        {
            closeSeq(now);
            return;
        }
    }
    state.store(kSearching, std::memory_order_relaxed);
    const int id = api_.findClient(targetName_);
    if (id < 0) return;
    if (api_.connectTo(h_, outPort_, id, kTargetPort) < 0)
    {
        closeSeq(now);
        return;
    }
    api_.connectFrom(h_, inPort_, id, kTargetPort);
    target_ = id;
    nextCheck_ = now + kRetryMs;
    sx_ = Sx::Idle;
    nextRam_ = now;   // sample names at once
    triesLeft_ = kSampleTries;
    for (auto& k : known_) k = sysex::TrackSample{};
    state.store(kConnected, std::memory_order_relaxed);
}

void Worker::closeSeq(double now)
{
    if (h_) api_.close(h_);
    h_ = nullptr;
    outPort_ = inPort_ = -1;
    target_ = -1;
    nextTry_ = now + kRetryMs;
    sx_ = Sx::Idle;
    for (int t = 0; t < sysex::kMaxTracks; ++t) setName(t, "");
    if (api_.ok) state.store(kSearching, std::memory_order_relaxed);
}

void Worker::drainOut()
{
    OutEvent e;
    for (Port& p : ports_)
        while (p.out.pop(e))
        {
            if (target_ < 0) continue;   // not connected: dropped
            alsa::SeqEvent ev;
            if (e.kind == kCC) alsa::ccEvent(ev, outPort_, e.channel, e.a, e.b);
            else alsa::noteEvent(ev, outPort_, e.kind == kNoteOn, e.channel, e.a, e.b);
            const int r = api_.outputDirect(h_, &ev);
            if (r >= 0) sent.store(sent.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
            else sendErrors.store(sendErrors.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        }
}

void Worker::readInput(double now)
{
    for (int n = 0; n < kMaxInput && h_; ++n)
    {
        void* p = nullptr;
        if (api_.input(h_, &p) < 0 || !p) return;
        alsa::SeqEvent ev;
        std::memcpy(&ev, p, sizeof ev);
        received.store(received.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        if (ev.type == alsa::kSeqEvController)
        {
            const int ch = ev.data.raw8[0], cc = (int) ev.data.raw32[1], v = (int) ev.data.raw32[2];
            if (cc < 0 || cc > 127 || v < 0 || v > 127) continue;
            for (Port& port : ports_)
                if (port.used.load(std::memory_order_acquire) && port.channel.load(std::memory_order_relaxed) == ch)
                    port.in.push(InCC{(uint8_t) cc, (uint8_t) v});
        }
        else if (ev.type == alsa::kSeqEvSysex && (ev.flags & alsa::kSeqLengthMask) == alsa::kSeqLengthVariable &&
                 ev.data.ext.ptr)
        {
            assembler_.feed(static_cast<const uint8_t*>(ev.data.ext.ptr), ev.data.ext.len,
                            [&](const uint8_t* m, size_t len) { onSysex(m, len, now); });
        }
    }
}

// Plain text for SSH: tail /tmp/dttrack-midi.txt while testing on the MPC.
void Worker::writeStatus(double)
{
    char tmp[128];
    std::snprintf(tmp, sizeof tmp, "%s.tmp", statusPath_);
    FILE* f = std::fopen(tmp, "w");
    if (!f) return;
    static const char* kStates[] = {"no-alsa", "searching", "connected"};
    std::fprintf(f, "state %s\nclient %d\nsent %u\nsend_errors %u\nreceived %u\nsysex_timeouts %u\n",
                 kStates[state.load()], target_, sent.load(), sendErrors.load(), received.load(), sysexTimeouts.load());
    for (int i = 0; i < kMaxPorts; ++i)
        if (ports_[i].used.load())
            std::fprintf(f, "port %d channel %d dropped %u\n", i, ports_[i].channel.load(), ports_[i].dropped.load());
    for (int t = 0; t < sysex::kMaxTracks; ++t)
    {
        char name[kNameMax];
        if (sampleName(t, name, sizeof name)) std::fprintf(f, "track %d sample %s\n", t + 1, name);
    }
    std::fclose(f);
    std::rename(tmp, statusPath_);
}

// ---- sample names ----

bool Worker::sendSysex(const uint8_t* msg, size_t len)
{
    alsa::SeqEvent ev;
    alsa::sysexEvent(ev, outPort_, msg, (unsigned) len);
    return api_.outputDirect(h_, &ev) >= 0;
}

void Worker::samples(double now)
{
    if (sx_ != Sx::Idle && now > deadline_)
    {
        sysexTimeouts.store(sysexTimeouts.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        sx_ = Sx::Idle;
        retryLater(now);
    }
    if (sx_ != Sx::Idle) return;
    if (wantSamples.exchange(false, std::memory_order_acq_rel))
    {
        triesLeft_ = kSampleTries;
        if (nextRam_ > now + 200) nextRam_ = now + 200;   // requests close together: one read
    }
    if (now < nextRam_) return;
    uint8_t frame[32];
    waitSeq_ = seq_++;
    if (!sendSysex(frame, sysex::ramRead(waitSeq_, frame)))
    {
        retryLater(now);
        return;
    }
    sx_ = Sx::WaitRam;
    deadline_ = now + kReplyTimeoutMs;
}

void Worker::onSysex(const uint8_t* msg, size_t len, double now)
{
    sysex::Reply r;
    if (sx_ == Sx::Idle || !sysex::unframe(msg, len, replyBuf_, r) || r.seq != waitSeq_) return;

    if (sx_ == Sx::WaitRam && r.opcode == sysex::kRamRead)
    {
        sysex::TrackSample t[sysex::kMaxTracks];
        int count = 0;
        if (!sysex::parseRam(r, t, count))
        {
            sx_ = Sx::Idle;
            retryLater(now);
            return;
        }
        for (int i = 0; i < sysex::kMaxTracks; ++i)
        {
            const sysex::TrackSample s = i < count ? t[i] : sysex::TrackSample{};
            const bool changed = s.slot != known_[i].slot || s.hash != known_[i].hash || s.size != known_[i].size;
            known_[i] = s;
            needPath_[i] = s.slot != 0 && (changed || !sampleName(i, nullptr, 0));
            if (s.slot == 0) setName(i, "");
        }
        waitTrack_ = -1;
    }
    else if (sx_ == Sx::WaitPath && r.opcode == sysex::kPathByHash && waitTrack_ >= 0)
    {
        char name[kNameMax];
        if (sysex::parseSampleName(r, name, sizeof name)) setName(waitTrack_, name);
        needPath_[waitTrack_] = false;
    }
    else
        return;

    // The next track whose path we still need, or done until the next round.
    for (int i = waitTrack_ + 1; i < sysex::kMaxTracks; ++i)
        if (needPath_[i])
        {
            uint8_t frame[32];
            waitSeq_ = seq_++;
            waitTrack_ = i;
            if (!sendSysex(frame, sysex::pathByHash(waitSeq_, known_[i].hash, known_[i].size, frame))) break;
            sx_ = Sx::WaitPath;
            deadline_ = now + kReplyTimeoutMs;
            return;
        }
    sx_ = Sx::Idle;
    nextRam_ = kNever;   // until the next request or connect
}

// A read failed: again after kRetryMs, at most kSampleTries times, then wait for a request.
void Worker::retryLater(double now)
{
    nextRam_ = --triesLeft_ > 0 ? now + kRetryMs : kNever;
}

void Worker::setName(int t, const char* name)
{
    Name& n = names_[t];
    uint32_t w[kNameMax / 4] = {};
    std::strncpy(reinterpret_cast<char*>(w), name, kNameMax - 1);
    bool same = true;
    for (int i = 0; i < kNameMax / 4; ++i) same &= n.words[i].load(std::memory_order_relaxed) == w[i];
    if (same) return;
    const uint32_t s = n.seq.load(std::memory_order_relaxed);
    n.seq.store(s + 1, std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_release);
    for (int i = 0; i < kNameMax / 4; ++i) n.words[i].store(w[i], std::memory_order_relaxed);
    n.serial.store(n.serial.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    n.seq.store(s + 2, std::memory_order_release);
}

bool Worker::sampleName(int t, char* out, int cap, uint32_t* serial) const
{
    if (t < 0 || t >= sysex::kMaxTracks) return false;
    const Name& n = names_[t];
    uint32_t w[kNameMax / 4];
    uint32_t ser = 0;
    for (int tries = 0; tries < 8; ++tries)
    {
        const uint32_t s0 = n.seq.load(std::memory_order_acquire);
        if (s0 & 1u) continue;
        for (int i = 0; i < kNameMax / 4; ++i) w[i] = n.words[i].load(std::memory_order_relaxed);
        ser = n.serial.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (n.seq.load(std::memory_order_relaxed) == s0) break;
    }
    const char* c = reinterpret_cast<const char*>(w);
    if (serial) *serial = ser;
    if (out && cap > 0)
    {
        int i = 0;
        for (; i < cap - 1 && i < kNameMax - 1 && c[i]; ++i) out[i] = c[i];
        out[i] = 0;
    }
    return c[0] != 0;
}

// ---- the process-wide worker ----

namespace {
std::mutex g_life;
int g_refs = 0;
} // namespace

Worker& worker()
{
#if defined(__linux__)
    static Worker w(systemClock(), "/tmp/dttrack-midi.txt");
#else
    static Worker w(systemClock(), nullptr);
#endif
    return w;
}

State state() { return (State) worker().state.load(std::memory_order_relaxed); }
bool sampleName(int track, char* out, int cap, uint32_t* serial) { return worker().sampleName(track, out, cap, serial); }
void setDevice(Device d) { worker().device.store(d, std::memory_order_relaxed); }
void requestSamples() { worker().wantSamples.store(true, std::memory_order_release); }

Port* acquire()
{
    std::lock_guard<std::mutex> lock(g_life);
    Port* p = worker().acquirePort();
    if (g_refs++ == 0) worker().start();
    return p;
}

void release(Port* p)
{
    std::lock_guard<std::mutex> lock(g_life);
    worker().releasePort(p);
    if (--g_refs == 0) worker().stop();
}

} // namespace dtb::midi
