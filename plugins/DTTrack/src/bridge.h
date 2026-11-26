// bridge.h - the one Overbridge connection shared by every DT Track instance.
//
// All instances live in the MPC process and load the same .so, so this state is
// process-wide. The first instance starts a manager thread that finds the
// Digitakt (II or the first one, device.h), starts Overwitch's engine and keeps
// reconnecting; the last one stops it.
//
// Data path: the engine's USB thread writes every 48 kHz frame (all 42 output
// channels of a Digitakt II, float; a Digitakt (1)'s 12 laid out the same way,
// device.h) into one ring. Instances read it without locks, each with
// its own read position, and resample their own pair of channels to 44.1 kHz.
//
// The writer also keeps a smooth model of the write position over time (a
// delay-locked loop), so readers can steer to "where the stream is now"
// without following the bursty USB deliveries.
#pragma once

#include <atomic>
#include <cstdint>

#include "device.h"
#include "timeline.h"

namespace dtb {

constexpr int kChannels   = 42;      // ring channels: the Digitakt II's Overbridge outputs
constexpr int kRingFrames = 16384;   // power of two; ~340 ms at 48 kHz
constexpr double kStreamRate = 48000.0;

// Overbridge blocks per USB transfer, 7 frames each. 24 is Overwitch's default (168 frames,
// 3.5 ms). Do NOT lower it: Overwitch's README warns that values around 8 can crash the
// device's USB audio (h2o LIBUSB_TRANSFER_TIMED_OUT, then silence), and we hit exactly that
// with 8 and 6 on 2026-11-24. Only a power cycle of the Digitakt recovers it.
constexpr unsigned kBlocksPerTransfer = 24;
constexpr int kBurstFrames = (int) kBlocksPerTransfer * 7;

enum State : int
{
    kStopped = 0,     // no instance or library missing
    kSearching,       // looking for a Digitakt
    kStarting,
    kStreaming,
    kError,
};

// Channel pair index (0 = Main, 1..16 = Track 1..16, 17 Delay, 18 Reverb, 19 Chorus, 20 Input).
constexpr int kNumSources = 21;
const char* sourceName(int source);

// Snapshot of the write-position model: written(t) ~= frames + rate * (t - time).
struct Model
{
    double time = 0;     // seconds, CLOCK_MONOTONIC
    double frames = 0;   // modelled frames written at `time`
    double rate = 0;     // frames per second (0 = no model yet)
};

// Per-instance numbers the manager thread prints to the status file.
struct InstanceStats
{
    std::atomic<int>      used{0};
    std::atomic<uint32_t> sourceMask{0};  // the Overbridge pairs this instance sums (bit s = pair s)
    std::atomic<uint32_t> othersMask{0};  // the pairs the other live instances sum (the manager thread, once a second)
    std::atomic<float>    lagFrames{0};   // stream frames between the read position and the newest frame
    std::atomic<float>    targetFrames{0};
    std::atomic<double>   ratio{0};
    std::atomic<uint32_t> resyncs{0};
    std::atomic<uint32_t> underruns{0};
    std::atomic<double>   samplePos{0};   // host transport samplePos, to learn how it behaves
    std::atomic<double>   hostNanos{0};   // VstTimeInfo.nanoSeconds (asked with kVstNanosValid) ...
    std::atomic<int>      hostFlags{0};   // ... and its flags: is it one value per host cycle?
    std::atomic<double>   callTime{0};    // nowSeconds() at the same call
    std::atomic<uint32_t> blocks{0};
    std::atomic<int>      blockFrames{0};
};

// Lifetime: call acquire() from an instance constructor and release() from its
// destructor (UI thread). acquire() returns a stats slot (or nullptr if all are taken).
InstanceStats* acquire();
void release(InstanceStats* slot);

// Audio-thread safe accessors.
State state();
Device device();                     // the Digitakt last found on USB (kNoDevice: none yet): for the screen
Device liveDevice();                 // the Digitakt found now (kNoDevice while searching or between streams):
                                     // for CC numbers, so a swapped unit never gets the other model's
const float* ring();                 // kRingFrames * kChannels floats, interleaved
uint64_t written();                  // total frames written (acquire load)
bool model(Model& out);              // false if no model yet
double nowSeconds();                 // CLOCK_MONOTONIC

// The read timeline every instance follows (timeline.h), and the latency it keeps:
// the largest targetFrames any instance asks for (its slot's), at least `own`.
Timeline& timeline();
double sharedTarget(double own);

#if !defined(__linux__)
// Desktop builds only (tests): the state the stub bridge reports.
void testSetState(State s);
void testSetDevice(Device d);        // (kDigitakt2 until set)
#endif

} // namespace dtb
