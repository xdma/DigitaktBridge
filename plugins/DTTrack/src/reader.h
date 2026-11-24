// reader.h - reads one or more stereo pairs from the shared Overbridge ring and
// resamples them 48 kHz -> 44.1 kHz with ONE read position, so all pairs read by
// the same reader stay sample-aligned with each other.
//
// Audio-thread only (process()), except prepare()/reset().
#pragma once

#include "bridge.h"

#include <cmath>
#include <cstdint>

namespace dtb {

class StreamReader
{
public:
    static constexpr int kMaxPairs = 16;

    void prepare(int maxBlock) { maxBlock_ = maxBlock > 0 ? maxBlock : 512; synced_ = false; }
    void reset() { synced_ = false; }

    // Stream frames kept between the read position and "now":
    // one USB delivery + one host block (in stream frames) + 1 ms + extraMs.
    double targetFrames(float extraMs) const
    {
        return kBurstFrames + maxBlock_ * (kStreamRate / kHostRate) + 48.0 + extraMs * 48.0;
    }

    // sources[p]: Overbridge pair index for output pair p. outs[2p], outs[2p+1]: L/R buffers
    // (already zeroed). gains[p]: smoothed gain state, updated toward targetGains[p].
    // Returns false (outputs left silent) when there is nothing to play.
    bool process(InstanceStats* slot, const int* sources, int pairs, float* const* outs, int n,
                 float extraMs, float* gains, const float* targetGains)
    {
        const double target = targetFrames(extraMs);
        if (slot) slot->targetFrames.store((float) target, std::memory_order_relaxed);

        Model m;
        const float* ring = dtb::ring();
        if (state() != kStreaming || !ring || !model(m))
        {
            synced_ = false;
            return false;
        }

        const double now = nowSeconds();
        const double desired = m.frames + m.rate * (now - m.time) - target;
        const double nominal = m.rate / kHostRate;

        if (!synced_ || std::fabs(desired - readPos_) > kResyncFrames)
        {
            readPos_ = desired;
            errAvg_ = 0.0;
            synced_ = true;
            if (slot) slot->resyncs.fetch_add(1, std::memory_order_relaxed);
        }

        const double err = desired - readPos_;
        errAvg_ += (n / (kHostRate * 0.3)) * (err - errAvg_);
        double ratio = nominal * (1.0 + errAvg_ / kStreamRate);
        if (ratio < nominal * 0.995) ratio = nominal * 0.995;
        if (ratio > nominal * 1.005) ratio = nominal * 1.005;

        const uint64_t w = written();
        const double last = readPos_ + (n - 1) * ratio + 2.0;
        if (readPos_ < 1.0 || last >= (double) w || readPos_ - 1.0 < (double) w - (kRingFrames - 64))
        {
            synced_ = false;
            if (slot) slot->underruns.fetch_add(1, std::memory_order_relaxed);
            return false;
        }

        if (pairs > kMaxPairs) pairs = kMaxPairs;
        double pos = readPos_;
        for (int i = 0; i < n; ++i)
        {
            const uint64_t i0 = (uint64_t) pos;
            const float f = (float) (pos - (double) i0);
            const float* a = ring + ((i0 - 1) & (kRingFrames - 1)) * kChannels;
            const float* b = ring + ((i0)     & (kRingFrames - 1)) * kChannels;
            const float* c = ring + ((i0 + 1) & (kRingFrames - 1)) * kChannels;
            const float* d = ring + ((i0 + 2) & (kRingFrames - 1)) * kChannels;
            for (int p = 0; p < pairs; ++p)
            {
                const int ch = sources[p] * 2;
                gains[p] += 0.002f * (targetGains[p] - gains[p]);
                outs[2 * p][i]     = hermite(a[ch], b[ch], c[ch], d[ch], f) * gains[p];
                outs[2 * p + 1][i] = hermite(a[ch + 1], b[ch + 1], c[ch + 1], d[ch + 1], f) * gains[p];
            }
            pos += ratio;
        }
        readPos_ = pos;

        if (slot)
        {
            slot->lagFrames.store((float) ((double) w - readPos_), std::memory_order_relaxed);
            slot->ratio.store(ratio, std::memory_order_relaxed);
        }
        return true;
    }

private:
    static constexpr double kHostRate = 44100.0;
    static constexpr double kResyncFrames = 2400.0;   // 50 ms off target: jump instead of steering

    static float hermite(float ym1, float y0, float y1, float y2, float f)
    {
        const float c1 = 0.5f * (y1 - ym1);
        const float c2 = ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
        const float c3 = 0.5f * (y2 - ym1) + 1.5f * (y0 - y1);
        return ((c3 * f + c2) * f + c1) * f + y0;
    }

    int maxBlock_ = 512;
    bool synced_ = false;
    double readPos_ = 0.0;
    double errAvg_ = 0.0;
};

} // namespace dtb
