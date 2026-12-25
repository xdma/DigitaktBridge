// reader.h - reads the sum of a set of stereo pairs from one unit's Overbridge ring (bridge.h) and
// resamples it 48 kHz -> 44.1 kHz. The read position comes from the unit's
// timeline (timeline.h), so every reader of that unit, in every instance, reads the same stream
// frame at the same host sample: pairs are sample-aligned within and across instances.
// The latency kept is the largest any instance asks for (its Extra).
//
// Clicks are avoided in four places:
//   - starting from silence (first block, after an underrun): fade in over kFadeFrames;
//   - a resync while playing (read position jumps): crossfade from the old position
//     to the new one over kFadeFrames (fade in instead if the old one is no longer
//     readable);
//   - a pair turned on or off: its own weight fades in or out over kFadeFrames at the same
//     position (the others keep playing);
//   - another unit: the pairs fade out on the old one first, then fade in on the new one.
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
    static constexpr int kFadeFrames = 220;   // host frames, 5 ms at 44.1 kHz

    void prepare(int maxBlock) { maxBlock_ = maxBlock > 0 ? maxBlock : 512; reset(); }
    void reset()
    {
        playing_ = false;
        lastPosValid_ = false;
        cursor_ = TimelineCursor();
        model_ = Model();
        fade_ = 0.0f;
        xLeft_ = 0;
        for (float& w : w_) w = 0.0f;
    }

    // Stream frames kept between the read position and "now":
    // one USB delivery + one host block (in stream frames) + 1 ms + extraMs.
    double targetFrames(float extraMs) const
    {
        return kBurstFrames + maxBlock_ * (kStreamRate / kHostRate) + 48.0 + extraMs * 48.0;
    }

    // One stereo output: the sum of the pairs whose bit is set in `mask` (bit s = Overbridge pair s),
    // each with its own weight that fades in or out over kFadeFrames when its bit changes. outL/outR
    // are already zeroed. gain: smoothed gain state, moved toward targetGain. The shared timeline is
    // stepped every block, also with an empty mask, so a reader never loses its place in the cycle.
    // wantUnit: the unit to play (-1: none, silence). A new one is taken once the old one has faded out,
    // at once if it no longer streams. Returns false (outputs left silent) when there is nothing to play.
    bool process(int wantUnit, InstanceStats* slot, uint32_t mask, float* outL, float* outR, int n,
                 float extraMs, float* gain, float targetGain)
    {
        mask &= (1u << kNumSources) - 1;
        if (wantUnit != unit_)
        {
            if (playing_ && state(unit_) == kStreaming)
                mask = 0;
            else
            {
                reset();
                unit_ = wantUnit;
            }
        }
        lastPosValid_ = false;
        const double own = targetFrames(extraMs);
        if (slot) slot->targetFrames.store((float) own, std::memory_order_relaxed);

        const float* ring = dtb::ring(unit_);
        if (unit_ < 0 || state(unit_) != kStreaming || !ring)
        {
            if (unit_ >= 0) timeline(unit_).invalidate();
            model_ = Model();   // (a reconnect starts a new model: never reuse the old one)
            silent();
            return false;
        }
        Timeline& tl = timeline(unit_);
        Model m;
        if (model(unit_, m)) model_ = m;   // (a read that lost to the writer: the last good model will do)
        else if (model_.rate <= 0.0) { silent(); return false; }

        // This block's place on the shared timeline.
        const double now = nowSeconds();
        const uint64_t w = written(unit_);
        const double streamNow = model_.frames + model_.rate * (now - model_.time);
        TimelineStep st;
        if (!tl.step(cursor_, n, now, streamNow, sharedTarget(own), model_.rate / kHostRate,
                     (double) w - (kRingFrames - 64), (double) w, st))
        {
            if (!playing_) { silent(); return false; }
            st.pos = nextPos_;          // lock busy: carry on from our own last block
            st.ratio = lastRatio_;
            st.time = now;
            st.jumped = false;
        }
        if (st.jumped && slot) slot->resyncs.fetch_add(1, std::memory_order_relaxed);
        lastPos_ = st.pos;          // (the recorder's clock: this block's place in the stream)
        lastPosValid_ = true;

        // Starting from silence, the weights take their targets at once (the start fade does the fading).
        if (!playing_)
            for (int s = 0; s < kNumSources; ++s) w_[s] = (mask >> s) & 1u ? 1.0f : 0.0f;
        int active[kNumSources];
        int na = 0;
        bool moving = false;
        for (int s = 0; s < kNumSources; ++s)
        {
            const float target = (mask >> s) & 1u ? 1.0f : 0.0f;
            if (target > 0.0f || w_[s] > 0.0f) active[na++] = s;
            moving = moving || w_[s] != target;
        }
        if (na == 0)
        {
            quiet();   // nothing on and nothing fading: silent, but still in step with the timeline
            return false;
        }

        // Continuity with what this instance played last block.
        const bool continuous = playing_ && std::fabs(st.pos - nextPos_) < 1.0;
        continuousBlocks_ = continuous ? continuousBlocks_ + 1 : 0;
        if (playing_ && !continuous && fade_ > 0.0f)
            startCrossfade(nextPos_);   // the read position moved under us
        else if (!playing_)
            fade_ = 0.0f;               // from silence

        // Every frame we touch must be written and not yet overwritten.
        const double ratio = st.ratio;
        if (!readable(st.pos, n, ratio, w))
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
        for (int i = 0; i < n; ++i)
        {
            if (fade_ < 1.0f) fade_ = fade_ + fadeStep < 1.0f ? fade_ + fadeStep : 1.0f;
            if (moving)
            {
                moving = false;
                for (int k = 0; k < na; ++k)
                {
                    const int s = active[k];
                    float& ws = w_[s];
                    if ((mask >> s) & 1u) ws = ws + fadeStep < 1.0f ? ws + fadeStep : 1.0f;
                    else ws = ws - fadeStep > 0.0f ? ws - fadeStep : 0.0f;
                    moving = moving || (ws != 0.0f && ws != 1.0f);
                }
            }
            Taps t(ring, st.pos + i * ratio);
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
            float l, r;
            t.sum(active, na, w_, l, r);
            l *= mixNew;
            r *= mixNew;
            if (mixOld > 0.0f)
            {
                float xl, xr;
                x.sum(active, na, w_, xl, xr);
                l += xl * mixOld;
                r += xr * mixOld;
            }
            *gain += 0.002f * (targetGain - *gain);
            outL[i] = l * *gain;
            outR[i] = r * *gain;
        }
        nextPos_ = st.pos + n * ratio;
        lastRatio_ = ratio;
        playing_ = true;

        if (slot)
        {
            slot->lagFrames.store((float) ((double) w - nextPos_), std::memory_order_relaxed);
            slot->ratio.store(ratio, std::memory_order_relaxed);
        }
        return true;
    }

    // The stream frame of the last block's first host frame, valid when that block stepped the shared
    // timeline while streaming (also with nothing to play). The recorder cuts takes there (recorder.h).
    double lastPos() const { return lastPos_; }
    bool lastPosValid() const { return lastPosValid_; }
    int unit() const { return unit_; }   // the unit that block read (the old one while it fades out)

    // Blocks in a row that continued exactly where the previous one ended (tests, status).
    int debugContinuousBlocks() const { return continuousBlocks_; }

private:
    static constexpr double kHostRate = 44100.0;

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
        // The weighted sum of pairs active[0..na) (L and R): taps summed first, one Hermite per side
        // (Hermite is linear in its taps).
        void sum(const int* active, int na, const float* w, float& l, float& r) const
        {
            float al = 0, bl = 0, cl = 0, dl = 0, ar = 0, br = 0, cr = 0, dr = 0;
            for (int k = 0; k < na; ++k)
            {
                const int ch = active[k] * 2;
                const float g = w[active[k]];
                al += g * a[ch]; bl += g * b[ch]; cl += g * c[ch]; dl += g * d[ch];
                ar += g * a[ch + 1]; br += g * b[ch + 1]; cr += g * c[ch + 1]; dr += g * d[ch + 1];
            }
            l = hermite(al, bl, cl, dl, f);
            r = hermite(ar, br, cr, dr, f);
        }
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

    void startCrossfade(double fromPos)
    {
        xPos_ = fromPos;
        xLeft_ = kFadeFrames;
        xGain_ = fade_;   // the old voice leaves at the level it had (mid fade-in, too) ...
        fade_ = 1.0f;     // ... and the new one comes in through the crossfade alone
    }

    // Nothing played this block: the next audible block starts with a fade-in.
    void silent()
    {
        cursor_.steady = false;
        quiet();
    }

    // Nothing to play, but this block did step the timeline: stay in step with it.
    void quiet()
    {
        playing_ = false;
        fade_ = 0.0f;
        xLeft_ = 0;
    }

    int maxBlock_ = 512;
    int unit_ = -1;
    double lastPos_ = 0.0;
    bool lastPosValid_ = false;
    int continuousBlocks_ = 0;
    Model model_;             // the last good write-position model
    TimelineCursor cursor_;
    bool playing_ = false;    // the last block played audio ...
    double nextPos_ = 0.0;    // ... and this is where it would continue ...
    double lastRatio_ = 0.0;  // ... at this ratio
    float fade_ = 0.0f;                // fade-in envelope, 0..1
    float w_[kNumSources] = {};        // each pair's weight, 0..1
    double xPos_ = 0.0;                // crossfade: the old read position ...
    int xLeft_ = 0;                    // ... frames left (0: no crossfade) ...
    float xGain_ = 1.0f;               // ... and its level when the crossfade began
};

} // namespace dtb
