// take_mix.h - what the recorder writes for one instance: the sum of its Overbridge pairs, read
// straight from the shared 48 kHz ring by stream frame (no resampling), times its gain.
//
// Like the reader (reader.h), a pair turned on or off fades over 5 ms (kFadeFrames at 48 kHz), and the
// gain is smoothed (the reader's 0.002 per 44.1 kHz frame, rescaled to 48 kHz).
// Recorder thread only.
#pragma once

#include "bridge.h"

#include <cstdint>

namespace dtb::rec {

class TakeMix
{
public:
    static constexpr int kFadeFrames = 240;        // 5 ms at 48 kHz
    static constexpr float kGainStep = 0.0018f;

    // At a take's start: weights and gain take their values at once.
    void start(uint32_t mask, float gain)
    {
        for (int s = 0; s < kNumSources; ++s) w_[s] = (mask >> s) & 1u ? 1.0f : 0.0f;
        gain_ = gain;
    }

    // Stream frames from..from+frames of `ring` (kRingFrames * kChannels, interleaved) into outLR.
    void mix(const float* ring, uint64_t from, int frames, uint32_t mask, float targetGain, float* outLR)
    {
        int active[kNumSources];
        int na = 0;
        bool moving = false;
        for (int s = 0; s < kNumSources; ++s)
        {
            const float target = (mask >> s) & 1u ? 1.0f : 0.0f;
            if (target > 0.0f || w_[s] > 0.0f) active[na++] = s;
            moving = moving || w_[s] != target;
        }
        const float step = 1.0f / kFadeFrames;
        for (int i = 0; i < frames; ++i)
        {
            if (moving)
            {
                moving = false;
                for (int k = 0; k < na; ++k)
                {
                    float& w = w_[active[k]];
                    if ((mask >> active[k]) & 1u) w = w + step < 1.0f ? w + step : 1.0f;
                    else w = w - step > 0.0f ? w - step : 0.0f;
                    moving = moving || (w != 0.0f && w != 1.0f);
                }
            }
            gain_ += kGainStep * (targetGain - gain_);
            const float* fr = ring + ((from + (uint64_t) i) & (kRingFrames - 1)) * kChannels;
            float l = 0.0f, r = 0.0f;
            for (int k = 0; k < na; ++k)
            {
                const int ch = active[k] * 2;
                l += w_[active[k]] * fr[ch];
                r += w_[active[k]] * fr[ch + 1];
            }
            outLR[2 * i] = l * gain_;
            outLR[2 * i + 1] = r * gain_;
        }
    }

private:
    float w_[kNumSources] = {};
    float gain_ = 1.0f;
};

} // namespace dtb::rec
