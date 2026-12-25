// midi.h - DT Track's one MIDI connection to the Digitakt (II or the first one), shared by every instance.
//
// The MPC discards MIDI a plugin sends to the host, so DT Track opens its own ALSA
// sequencer client ("DT Track") and connects it straight to the Digitakt's USB MIDI
// port (alsa_dl.h). One worker thread per process owns that client:
//   - each instance pushes notes and CCs from its audio thread into its own lock-free
//     ring (Port::send*); the worker sends them;
//   - CCs the Digitakt sends (its encoders) are routed to the instances whose channel
//     matches, into a second ring per instance (Port::popInbound);
//   - the worker reads the tracks' sample names (16, or 8 on a first Digitakt) over SysEx (elektron_sysex.h) on
//     connect and on request (Source change, the Read button), into a table any thread may
//     read. Never periodically: each read (~11 KB, ~260 ms) makes the Digitakt's LEDs lag
//     behind its sound for a moment (feasibility.md, step 6).
// Ports are owner-only (no SUBS_*), so the MPC app cannot subscribe to them: nothing
// DT Track sends echoes into the MPC's own tracks.
#pragma once

#include "alsa_dl.h"
#include "device.h"
#include "elektron_sysex.h"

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
};
enum : uint8_t { kNoteOn = 1, kNoteOff = 2, kCC = 3 };

struct InCC
{
    uint8_t cc, value;
};

constexpr int kMaxPorts = 32;
constexpr int kNameMax = 32;   // incl. NUL (31 bytes fit one screen line)

// One instance's end of the connection. Audio-thread methods never block or allocate.
class Port
{
public:
    // Audio thread: queue a note / CC for the Digitakt. False: the ring was full (dropped).
    bool noteOn(int ch, int note, int vel) { return push(kNoteOn, ch, note, vel); }
    bool noteOff(int ch, int note) { return push(kNoteOff, ch, note, 0); }
    bool cc(int ch, int cc, int value) { return push(kCC, ch, cc, value); }

    // Audio thread: which channel this instance plays (0..15), or -1 for none.
    // Inbound CCs on that channel go into this port's inbound ring.
    void setChannel(int ch) { channel.store(ch, std::memory_order_relaxed); }
    bool popInbound(InCC& out) { return in.pop(out); }

    std::atomic<int> used{0};
    std::atomic<int> channel{-1};
    std::atomic<uint32_t> dropped{0};
    Ring<OutEvent, 1024> out;
    Ring<InCC, 512> in;

private:
    bool push(uint8_t kind, int ch, int a, int b)
    {
        if (ch < 0 || ch > 15) return false;
        const OutEvent e{kind, (uint8_t) ch, (uint8_t) (a & 0x7F), (uint8_t) (b & 0x7F)};
        if (out.push(e)) return true;
        dropped.store(dropped.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        return false;
    }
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

class Worker
{
public:
    static constexpr int kPollMs = 2;
    static constexpr double kRetryMs = 2000;       // reconnect / recheck the Digitakt's client
    static constexpr int kSampleTries = 3;         // a failed read is retried this often, then waits for a request
    static constexpr double kReplyTimeoutMs = 1000;

    Worker(alsa::SeqApi api, Clock& clock) : api_(api), clock_(clock), loaded_(true) {}
    // The process-wide one: loads libasound in its thread, writes statusPath every second.
    Worker(Clock& clock, const char* statusPath) : clock_(clock), statusPath_(statusPath) {}
    ~Worker() { stop(); }

    void start();
    void stop();
    void pollOnce();   // one round of the thread's loop (tests call it directly)

    Port* acquirePort();
    void releasePort(Port* p);

    std::atomic<int> state{kNoAlsa};
    std::atomic<int> device{kNoDevice};     // whose MIDI port to use (setDevice)
    std::atomic<bool> wantSamples{false};   // any thread: read the sample names again (once, ~200 ms later)

    // Any thread: the sample name of track t (0..15) into out; serial changes whenever it
    // changes. False: nothing known (no sample, not read yet, or no connection).
    bool sampleName(int t, char* out, int cap, uint32_t* serial = nullptr) const;

    // Counters for the status file.
    std::atomic<uint32_t> sent{0}, sendErrors{0}, received{0}, sysexTimeouts{0};

private:
    void connect(double now);
    void closeSeq(double now);
    void drainOut();
    void readInput(double now);
    void onSysex(const uint8_t* msg, size_t len, double now);
    void samples(double now);
    void retryLater(double now);
    bool sendSysex(const uint8_t* msg, size_t len);
    void setName(int t, const char* name);
    void writeStatus(double now);

    alsa::SeqApi api_;
    Clock& clock_;
    bool loaded_ = false;
    const char* statusPath_ = nullptr;
    std::thread thread_;
    std::atomic<bool> quit_{false};

    Port ports_[kMaxPorts];

    const char* targetName_ = nullptr;      // the part of the ALSA client's name looked for
    void* h_ = nullptr;
    int outPort_ = -1, inPort_ = -1, target_ = -1;
    double nextTry_ = 0, nextCheck_ = 0, nextStatus_ = 0;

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

// The process-wide worker: acquire() from an instance's constructor, release() from its
// destructor (UI thread). The thread runs while at least one port is held.
Port* acquire();
void release(Port* p);
Worker& worker();

// The process-wide worker's state and sample names, for the screen (any thread).
State state();
bool sampleName(int track, char* out, int cap, uint32_t* serial);
void requestSamples();

// The device the bridge plays (any thread): the worker connects to that one's port, so one device's CC
// numbers never reach another. A device without sample names gets no SysEx (device.h).
void setDevice(Device d);

} // namespace dtb::midi
