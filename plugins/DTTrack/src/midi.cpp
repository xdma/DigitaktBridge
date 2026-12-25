// midi.cpp - see midi.h. Licence: GPL-3.0-or-later.
#include "midi.h"

#include "bridge.h"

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
            closeAll();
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
            p.target.store(-1, std::memory_order_relaxed);
            p.in.clear();   // (its consumer, the new instance's audio thread, has not started)
            return &p;
        }
    }
    return nullptr;
}

void Worker::releasePort(Port* p)
{
    if (!p) return;
    p->target.store(-1, std::memory_order_relaxed);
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
        writeStatus();
    }
    if (!api_.ok)
    {
        OutEvent e;
        for (Port& p : ports_) while (p.out.pop(e)) {}   // nowhere to send: drop
        return;
    }
    if (units_)
        for (int u = 0; u < kMaxUnits; ++u)
        {
            const UnitInfo info = units_(u);
            setUnit(u, info.device, info.usb);
        }
    for (Connection& c : connections_) c.step(api_, now);
    drainOut();
    for (int u = 0; u < kMaxUnits; ++u)
    {
        Connection& c = connections_[u];
        if (!c.connected()) continue;
        c.read(api_, now, [&](int ch, int cc, int v) {
            for (Port& port : ports_)
                if (port.used.load(std::memory_order_acquire) && port.target.load(std::memory_order_relaxed) == Port::targetOf(u, ch))
                    port.in.push(InCC{(uint8_t) cc, (uint8_t) v});
        });
        c.samples(api_, now);
    }
}

void Worker::setUnit(int u, Device d, uint32_t usb)
{
    Connection& c = connections_[u];
    if (audioOnly(d) || !usb) d = kNoDevice;
    if (d == kNoDevice) usb = 0;
    if (c.device == d && c.usb == usb) return;
    drainOut();   // what is queued still goes to the old one
    c.close(api_, clock_.nowMs() - Connection::kRetryMs);   // (connect at once)
    c.device = d;
    c.usb = usb;
}

void Worker::closeAll()
{
    for (Connection& c : connections_) c.close(api_, clock_.nowMs());
}

void Worker::drainOut()
{
    OutEvent e;
    for (Port& p : ports_)
        while (p.out.pop(e))
            if (e.unit < kMaxUnits) connections_[e.unit].send(api_, e);
}

bool Worker::sampleName(int u, int t, char* out, int cap, uint32_t* serial) const
{
    if (isPlace(u)) return connections_[u].sampleName(t, out, cap, serial);
    if (serial) *serial = 0;
    return false;
}

// Plain text for SSH: tail /tmp/dttrack-midi.txt while testing on the MPC.
void Worker::writeStatus()
{
    char tmp[128];
    std::snprintf(tmp, sizeof tmp, "%s.tmp", statusPath_);
    FILE* f = std::fopen(tmp, "w");
    if (!f) return;
    static const char* kStates[] = {"no-alsa", "searching", "connected"};
    if (!api_.ok) std::fprintf(f, "state no-alsa\n");
    for (int u = 0; u < kMaxUnits; ++u)
    {
        const Connection& c = connections_[u];
        if (c.device == kNoDevice) continue;
        std::fprintf(f, "unit %d device %s usb %u:%u\nunit %d state %s client %d\n"
                        "unit %d sent %u send_errors %u received %u sysex_timeouts %u\n",
                     u, deviceName(c.device), c.usb >> 8, c.usb & 0xffu, u, kStates[c.state.load()], c.client(),
                     u, c.sent.load(), c.sendErrors.load(), c.received.load(), c.sysexTimeouts.load());
        for (int t = 0; t < sysex::kMaxTracks; ++t)
        {
            char name[kNameMax];
            if (c.sampleName(t, name, sizeof name)) std::fprintf(f, "unit %d track %d sample %s\n", u, t + 1, name);
        }
    }
    for (int i = 0; i < kMaxPorts; ++i)
        if (ports_[i].used.load())
        {
            const int t = ports_[i].target.load();
            std::fprintf(f, "port %d unit %d channel %d dropped %u\n", i, t < 0 ? -1 : t >> 8, t < 0 ? -1 : t & 0xff, ports_[i].dropped.load());
        }
    std::fclose(f);
    std::rename(tmp, statusPath_);
}

// ---- one device's connection ----

void Connection::step(alsa::SeqApi& api, double now)
{
    if (device == kNoDevice)
    {
        state.store(kSearching, std::memory_order_relaxed);
        return;
    }
    if (target_ < 0)
    {
        if (now >= nextTry_) connect(api, now);
    }
    else if (now >= nextCheck_)
    {
        // The device unplugged (or re-enumerated) takes the connection with it, and
        // sends still succeed: look at the client list.
        nextCheck_ = now + kRetryMs;
        if (api.clientOnUsb((int) (usb >> 8), (int) (usb & 0xffu)) != target_) close(api, now);
    }
}

void Connection::connect(alsa::SeqApi& api, double now)
{
    nextTry_ = now + kRetryMs;
    state.store(kSearching, std::memory_order_relaxed);
    const int id = api.clientOnUsb((int) (usb >> 8), (int) (usb & 0xffu));
    if (id < 0) return;
    if (!h_)
    {
        void* h = nullptr;
        if (api.open(&h, "default", alsa::kSeqOpenDuplex, 0) < 0 || !h) return;
        h_ = h;
        api.setName(h_, "DT Track");
        const bool nonblocking = api.nonblock(h_, 1) >= 0;
        const unsigned type = alsa::kSeqTypeMidiGeneric | alsa::kSeqTypeApplication;
        outPort_ = api.createPort(h_, "DT Track out", alsa::kSeqCapRead, type);
        inPort_ = api.createPort(h_, "DT Track in", alsa::kSeqCapWrite, type);
        if (!nonblocking || outPort_ < 0 || inPort_ < 0)
        {
            close(api, now);
            return;
        }
    }
    if (api.connectTo(h_, outPort_, id, kTargetPort) < 0)
    {
        close(api, now);
        return;
    }
    api.connectFrom(h_, inPort_, id, kTargetPort);
    target_ = id;
    nextCheck_ = now + kRetryMs;
    sx_ = Sx::Idle;
    nextRam_ = now;   // sample names at once
    triesLeft_ = kSampleTries;
    for (auto& k : known_) k = sysex::TrackSample{};
    state.store(kConnected, std::memory_order_relaxed);
}

void Connection::close(alsa::SeqApi& api, double now)
{
    if (h_) api.close(h_);
    h_ = nullptr;
    outPort_ = inPort_ = -1;
    target_ = -1;
    nextTry_ = now + kRetryMs;
    sx_ = Sx::Idle;
    for (int t = 0; t < sysex::kMaxTracks; ++t) setName(t, "");
    if (api.ok) state.store(kSearching, std::memory_order_relaxed);
}

void Connection::send(alsa::SeqApi& api, const OutEvent& e)
{
    if (target_ < 0) return;   // not connected: dropped
    alsa::SeqEvent ev;
    if (e.kind == kCC) alsa::ccEvent(ev, outPort_, e.channel, e.a, e.b);
    else alsa::noteEvent(ev, outPort_, e.kind == kNoteOn, e.channel, e.a, e.b);
    const int r = api.outputDirect(h_, &ev);
    if (r >= 0) sent.store(sent.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    else sendErrors.store(sendErrors.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
}

template <class Fn>
void Connection::read(alsa::SeqApi& api, double now, Fn&& onCC)
{
    for (int n = 0; n < kMaxInput && h_; ++n)
    {
        void* p = nullptr;
        if (api.input(h_, &p) < 0 || !p) return;
        alsa::SeqEvent ev;
        std::memcpy(&ev, p, sizeof ev);
        received.store(received.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        if (ev.type == alsa::kSeqEvController)
        {
            const int ch = ev.data.raw8[0], cc = (int) ev.data.raw32[1], v = (int) ev.data.raw32[2];
            if (cc >= 0 && cc <= 127 && v >= 0 && v <= 127) onCC(ch, cc, v);
        }
        else if (ev.type == alsa::kSeqEvSysex && (ev.flags & alsa::kSeqLengthMask) == alsa::kSeqLengthVariable &&
                 ev.data.ext.ptr)
        {
            assembler_.feed(static_cast<const uint8_t*>(ev.data.ext.ptr), ev.data.ext.len,
                            [&](const uint8_t* m, size_t len) { onSysex(api, m, len, now); });
        }
    }
}

// ---- sample names ----

bool Connection::sendSysex(alsa::SeqApi& api, const uint8_t* msg, size_t len)
{
    alsa::SeqEvent ev;
    alsa::sysexEvent(ev, outPort_, msg, (unsigned) len);
    return api.outputDirect(h_, &ev) >= 0;
}

void Connection::samples(alsa::SeqApi& api, double now)
{
    if (!hasSampleNames(device)) return;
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
    if (!sendSysex(api, frame, sysex::ramRead(waitSeq_, frame)))
    {
        retryLater(now);
        return;
    }
    sx_ = Sx::WaitRam;
    deadline_ = now + kReplyTimeoutMs;
}

void Connection::onSysex(alsa::SeqApi& api, const uint8_t* msg, size_t len, double now)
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
            if (!sendSysex(api, frame, sysex::pathByHash(waitSeq_, known_[i].hash, known_[i].size, frame))) break;
            sx_ = Sx::WaitPath;
            deadline_ = now + kReplyTimeoutMs;
            return;
        }
    sx_ = Sx::Idle;
    nextRam_ = kNever;   // until the next request or connect
}

// A read failed: again after kRetryMs, at most kSampleTries times, then wait for a request.
void Connection::retryLater(double now)
{
    nextRam_ = --triesLeft_ > 0 ? now + kRetryMs : kNever;
}

void Connection::setName(int t, const char* name)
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

bool Connection::sampleName(int t, char* out, int cap, uint32_t* serial) const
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
    const Worker::UnitSource units = [](int u) { return Worker::UnitInfo{identDevice(dtb::units().ident[u]), usbAddress(u)}; };
#if defined(__linux__)
    static Worker w(systemClock(), units, "/tmp/dttrack-midi.txt");
#else
    static Worker w(systemClock(), units, nullptr);
#endif
    return w;
}

State state(int u) { return worker().state(u); }
bool sampleName(int u, int track, char* out, int cap, uint32_t* serial) { return worker().sampleName(u, track, out, cap, serial); }
void requestSamples(int u) { worker().requestSamples(u); }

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
