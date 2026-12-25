// midi.h - DT Track's MIDI connections, one per device plugged in, shared by every instance.
//
// The MPC discards MIDI a plugin sends to the host, so DT Track opens its own ALSA
// sequencer clients ("DT Track") and connects each straight to one device's USB MIDI
// port (alsa_dl.h). The port is found by the USB address the bridge plays that device at, so audio and MIDI
// are always the same unit's, two of one model too. One worker thread per process owns the clients:
//   - each instance pushes notes and CCs from its audio thread into its own lock-free
//     ring (Port::send*), marked with its device; the worker sends them there;
//   - CCs a device sends (its encoders) are routed to the instances on that device whose channel
//     matches, into a second ring per instance (Port::popInbound);
//   - the worker reads the tracks' sample names (16, or 8 on a first Digitakt) over SysEx (elektron_sysex.h) on
//     connect and on request (the Read button), into a table per device any thread may
//     read. Never periodically: each read (~11 KB, ~260 ms) makes the Digitakt's LEDs lag
//     behind its sound for a moment (feasibility.md, step 6).
// An audio-only device gets no connection, one without sample names no SysEx (device.h).
// Ports are owner-only (no SUBS_*), so the MPC app cannot subscribe to them: nothing
// DT Track sends echoes into the MPC's own tracks.
#pragma once

#include "alsa_dl.h"
#include "device.h"
#include "elektron_sysex.h"
#include "units.h"

#include <atomic>
#include <cstdint>
#include <thread>

namespace dtb::midi {

// Single-producer single-consumer ring of small items.
template <class T, int N>
class Ring
{
    static_assert((N & (N - 1)) == 0, "power of two");
public:
    bool push(const T& v)
    {
        const uint32_t w = w_.load(std::memory_order_relaxed);
        if (w - r_.load(std::memory_order_acquire) >= (uint32_t) N) return false;
        items_[w & (N - 1)] = v;
        w_.store(w + 1, std::memory_order_release);
        return true;
    }
    bool pop(T& v)
    {
        const uint32_t r = r_.load(std::memory_order_relaxed);
        if (r == w_.load(std::memory_order_acquire)) return false;
        v = items_[r & (N - 1)];
        r_.store(r + 1, std::memory_order_release);
        return true;
    }
    void clear() { r_.store(w_.load(std::memory_order_acquire), std::memory_order_release); }
private:
    T items_[N];
    std::atomic<uint32_t> w_{0}, r_{0};
};

struct OutEvent
{
    uint8_t kind;      // kNoteOn, kNoteOff, kCC
    uint8_t channel;   // 0..15
    uint8_t a, b;      // note/velocity or cc/value
    uint8_t unit = 0;  // the device it is for (its place, bridge.h)
};
enum : uint8_t { kNoteOn = 1, kNoteOff = 2, kCC = 3 };

struct InCC
{
    uint8_t cc, value;
};

constexpr int kMaxPorts = 64;
constexpr int kNameMax = 32;   // incl. NUL (31 bytes fit one screen line)

// One instance's end of the connection. Audio-thread methods never block or allocate.
class Port
{
public:
    // Audio thread: queue a note / CC for the Digitakt. False: the ring was full (dropped).
    bool noteOn(int ch, int note, int vel) { return push(kNoteOn, ch, note, vel); }
    bool noteOff(int ch, int note) { return push(kNoteOff, ch, note, 0); }
    bool cc(int ch, int cc, int value) { return push(kCC, ch, cc, value); }

    // Audio thread: the device (place, or -1) and channel (0..15, or -1 for none) this instance plays.
    // Notes and CCs from here on go to that device (nothing is queued without one); CCs it sends on that
    // channel go into this port's inbound ring.
    void setTarget(int unit, int ch)
    {
        unit_ = unit;
        target.store(unit < 0 || ch < 0 ? -1 : targetOf(unit, ch), std::memory_order_relaxed);
    }
    static constexpr int targetOf(int unit, int ch) { return unit << 8 | ch; }
    bool popInbound(InCC& out) { return in.pop(out); }

    std::atomic<int> used{0};
    std::atomic<int> target{-1};   // targetOf(), one word so the worker never sees half a change
    std::atomic<uint32_t> dropped{0};
    Ring<OutEvent, 1024> out;
    Ring<InCC, 512> in;

private:
    bool push(uint8_t kind, int ch, int a, int b)
    {
        if (ch < 0 || ch > 15 || unit_ < 0) return false;
        const OutEvent e{kind, (uint8_t) ch, (uint8_t) (a & 0x7F), (uint8_t) (b & 0x7F), (uint8_t) unit_};
        if (out.push(e)) return true;
        dropped.store(dropped.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        return false;
    }
    int unit_ = -1;   // (the audio thread's)
};

// Monotonic time and sleeping, replaceable in tests.
struct Clock
{
    virtual ~Clock() = default;
    virtual double nowMs() = 0;
    virtual void sleepMs(int ms) = 0;
};
Clock& systemClock();

enum State : int { kNoAlsa = 0, kSearching, kConnected };

// One device's MIDI port: a sequencer client connected to it, and its sample names. The worker thread's, except
// where noted.
class Connection
{
public:
    static constexpr double kRetryMs = 2000;       // reconnect / recheck the device's client
    static constexpr int kSampleTries = 3;         // a failed read is retried this often, then waits for a request
    static constexpr double kReplyTimeoutMs = 1000;

    // Any thread.
    std::atomic<int> state{kNoAlsa};
    std::atomic<bool> wantSamples{false};   // read the sample names again (once, ~200 ms later)
    // The sample name of track t (0..15) into out; serial changes whenever it
    // changes. False: nothing known (no sample, not read yet, or no connection).
    bool sampleName(int t, char* out, int cap, uint32_t* serial = nullptr) const;
    std::atomic<uint32_t> sent{0}, sendErrors{0}, received{0}, sysexTimeouts{0};

    void step(alsa::SeqApi& api, double now);   // connect, or see that the device is still there
    void send(alsa::SeqApi& api, const OutEvent& e);
    // onCC(channel, cc, value) for each one the device sent.
    template <class Fn>
    void read(alsa::SeqApi& api, double now, Fn&& onCC);
    void samples(alsa::SeqApi& api, double now);
    void close(alsa::SeqApi& api, double now);
    bool connected() const { return target_ >= 0; }
    int client() const { return target_; }

    Device device = kNoDevice;   // whose port ...
    uint32_t usb = 0;            // ... at bus << 8 | address

private:
    void connect(alsa::SeqApi& api, double now);
    void onSysex(alsa::SeqApi& api, const uint8_t* msg, size_t len, double now);
    void retryLater(double now);
    bool sendSysex(alsa::SeqApi& api, const uint8_t* msg, size_t len);
    void setName(int t, const char* name);

    void* h_ = nullptr;
    int outPort_ = -1, inPort_ = -1, target_ = -1;
    double nextTry_ = 0, nextCheck_ = 0;

    // Sample names.
    enum class Sx { Idle, WaitRam, WaitPath };
    Sx sx_ = Sx::Idle;
    uint16_t seq_ = 1, waitSeq_ = 0;
    int waitTrack_ = -1;
    double deadline_ = 0, nextRam_ = 0;   // nextRam_: when to read; kNever: until a request
    int triesLeft_ = 0;
    static constexpr double kNever = 1e300;
    sysex::TrackSample known_[sysex::kMaxTracks] = {};
    bool needPath_[sysex::kMaxTracks] = {};
    sysex::Assembler<16384> assembler_;
    uint8_t replyBuf_[16384];

    struct Name
    {
        Name() { for (auto& w : words) w.store(0, std::memory_order_relaxed); }
        std::atomic<uint32_t> seq{0};   // seqlock: odd while writing
        std::atomic<uint32_t> serial{0};
        std::atomic<uint32_t> words[kNameMax / 4];
    };
    Name names_[sysex::kMaxTracks];
};

class Worker
{
public:
    static constexpr int kPollMs = 2;
    static constexpr double kRetryMs = Connection::kRetryMs;
    static constexpr int kSampleTries = Connection::kSampleTries;

    // What is at place u now: which device, at which USB address (setUnit).
    struct UnitInfo { Device device; uint32_t usb; };
    using UnitSource = UnitInfo (*)(int u);

    Worker(alsa::SeqApi api, Clock& clock) : api_(api), clock_(clock), loaded_(true) {}
    // The process-wide one: loads libasound in its thread, asks `units` every round, writes statusPath every second.
    Worker(Clock& clock, UnitSource units, const char* statusPath) : clock_(clock), units_(units), statusPath_(statusPath) {}
    ~Worker() { stop(); }

    void start();
    void stop();
    void pollOnce();   // one round of the thread's loop (tests call it directly)
    void setUnit(int u, Device d, uint32_t usb);   // the worker thread (tests); usb: bus << 8 | address

    Port* acquirePort();
    void releasePort(Port* p);

    // Any thread; u is a place, -1 (no device) is allowed.
    State state(int u) const { return isPlace(u) ? (State) connections_[u].state.load(std::memory_order_relaxed) : kSearching; }
    bool sampleName(int u, int t, char* out, int cap, uint32_t* serial = nullptr) const;
    uint32_t sysexTimeouts(int u) const { return isPlace(u) ? connections_[u].sysexTimeouts.load() : 0; }
    void requestSamples(int u) { if (isPlace(u)) connections_[u].wantSamples.store(true, std::memory_order_release); }

private:
    static bool isPlace(int u) { return u >= 0 && u < kMaxUnits; }
    void closeAll();
    void drainOut();
    void writeStatus();

    alsa::SeqApi api_;
    Clock& clock_;
    bool loaded_ = false;
    UnitSource units_ = nullptr;
    const char* statusPath_ = nullptr;
    std::thread thread_;
    std::atomic<bool> quit_{false};
    double nextStatus_ = 0;

    Port ports_[kMaxPorts];
    Connection connections_[kMaxUnits];
};

// The process-wide worker: acquire() from an instance's constructor, release() from its
// destructor (UI thread). The thread runs while at least one port is held.
Port* acquire();
void release(Port* p);
Worker& worker();

// The process-wide worker's connections and sample names, for the screen (any thread). u: a place (bridge.h).
State state(int u);
bool sampleName(int u, int track, char* out, int cap, uint32_t* serial);
void requestSamples(int u);

} // namespace dtb::midi
