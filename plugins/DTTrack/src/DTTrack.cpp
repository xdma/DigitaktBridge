// DT Track - one Digitakt II track, live over USB (Overbridge), on an MPC track.
//
// Put one instance on a plugin track for each Digitakt track you want, pick the
// Source, and add any MPC insert effects after it. All instances share one USB
// connection (bridge.h); each reads its own stereo pair.
//
// Signal flow per instance:
//   shared 48 kHz ring (all 42 Overbridge channels)
//     -> read position steered to "stream now - Latency"
//     -> 4-point Hermite resampling 48 kHz -> 44.1 kHz, ratio follows the
//        Digitakt clock (drift is tracked, not assumed)
//     -> volume -> outputs 1/2
//
// Parameters:
//   Volume   output gain (dB). Parameter 0, so the MPC's load-time nudge is harmless.
//   Source   which Overbridge pair to play: Main, Track 1-16, Delay, Reverb, Chorus, Input.
//   Extra    safety latency on top of the automatic minimum (ms). Raise it if you hear clicks.
//
// MIDI is ignored. Licence: GPL-3.0-or-later (uses Overwitch).

#include "mpc_plugin.h"
#include "bridge.h"

#include <cmath>

namespace {

enum ParamIndex
{
    kVolume = 0,
    kSource,
    kExtra,
    kNumParams
};

constexpr double kHostRate = 44100.0;
constexpr double kResyncFrames = 2400.0;  // 50 ms off target: jump instead of steering

inline float hermite(float ym1, float y0, float y1, float y2, float f)
{
    const float c1 = 0.5f * (y1 - ym1);
    const float c2 = ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
    const float c3 = 0.5f * (y2 - ym1) + 1.5f * (y0 - y1);
    return ((c3 * f + c2) * f + c1) * f + y0;
}

} // namespace

class DTTrack : public mpc::Plugin
{
public:
    DTTrack() : mpc::Plugin(makeInfo())
    {
        addParam(mpc::floatParam("volume", "Volume", -40.0f, 6.0f, 0.0f, "dB", 1));
        std::vector<std::string> sources;
        for (int i = 0; i < dtb::kNumSources; ++i) sources.push_back(dtb::sourceName(i));
        addParam(mpc::choiceParam("source", "Source", sources, 1));
        addParam(mpc::floatParam("extra", "Extra", 0.0f, 20.0f, 2.0f, "ms", 1));

        addProgram("Track 1", {0, 1, 2});
        addProgram("Main", {0, 0, 2});

        slot_ = dtb::acquire();
    }

    ~DTTrack() override { dtb::release(slot_); }

    void prepare(double sampleRate, int maxBlockSize) override
    {
        (void) sampleRate;   // the MPC runs at 44.1 kHz; the ratio below uses kHostRate
        maxBlock_ = maxBlockSize > 0 ? maxBlockSize : 512;
        reset();
    }

    void reset() override
    {
        synced_ = false;
        gain_ = dbToGain(get(kVolume));
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int n = ctx.numFrames;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : nullptr;
        const int source = mpc::clamp(getInt(kSource), 0, dtb::kNumSources - 1);
        const double target = targetFrames();

        if (slot_)
        {
            slot_->source.store(source, std::memory_order_relaxed);
            slot_->targetFrames.store((float) target, std::memory_order_relaxed);
            slot_->samplePos.store(ctx.transport.samplePos, std::memory_order_relaxed);
            slot_->blocks.fetch_add(1, std::memory_order_relaxed);
            slot_->blockFrames.store(n, std::memory_order_relaxed);
        }

        dtb::Model m;
        const float* ring = dtb::ring();
        if (dtb::state() != dtb::kStreaming || !ring || !dtb::model(m))
        {
            synced_ = false;
            return;   // outputs are already silent
        }

        // Where the stream is "now", minus the latency we keep in hand.
        const double now = dtb::nowSeconds();
        const double desired = m.frames + m.rate * (now - m.time) - target;
        const double nominal = m.rate / kHostRate;

        if (!synced_ || std::fabs(desired - readPos_) > kResyncFrames)
        {
            readPos_ = desired;
            errAvg_ = 0.0;
            synced_ = true;
            if (slot_) slot_->resyncs.fetch_add(1, std::memory_order_relaxed);
        }

        // Steer gently toward the target: smooth the error (~0.3 s), correct it over ~1 s.
        const double err = desired - readPos_;
        errAvg_ += (n / (kHostRate * 0.3)) * (err - errAvg_);
        double ratio = nominal * (1.0 + errAvg_ / dtb::kStreamRate);
        ratio = mpc::clamp(ratio, nominal * 0.995, nominal * 1.005);

        // Every frame we touch must be written and not yet overwritten.
        const uint64_t w = dtb::written();
        const double last = readPos_ + (n - 1) * ratio + 2.0;
        if (readPos_ < 1.0 || last >= (double) w || readPos_ - 1.0 < (double) w - (dtb::kRingFrames - 64))
        {
            synced_ = false;
            if (slot_) slot_->underruns.fetch_add(1, std::memory_order_relaxed);
            return;
        }

        const int ch = source * 2;
        const float targetGain = dbToGain(get(kVolume));
        double pos = readPos_;
        for (int i = 0; i < n; ++i)
        {
            const uint64_t i0 = (uint64_t) pos;
            const float f = (float) (pos - (double) i0);
            const float* a = ring + ((i0 - 1) & (dtb::kRingFrames - 1)) * dtb::kChannels + ch;
            const float* b = ring + ((i0)     & (dtb::kRingFrames - 1)) * dtb::kChannels + ch;
            const float* c = ring + ((i0 + 1) & (dtb::kRingFrames - 1)) * dtb::kChannels + ch;
            const float* d = ring + ((i0 + 2) & (dtb::kRingFrames - 1)) * dtb::kChannels + ch;
            gain_ += 0.002f * (targetGain - gain_);
            const float l = hermite(a[0], b[0], c[0], d[0], f) * gain_;
            const float r = hermite(a[1], b[1], c[1], d[1], f) * gain_;
            outL[i] = l;
            if (outR) outR[i] = r;
            pos += ratio;
        }
        readPos_ = pos;

        if (slot_)
        {
            slot_->lagFrames.store((float) ((double) w - readPos_), std::memory_order_relaxed);
            slot_->ratio.store(ratio, std::memory_order_relaxed);
        }
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "DT Track";
        info.vendor       = "Shostak";
        info.uniqueId     = MPC_FOURCC(kUid[0], kUid[1], kUid[2], kUid[3]);
        info.version      = 1000;
        info.isInstrument = true;
        info.numInputs    = 0;
        info.numOutputs   = 2;
        info.tailSamples  = 0;
        return info;
    }

    static constexpr char kUid[5] = "SnVB";

    static float dbToGain(float dB) { return dB <= -40.0f ? 0.0f : std::pow(10.0f, dB / 20.0f); }

    // Frames of the 48 kHz stream kept between the read position and "now":
    // one USB delivery + one host block (in stream frames) + 1 ms + Extra.
    double targetFrames() const
    {
        return dtb::kBurstFrames + maxBlock_ * (dtb::kStreamRate / kHostRate) + 48.0 + get(kExtra) * 48.0;
    }

    dtb::InstanceStats* slot_ = nullptr;
    int maxBlock_ = 512;
    bool synced_ = false;
    double readPos_ = 0.0;
    double errAvg_ = 0.0;
    float gain_ = 1.0f;
};

MPC_PLUGIN_ENTRY(DTTrack)
