// timeline.h - one read timeline shared by every reader in the process, so all
// DT Track instances read the same stream frame at the same host sample.
//
// The MPC gives plugins no usable host clock (ctx.transport.samplePos is always 0),
// but every instance processes every host cycle once. So each entry of the timeline
// belongs to one host cycle: the first instance to run in a cycle computes it ("in this
// cycle, read from stream frame pos, advancing by ratio per host frame", steering toward
// "stream now - target"); the others in the same cycle copy it. See step() for how a
// call finds its cycle. Positions are pos + i * ratio, never accumulated, so every
// instance gets bit-identical read positions.
//
// Thread safety: instances may run on different audio threads at once. The shared
// state is guarded by a spin lock held for a few arithmetic operations; a caller that
// cannot get it within a bounded spin gets false and carries on by itself for a block.
#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>

namespace dtb {

// What one reader remembers about the timeline between its blocks.
struct TimelineCursor
{
    bool steady = false;     // lastSerial is the entry this reader used last block
    uint64_t lastSerial = 0;
};

struct TimelineStep
{
    double pos = 0;     // stream frame at the block's first host frame
    double ratio = 0;   // stream frames per host frame
    double time = 0;    // when the entry was computed (seconds)
    uint64_t serial = 0;   // entries are numbered, one per host cycle
    bool jumped = false;   // this entry restarted the timeline (resync)
};

class Timeline
{
public:
    static constexpr double kResyncFrames = 2400.0;   // 50 ms off target: jump instead of steering
    static constexpr double kTargetJumpFrames = 48.0; // the shared latency moved by over 1 ms: jump too
    static constexpr double kSameCycle = 0.85;        // of a block period: closer than this = same cycle
    static constexpr double kHostRate = 44100.0;
    static constexpr int kSpins = 4096;

    // The read position for this call. cursor: this reader's memory of the timeline.
    // streamNow: where the stream is now (modelled frames), target: the latency to keep
    // (stream frames), nominal = stream rate / host rate, readableFrom/To: the range of
    // stream frames that can be read right now.
    // False: the lock was busy (the caller continues from its own last block).
    //
    // Which host cycle a call belongs to:
    //   - steady (this reader used the newest entry or the one before it last block): if it
    //     used the newest, nobody ran since, so this is a new cycle; if exactly one entry is
    //     new, another reader made it earlier in this cycle: copy it. No clock involved, so
    //     uneven call spacing does not matter.
    //   - otherwise (joining, or several entries unseen: this reader missed blocks): by time
    //     since the newest entry, under kSameCycle block periods = that entry's cycle. This
    //     guess is wrong for a reader that joins while running earlier in the cycle than
    //     the reader making the entries, by more than (1 - kSameCycle) of a block: it then
    //     stays one block behind (an MPC null test in both add orders shows it).
    bool step(TimelineCursor& cursor, int n, double now, double streamNow, double target, double nominal,
              double readableFrom, double readableTo, TimelineStep& out)
    {
        Lock l(lock_);
        if (!l.held)
        {
            cursor.steady = false;
            return false;
        }
        const double blockSeconds = n / kHostRate;
        const double desired = streamNow - target;
        int cycles = 0;   // host cycles since the newest entry; 0: this call shares its cycle
        if (valid_)
        {
            if (cursor.steady && latest_.serial == cursor.lastSerial) cycles = 1;
            else if (cursor.steady && latest_.serial == cursor.lastSerial + 1) cycles = 0;
            else
            {
                const double gap = (now - latest_.time) / blockSeconds;
                cycles = gap < kSameCycle ? 0 : gap < 1.5 ? 1 : (int) std::lround(gap);
            }
            if (cycles == 0)
            {
                out = latest_;
                cursor.steady = true;
                cursor.lastSerial = out.serial;
                return true;
            }
        }

        TimelineStep e;
        e.time = now;
        double pos = desired;
        bool jump = true;
        if (valid_ && cycles <= 64)
        {
            pos = latest_.pos + cycles * latestN_ * latest_.ratio;
            const double last = pos + (n - 1) * latest_.ratio + 2.0;
            jump = std::fabs(desired - pos) > kResyncFrames || std::fabs(target - target_) > kTargetJumpFrames ||
                   pos - 1.0 < readableFrom || last >= readableTo;
            if (jump) pos = desired;
        }
        if (jump) errAvg_ = 0.0;
        target_ = target;

        // Steer gently toward the target: smooth the error (~0.3 s), correct it over ~1 s.
        const double err = desired - pos;
        errAvg_ += (n / (kHostRate * 0.3)) * (err - errAvg_);
        double ratio = nominal * (1.0 + errAvg_ / 48000.0);
        if (ratio < nominal * 0.995) ratio = nominal * 0.995;
        if (ratio > nominal * 1.005) ratio = nominal * 1.005;

        e.pos = pos;
        e.ratio = ratio;
        e.jumped = jump;
        e.serial = latest_.serial + 1;
        latest_ = e;
        latestN_ = n;
        valid_ = true;
        out = e;
        cursor.steady = true;
        cursor.lastSerial = e.serial;
        return true;
    }

    // Forget everything (the stream stopped): the next step starts afresh.
    void invalidate()
    {
        Lock l(lock_);
        if (l.held) valid_ = false;
    }

private:
    struct Lock
    {
        explicit Lock(std::atomic_flag& f) : f_(f)
        {
            for (int i = 0; i < kSpins; ++i)
                if (!f_.test_and_set(std::memory_order_acquire)) { held = true; return; }
        }
        ~Lock() { if (held) f_.clear(std::memory_order_release); }
        std::atomic_flag& f_;
        bool held = false;
    };

    std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
    bool valid_ = false;
    TimelineStep latest_;
    int latestN_ = 0;
    double target_ = 0.0;
    double errAvg_ = 0.0;
};

} // namespace dtb
