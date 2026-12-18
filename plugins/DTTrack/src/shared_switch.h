// shared_switch.h - a switch shared by every DT Track instance (REC's ALL and INT): turning it in one
// turns it in all.
//
// The same rules as GLOBAL's Volume (volume_link.h), always linked, exact integer values:
//   - its state was just loaded            -> publish its own value (a saved project wins);
//   - its value moved (tapped)             -> publish;
//   - no group value yet                   -> publish;
//   - its value differs from the group's   -> adopt the group's.
// The group is one atomic word {serial, value}; the last instance to leave clears it. Each instance runs
// step() once per block, not from parameterChanged(). Lock-free, any thread.
#pragma once

#include <atomic>
#include <cstdint>

namespace dtb::link {

struct SharedWord
{
    struct Value
    {
        int value = 0;
        uint32_t serial = 0;   // 0: no group value
    };

    std::atomic<uint64_t> word{0};
    std::atomic<int> members{0};

    void join() { members.fetch_add(1, std::memory_order_relaxed); }
    void leave()
    {
        if (members.fetch_sub(1, std::memory_order_acq_rel) == 1) word.store(0, std::memory_order_release);
    }

    Value read() const
    {
        const uint64_t w = word.load(std::memory_order_acquire);
        return {(int) (int32_t) (uint32_t) w, (uint32_t) (w >> 32)};
    }

    void publish(int v)
    {
        uint64_t old = word.load(std::memory_order_relaxed);
        for (;;)
        {
            uint32_t serial = (uint32_t) (old >> 32) + 1;
            if (serial == 0) serial = 1;
            const uint64_t nw = ((uint64_t) serial << 32) | (uint32_t) v;
            if (word.compare_exchange_weak(old, nw, std::memory_order_acq_rel, std::memory_order_relaxed)) return;
        }
    }
};

class SwitchLink
{
public:
    struct Action
    {
        bool publish = false;   // the caller calls group.publish(value)
        bool adopt = false;     // the caller sets its parameter to value, tells the host, calls adopted()
        int value = 0;
    };

    void baseline(int own) { lastOwn_ = own; }
    void markLoaded() { loaded_ = true; }

    Action step(int own, const SharedWord& group)
    {
        Action a;
        const SharedWord::Value g = group.read();
        if (loaded_ || own != lastOwn_ || g.serial == 0)
        {
            loaded_ = false;
            lastOwn_ = own;
            a.publish = true;
            a.value = own;
            return a;
        }
        if (own != g.value)
        {
            a.adopt = true;
            a.value = g.value;
        }
        return a;
    }

    void adopted(int readBack) { lastOwn_ = readBack; }

private:
    int lastOwn_ = 0;
    bool loaded_ = false;
};

inline SharedWord g_recAll;        // REC's ALL: record every live instance
inline SharedWord g_recInternal;   // REC's INT: record to the internal drive
inline SharedWord g_recPool;       // REC's POOL: put takes into the MPC's sample pool (mpc_link.h)

} // namespace dtb::link
