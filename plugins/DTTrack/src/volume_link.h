// volume_link.h - GLOBAL: one Volume shared by every DT Track instance whose Global switch is on.
//
// All instances live in the MPC process and load the same .so, so the group value is process-wide:
// one atomic word holding {serial, value}, read and written without locks from any audio thread.
// Serial 0 means "no group value yet"; the last instance to leave clears it, so a new project never
// starts from the previous one's value.
//
// Each instance runs VolumeLink::step() once per block (never from parameterChanged(): the MPC
// nudges parameter 0, Volume, to 1.0/0.0 and back on every prepare, and that nudge must stay local).
// The rules, for a linked instance:
//   - its state was just loaded            -> publish its own value (a saved project wins);
//   - its Volume moved (knob, automation)  -> publish;
//   - no group value yet                   -> publish;
//   - its Volume differs from the group's  -> adopt the group's (switching Global on, a new instance,
//                                             a program change, or another instance's publish).
// Values within kTolerance dB count as equal, so a host's normalised write-back never republishes.
#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace dtb::link {

constexpr float kTolerance = 0.05f;   // dB

struct Group
{
    float value = 0.0f;
    uint32_t serial = 0;   // 0: no group value
};

inline std::atomic<uint64_t> g_group{0};
inline std::atomic<int> g_members{0};

inline uint64_t pack(float v, uint32_t serial)
{
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    return ((uint64_t) serial << 32) | bits;
}

inline Group read()
{
    const uint64_t w = g_group.load(std::memory_order_acquire);
    Group g;
    const uint32_t bits = (uint32_t) w;
    std::memcpy(&g.value, &bits, 4);
    g.serial = (uint32_t) (w >> 32);
    return g;
}

inline void publish(float v)
{
    uint64_t old = g_group.load(std::memory_order_relaxed);
    for (;;)
    {
        uint32_t serial = (uint32_t) (old >> 32) + 1;
        if (serial == 0) serial = 1;
        if (g_group.compare_exchange_weak(old, pack(v, serial), std::memory_order_acq_rel, std::memory_order_relaxed))
            return;
    }
}

// Instance lifetime (constructor / destructor).
inline void join() { g_members.fetch_add(1, std::memory_order_relaxed); }
inline void leave()
{
    if (g_members.fetch_sub(1, std::memory_order_acq_rel) == 1) g_group.store(0, std::memory_order_release);
}

inline bool near(float a, float b) { return std::fabs(a - b) <= kTolerance; }

// One instance's side of the link.
class VolumeLink
{
public:
    struct Action
    {
        bool publish = false;   // the caller calls link::publish(value)
        bool adopt = false;     // the caller sets Volume to value, tells the host, then calls adopted()
        float value = 0.0f;
    };

    // Take `own` as this instance's last seen value without acting on it (reset, the load hold).
    void baseline(float own) { lastOwn_ = own; }
    // This instance's state was loaded: publish its value at the next step.
    void markLoaded() { loaded_ = true; }

    Action step(bool linked, float own, Group g)
    {
        Action a;
        if (!linked)
        {
            lastOwn_ = own;
            loaded_ = false;   // (switched on later, it joins like any other: it adopts)
            return a;
        }
        if (loaded_ || !near(own, lastOwn_) || g.serial == 0)
        {
            loaded_ = false;
            lastOwn_ = own;
            a.publish = true;
            a.value = own;
            return a;
        }
        if (!near(own, g.value))
        {
            a.adopt = true;   // (until adopted() is called, the next step asks again)
            a.value = g.value;
        }
        return a;
    }

    // The adopted value as Volume reads back after set() (its normalised round trip).
    void adopted(float readBack) { lastOwn_ = readBack; }

private:
    float lastOwn_ = 0.0f;
    bool loaded_ = false;
};

} // namespace dtb::link
