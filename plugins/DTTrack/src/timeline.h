// timeline.h - one read timeline shared by every reader in the process, so all
// DT Track instances read the same stream frame at the same host sample.
//
// The MPC gives plugins no usable host clock (ctx.transport.samplePos is always 0),
// but every instance processes every host cycle exactly once, with the same block
// size. So the timeline counts cycles: entry K says "in host cycle K, read from
// stream frame pos, advancing by ratio per host frame". The first instance to reach
// cycle K computes it (steering toward "stream now - target"); the others in the
// same cycle copy it. Each instance learns which cycle it is in once, when it joins
// (by comparing its call time with the newest entry's), and from then on just counts
// its own blocks. Positions are computed as pos + i * ratio, never accumulated, so
// every instance gets bit-identical read positions.
//
// Thread safety: instances may run on different audio threads at once. The shared
// state is guarded by a spin lock held only for a few arithmetic operations.
#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>

namespace dtb {

struct TimelineStep
{
    double pos = 0;     // stream frame at the block's first host frame
    double ratio = 0;   // stream frames per host frame
    double time = 0;    // when the entry was computed (seconds)
    bool jumped = false;   // this entry restarted the timeline (resync)
};

class Timeline
{
public:
    static constexpr int kHistory = 8;                // entries kept for instances a cycle or two behind
    static constexpr double kResyncFrames = 2400.0;   // 50 ms off target: jump instead of steering
    static constexpr double kHostRate = 44100.0;

    // The cycle an instance joining now is in. blockSeconds: the host block duration.
    uint64_t join(double now, double blockSeconds)
    {
        Lock l(lock_);
        if (!valid_) return 1;
        const Entry& e = entries_[latest_ % kHistory];
        return (now - e.step.time) < 0.5 * blockSeconds ? latest_ : latest_ + 1;
    }

    // The read position for host cycle k (n host frames). desired = "stream now - target"
    // in stream frames, nominal = stream rate / host rate, readableFrom/To: the range of
    // stream frames that can be read right now. False: k is too old (rejoin).
    bool step(uint64_t k, int n, double now, double desired, double nominal, double readableFrom,
              double readableTo, TimelineStep& out)
    {
        Lock l(lock_);
        if (valid_ && k <= latest_)
        {
            if (latest_ - k >= (uint64_t) kHistory) return false;
            const Entry& e = entries_[k % kHistory];
            if (e.k != k) return false;
            out = e.step;
            return true;
        }

        Entry e;
        e.k = k;
        e.n = n;
        e.step.time = now;
        double pos = desired;
        bool jump = true;
        if (valid_ && k == latest_ + 1)
        {
            const Entry& prev = entries_[latest_ % kHistory];
            pos = prev.step.pos + prev.n * prev.step.ratio;
            const double last = pos + (n - 1) * prev.step.ratio + 2.0;
            jump = std::fabs(desired - pos) > kResyncFrames || pos - 1.0 < readableFrom || last >= readableTo;
            if (jump) pos = desired;
        }
        if (jump) errAvg_ = 0.0;

        // Steer gently toward the target: smooth the error (~0.3 s), correct it over ~1 s.
        const double err = desired - pos;
        errAvg_ += (n / (kHostRate * 0.3)) * (err - errAvg_);
        double ratio = nominal * (1.0 + errAvg_ / 48000.0);
        if (ratio < nominal * 0.995) ratio = nominal * 0.995;
        if (ratio > nominal * 1.005) ratio = nominal * 1.005;

        e.step.pos = pos;
        e.step.ratio = ratio;
        e.step.jumped = jump;
        entries_[k % kHistory] = e;
        latest_ = k;
        valid_ = true;
        out = e.step;
        return true;
    }

    // Forget everything (the stream stopped): the next step starts afresh.
    void invalidate()
    {
        Lock l(lock_);
        valid_ = false;
    }

private:
    struct Entry
    {
        uint64_t k = 0;
        int n = 0;
        TimelineStep step;
    };

    struct Lock
    {
        explicit Lock(std::atomic_flag& f) : f_(f) { while (f_.test_and_set(std::memory_order_acquire)) {} }
        ~Lock() { f_.clear(std::memory_order_release); }
        std::atomic_flag& f_;
    };

    std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
    bool valid_ = false;
    uint64_t latest_ = 0;
    double errAvg_ = 0.0;
    Entry entries_[kHistory];
};

} // namespace dtb
