// reader.h - reads one or more stereo pairs from the shared Overbridge ring and
// resamples them 48 kHz -> 44.1 kHz with ONE read position, so all pairs read by
// the same reader stay sample-aligned with each other.
//
// Clicks are avoided in three places:
//   - starting from silence (first block, after an underrun): fade in over kFadeFrames;
//   - a resync while playing (read position jumps): crossfade from the old position
//     to the new one over kFadeFrames (fade in instead if the old one is no longer
//     readable);
//   - a Source change: crossfade from the old pair to the new one at the same position.
// An underrun itself still cuts to silence: there is no data left to fade out with.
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
    static constexpr int kFadeFrames = 220;   // host frames, 5 ms at 44.1 kHz

    void prepare(int maxBlock) { maxBlock_ = maxBlock > 0 ? maxBlock : 512; reset(); }
    void reset()
    {
        synced_ = false;
        fade_ = 0.0f;
        xLeft_ = 0;
        for (int& s : prevSources_) s = -1;
    }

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
        if (pairs > kMaxPairs) pairs = kMaxPairs;
        const double target = targetFrames(extraMs);
        if (slot) slot->targetFrames.store((float) target, std::memory_order_relaxed);

        Model m;
        const float* ring = dtb::ring();
        if (state() != kStreaming || !ring || !model(m))
        {
            silent();
            return false;
        }

        const double now = nowSeconds();
        const double desired = m.frames + m.rate * (now - m.time) - target;
        const double nominal = m.rate / kHostRate;

        if (!synced_ || std::fabs(desired - readPos_) > kResyncFrames)
        {
            if (synced_ && fade_ > 0.0f) startCrossfade(readPos_, prevSources_, pairs);   // jump while playing
            else fade_ = 0.0f;                                                           // from silence
            readPos_ = desired;
            errAvg_ = 0.0;
            synced_ = true;
            if (slot) slot->resyncs.fetch_add(1, std::memory_order_relaxed);
        }
        else if (fade_ > 0.0f)
        {
            for (int p = 0; p < pairs; ++p)
                if (prevSources_[p] >= 0 && sources[p] != prevSources_[p])
                {
                    startCrossfade(readPos_, prevSources_, pairs);   // same position, old pairs
                    break;
                }
        }
        for (int p = 0; p < pairs; ++p) prevSources_[p] = sources[p];

        const double err = desired - readPos_;
        errAvg_ += (n / (kHostRate * 0.3)) * (err - errAvg_);
        double ratio = nominal * (1.0 + errAvg_ / kStreamRate);
        if (ratio < nominal * 0.995) ratio = nominal * 0.995;
        if (ratio > nominal * 1.005) ratio = nominal * 1.005;

        // Every frame we touch must be written and not yet overwritten.
        const uint64_t w = written();
        if (!readable(readPos_, n, ratio, w))
        {
            silent();
            if (slot) slot->underruns.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        if (xLeft_ > 0 && !readable(xPos_, n, ratio, w))
        {
            xLeft_ = 0;       // the old position is gone: fade in from silence instead
            fade_ = 0.0f;
        }

        const float fadeStep = 1.0f / kFadeFrames;
        double pos = readPos_;
        for (int i = 0; i < n; ++i)
        {
            if (fade_ < 1.0f) fade_ = fade_ + fadeStep < 1.0f ? fade_ + fadeStep : 1.0f;
            Taps t(ring, pos);
            float mixNew = fade_, mixOld = 0.0f;
            Taps x;
            if (xLeft_ > 0)
            {
                x = Taps(ring, xPos_);
                const float w0 = (float) xLeft_ / (kFadeFrames + 1);
                mixNew *= 1.0f - w0;
                mixOld = w0 * xGain_;
                xPos_ += ratio;
                --xLeft_;
            }
            for (int p = 0; p < pairs; ++p)
            {
                gains[p] += 0.002f * (targetGains[p] - gains[p]);
                const int ch = sources[p] * 2;
                float l = t.read(ch) * mixNew;
                float r = t.read(ch + 1) * mixNew;
                if (mixOld > 0.0f)
                {
                    const int xc = xSources_[p] * 2;
                    l += x.read(xc) * mixOld;
                    r += x.read(xc + 1) * mixOld;
                }
                outs[2 * p][i]     = l * gains[p];
                outs[2 * p + 1][i] = r * gains[p];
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

    // The four Hermite taps around a read position, one frame of all channels each.
    struct Taps
    {
        Taps() = default;
        Taps(const float* ring, double pos)
        {
            const uint64_t i0 = (uint64_t) pos;
            f = (float) (pos - (double) i0);
            a = ring + ((i0 - 1) & (kRingFrames - 1)) * kChannels;
            b = ring + ((i0)     & (kRingFrames - 1)) * kChannels;
            c = ring + ((i0 + 1) & (kRingFrames - 1)) * kChannels;
            d = ring + ((i0 + 2) & (kRingFrames - 1)) * kChannels;
        }
        float read(int ch) const { return hermite(a[ch], b[ch], c[ch], d[ch], f); }
        const float *a = nullptr, *b = nullptr, *c = nullptr, *d = nullptr;
        float f = 0.0f;
    };

    static float hermite(float ym1, float y0, float y1, float y2, float f)
    {
        const float c1 = 0.5f * (y1 - ym1);
        const float c2 = ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
        const float c3 = 0.5f * (y2 - ym1) + 1.5f * (y0 - y1);
        return ((c3 * f + c2) * f + c1) * f + y0;
    }

    static bool readable(double pos, int n, double ratio, uint64_t w)
    {
        const double last = pos + (n - 1) * ratio + 2.0;
        return pos >= 1.0 && last < (double) w && pos - 1.0 >= (double) w - (kRingFrames - 64);
    }

    void startCrossfade(double fromPos, const int* fromSources, int pairs)
    {
        xPos_ = fromPos;
        for (int p = 0; p < pairs; ++p) xSources_[p] = fromSources[p] >= 0 ? fromSources[p] : 0;
        xLeft_ = kFadeFrames;
        xGain_ = fade_;   // the old voice leaves at the level it had (mid fade-in, too) ...
        fade_ = 1.0f;     // ... and the new one comes in through the crossfade alone
    }

    // Nothing played this block: the next audible block starts with a fade-in.
    void silent()
    {
        synced_ = false;
        fade_ = 0.0f;
        xLeft_ = 0;
    }

    int maxBlock_ = 512;
    bool synced_ = false;
    double readPos_ = 0.0;
    double errAvg_ = 0.0;
    float fade_ = 0.0f;                // fade-in envelope, 0..1
    int prevSources_[kMaxPairs] = {};  // the pairs played last block (-1: none yet)
    int xSources_[kMaxPairs] = {};     // crossfade: the old pairs ...
    double xPos_ = 0.0;                // ... the old read position ...
    int xLeft_ = 0;                    // ... frames left (0: no crossfade) ...
    float xGain_ = 1.0f;               // ... and its level when the crossfade began
};

} // namespace dtb
