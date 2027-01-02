// recorder.h - REC: armed DT Track instances write what they play to one WAV file each, from the MPC's
// Play to its Stop (docs/superpowers/specs/2026-12-03-dttrack-recording-design.md).
//
// A take is cut from each device's 48 kHz stream by stream frame: it starts at the read position of the
// host cycle in which the MPC started playing and ends at the one in which it stopped. Every instance on a device
// reads the same position in a cycle (timeline.h), so all its files are sample-aligned. Two devices' files start
// together, but each device counts its own clock's frames: over a long take they drift apart by the difference
// (estimated for the two Digitakts here: about 1 ms in 50 s). A device lost during the take ends only its own files; one
// that is not streaming at Play is left out. Each file
// is its instance's pairs summed at its gain (take_mix.h), 48 kHz 24-bit (wav.h), on the drive drives.h
// picks: <drive>/DT Track Recordings/<YYYY-MM-DD HH-MM-SS>/<name>.wav.
//
// Threads:
//   - audio threads (onBlock): atomics only. Nothing armed and no take: an edge check and one shared load
//     per block; nothing shared is written (the instance stores its own switches only when they change).
//   - the recorder thread (one per process, from the first join() to the last leave()): idle, it
//     sleeps 50 ms between looks at one atomic; with an instance armed it also rescans the drives
//     every 3 s for the REC line. During a take it copies the ring into one FIFO per file every 10 ms
//     (no I/O: the ring holds only ~340 ms).
//   - a disk thread per take: picks the drive, makes the folder, writes the files. A take that has
//     ended keeps its disk thread while it finishes writing; the next take can start at once.
// The recorder never touches the read position or the latency: recording adds no delay to the audio.
#pragma once

#include "device.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace dtb::rec {

constexpr int kMaxSlots = 64;

// One instance's side (one cache line each). The instance writes wants when it changes, and mask, gain
// and midiTrack while it wants recording or a take runs (relaxed atomics); the rest belongs to onBlock()
// (that instance's audio thread) and the recorder.
struct alignas(64) Slot
{
    std::atomic<int> used{0};
    std::atomic<uint32_t> gen{0};       // bumped by join() and leave(): a take sees its members go
    std::atomic<int> wants{0};          // REC on, or ALL on and a source set
    std::atomic<uint32_t> mask{0};      // the pairs it plays (bit s = Overbridge pair s)
    std::atomic<float> gain{1.0f};      // its output gain (linear)
    std::atomic<int> midiTrack{-1};     // the Digitakt track MIDI goes to (-1: none): the sample name
    std::atomic<int> unit{-1};          // the device (place, bridge.h) its last block read
    // onBlock() only:
    bool known = false;                 // lastPlaying holds a value (no edge on an instance's first block)
    bool lastPlaying = false;
    bool havePos = false;
    double nextPos = 0.0;               // where its next block would start (stream frames)
};

// UI thread (constructor / destructor). join() returns nullptr when all slots are taken.
Slot* join();
void leave(Slot* s);

// Audio thread, once per block after the reader: unit = the device the reader read (-1: none); playing = the MPC
// transport plays; pos = the stream
// frame of this block's first sample (posValid: the reader stepped the timeline while streaming);
// frames = host frames in the block.
void onBlock(Slot* s, int unit, bool playing, bool posValid, double pos, int frames);

// REC's INT (any thread): record to the internal drive instead of the biggest external one.
void setInternal(bool internal);

// Called on the take's disk thread when all its files are written and closed: (path, name) of each
// file, name = "DT <HH-MM-SS> <file name>" (POOL, mpc_link.h). Set once, before any take.
using TakeSaved = void (*)(const std::vector<std::pair<std::string, std::string>>& files);
void setTakeSaved(TakeSaved fn);

// A take is running (any thread): instances keep their slot's mask, gain and MIDI track current only
// while they want recording or a take runs.
bool takeActive();

// The frames one copy pass may take: [cursor, limit), after `lost` frames that fell out of the ring
// (silence). end: the take's end (~0 until Stop); w: frames written; readPos: the end of the last block
// the readers played. Never past end, never wraps.
struct Window
{
    uint64_t lost = 0;
    uint64_t limit = 0;
};
Window copyWindow(uint64_t cursor, uint64_t end, uint64_t w, uint64_t readPos);

// The REC line on MAIN. lineSerial() (any thread, lock-free) changes whenever the text does;
// lineText() (UI thread) is at most 31 ASCII characters, empty when nothing is armed.
uint32_t lineSerial();
std::string lineText();

// A file's name (without .wav) for a source set: T01, T01+T03, Main, Delay, Reverb, Chorus, Input; the
// sample name is added when the set is one track ("T01 Kick"). Non-portable characters become '_'. In a take of
// several devices the files' names begin with the device's (unitTag(): "DT2 T01 Kick", "AR T03 RS_CP").
std::string fileName(uint32_t mask, const char* sample, Device dev = kDigitakt2);

// Tests: stop the copy (the ring runs ahead: a gap); stop the disk thread (it falls behind); the FIFO
// size for the next take (0: the normal 8 s); the first device's read position.
void testHoldCopy(bool hold);
void testHoldDisk(bool hold);
void testFifoFrames(int frames);
uint64_t testReadPos();

} // namespace dtb::rec
