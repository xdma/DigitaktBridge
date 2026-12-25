// mpc_link.h - DT Track's link to the MPC through a Lua controller script (MPC OS 3.11 and later).
//
// The MPC app picks up any ALSA sequencer port that others may subscribe to, as a MIDI device named
// "<client> <port>" (docs/feasibility.md step 16). DT Track opens one, "DT Track Link", and its script
// (companion/script/dtTrack.lua, installed by companion.h) binds to it. Through it DT Track asks the MPC
// for what a plugin cannot do: make tracks (BUILD), put takes into the sample pool (POOL), and show
// messages on the screen. Design: docs/superpowers/specs/2026-12-17-dttrack-mpc-link-design.md.
//
// Frames: SysEx F0 7D 44 54 <kind> <more> <text> F7 (7D: non-commercial id; 44 54: "DT"). <more> is '1'
// while a message goes on in the next frame, else '0'. The text is 7-bit: fields joined by '|', and '%',
// '|' and every byte outside 0x20..0x7E written as %HH.
//
// Kinds: plugin -> script: H hello (protocol, version, device), B build (count), T track (name, colour),
//        D build done (made, error), A add to pool (path, name, path, name, ...), M message (two lines).
//        script -> plugin: h hello (protocol, script version), N next (the template is saved), F failed (error).
//
// Threads: one link thread per process (from the first join() to the last leave()) owns the ALSA client
// and runs Link::poll(). Instances talk to it through atomics (audio thread) or the functions below
// (non-audio threads only, they lock).
#pragma once

#include "device.h"
#include "units.h"

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace dtb::mpclink {

constexpr int kProtocol = 1;
constexpr int kNoSource = -1;

// ---- the text codec (pure) ----

std::string escape(const std::string& field);
std::string unescape(const std::string& text);
std::string join(const std::vector<std::string>& fields);
std::vector<std::string> split(const std::string& text);   // unescapes each field

// The SysEx frames of one message (each at most maxText text bytes).
std::vector<std::string> frames(char kind, const std::string& text, size_t maxText = 200);

// Collects frames into messages. feed() a whole SysEx message (F0..F7); returns true and sets kind and
// text when a message is complete.
class Reassembler
{
public:
    bool feed(const uint8_t* msg, size_t len, char& kind, std::string& text);

private:
    std::string pending_;
    char pendingKind_ = 0;
};

// Track names and colours for BUILD.
// prefix: "DT2" for "DT2 3" (trackPrefix(), units.h); empty: the device's usual one ("DT 3", "DN 3", "AR BD").
std::string trackName(int source, Device device, const std::string& prefix = "");
uint32_t trackColour(int source);

// What to say on the MPC's screen when devices start or stop streaming (the link thread asks on every round).
class Announcer
{
public:
    std::vector<std::string> step(const UnitList& units, const bool (&streaming)[kMaxUnits]);

private:
    Ident playing_[kMaxUnits] = {};
    std::string name_[kMaxUnits];
};

// ---- the protocol (one per process; tested with a fake transport) ----

class Link
{
public:
    using Send = std::function<void(const std::string& frame)>;

    explicit Link(Send send) : send_(std::move(send)) {}

    // The port opened: say hello.
    void opened(const std::string& version, const std::string& device);
    // A complete message from the script.
    void received(char kind, const std::string& text, double now);
    // Once per poll: the build's timeouts and steps.
    void tick(double now);

    bool scriptPresent() const { return scriptPresent_.load(std::memory_order_acquire); }

    // BUILD: start making one track per source (any order kept). Returns false if the script is not
    // there or a build runs. device, prefix: the tracks' names (trackName()).
    bool startBuild(const std::vector<int>& sources, Device device, double now, const std::string& prefix = "");
    bool building() const { return building_.load(std::memory_order_acquire); }

    // The source the next new instance should take (kNoSource: none). Instances whose serial is at most
    // claimFloor() were there before the build and never claim.
    int nextSource() const { return next_.load(std::memory_order_acquire); }
    uint32_t claimFloor() const { return floor_.load(std::memory_order_acquire); }
    // A new instance takes the queued source (any thread); false if another took it or none is queued.
    bool claim(int source, uint32_t instanceSerial);
    // The instance that claimed it is playing it now (any thread).
    void applied(int source) { applied_.store(source, std::memory_order_release); }
    // The instance that claimed it went before applying it (UI thread): queue it again.
    void unclaim(int source);

    uint32_t newSerial() { return serial_.fetch_add(1, std::memory_order_acq_rel) + 1; }

    // The build's state for the status line (any thread, the audio thread too: one atomic word).
    enum Result : int { kNone = 0, kDone, kFailed, kNoScript };
    struct Progress
    {
        int made = 0, total = 0;
        bool running = false;
        Result result = kNone;    // the last build's end (or a press without the script)
        double resultAt = -1e9;   // when (nowSeconds())
    };
    Progress progress() const;
    void noScriptPressed(double now);

    // POOL and messages (non-audio threads).
    void addTakes(const std::vector<std::pair<std::string, std::string>>& pathsAndNames);
    void message(const std::string& primary, const std::string& secondary);

private:
    void sendMessage(char kind, const std::vector<std::string>& fields);
    void nextTrack(double now);
    void finish(int result, const std::string& error, double now);

    Send send_;
    std::string version_, device_;
    std::atomic<bool> scriptPresent_{false};
    std::atomic<bool> building_{false};
    std::atomic<int> next_{kNoSource};
    std::atomic<int> applied_{kNoSource};
    std::atomic<uint32_t> floor_{0};
    std::atomic<uint32_t> serial_{0};

    mutable std::mutex mutex_;   // the queue, the progress and send_
    std::deque<int> queue_;
    std::atomic<uint32_t> progressWord_{0};   // running | result << 1 | made << 4 | total << 12
    std::atomic<double> resultAt_{-1e9};
    void store(const Progress& p);
    Device buildDevice_ = kNoDevice;
    std::string buildPrefix_;
    int current_ = kNoSource;    // the source asked for (T sent), waiting for its instance
    double deadline_ = 0.0;
    bool waitingTemplate_ = false;
    Progress progress_;   // (under mutex_; progressWord_ is its copy for readers)
};

// ---- the process-wide link (mpc_link.cpp) ----

// UI thread: an instance's constructor and destructor. The link thread runs while one instance is there.
void join();
void leave();
Link& link();

// Set by the instances (POOL switch, linked): takes go to the pool when on.
extern std::atomic<bool> g_pool;

// CREATE (audio thread): ask the link thread to start a build of these sources (bit s = pair s) of the device at
// place `unit` (bridge.h; -1: not there).
void requestBuild(uint32_t sources, Device device, int unit);

} // namespace dtb::mpclink
