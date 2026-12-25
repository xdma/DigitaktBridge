// bridge.h - the Overbridge connections shared by every DT Track instance: one per device plugged in.
//
// All instances live in the MPC process and load the same .so, so this state is
// process-wide. The first instance starts a manager thread that finds the devices (usb_scan.h)
// every second, gives each a place (0..kMaxUnits-1, units.h), runs Overwitch's engine on it and keeps
// reconnecting; the last instance stops it. One device failing or leaving does not touch the others.
//
// Data path: each engine's USB thread writes every 48 kHz frame (all 42 output
// channels of a Digitakt II, float; a Digitakt (1)'s 12 laid out the same way,
// device.h) into its unit's ring. Instances read it without locks, each with
// its own read position, and resample their own pairs of channels to 44.1 kHz.
//
// The writer also keeps a smooth model of the write position over time (a
// delay-locked loop), so readers can steer to "where the stream is now"
// without following the bursty USB deliveries. Every device has its own clock, so its own
// model and its own read timeline.
//
// An instance plays one unit. It keeps the identity it wants in its slot (setWant()); placeFor() says
// which place that is now, or -1 (units.h, resolve()).
#pragma once

#include <atomic>
#include <cstdint>

#include "device.h"
#include "timeline.h"
#include "units.h"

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

constexpr int kMaxInstances = 64;    // a Digitakt II and a Digitone II alone have 42 sources

enum State : int
{
    kStopped = 0,     // no instance or library missing
    kSearching,       // no device (or one between two streams)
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
    std::atomic<uint64_t> want{0};        // the identity of the unit this instance plays (0: none chosen yet)
    std::atomic<int>      unit{-1};       // the place it plays now (-1: its unit is not there)
    std::atomic<uint32_t> sourceMask{0};  // the Overbridge pairs this instance sums (bit s = pair s)
    std::atomic<uint32_t> othersMask{0};  // the pairs the other live instances on this unit sum (the manager thread, once a second)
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

// ---- Everything below: any thread, the audio thread too. `u` is a place; -1 (no unit) is allowed. ----

UnitList units();                    // the devices there now
uint32_t unitsEpoch();               // changes whenever units() or an instance's want does
void setWant(InstanceStats* slot, Ident want);
void setFirstWant(InstanceStats* slot, Ident want);    // only if the instance wants none yet
int placeFor(const InstanceStats* slot, Ident want);   // the place this instance should play, or -1

State bridgeState();                 // kStopped, kError (no libusb), else kSearching
State state(int u);
bool refused(int u);                 // state kError because the MPC gave this unit no stream while others run
uint32_t usbAddress(int u);          // bus << 8 | address: which MIDI port is this unit's (midi.h)
const float* ring(int u);            // kRingFrames * kChannels floats, interleaved
uint64_t written(int u);             // total frames written (acquire load)
bool model(int u, Model& out);       // false if no model yet
double nowSeconds();                 // CLOCK_MONOTONIC

// The read timeline every instance on a unit follows (timeline.h), and the latency they all keep, on every
// unit alike (so two devices stay together): the largest targetFrames any instance asks for (its slot's),
// at least `own`.
Timeline& timeline(int u);           // (u >= 0)
double sharedTarget(double own);

#if !defined(__linux__)
// Desktop builds only (tests): what the stub bridge reports. Place 0 is a Digitakt II until set.
void testSetState(State s);          // of every unit
void testSetDevice(Device d);        // the unit at place 0 (kNoDevice: none)
void testSetUnit(int u, Ident ident);
void testSetRefused(int u, bool on);
InstanceStats* testLastSlot();       // the slot of the instance made last
#endif

} // namespace dtb
