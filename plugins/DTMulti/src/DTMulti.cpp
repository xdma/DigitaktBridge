// DT Multi - PROBE: one plugin, several Digitakt II tracks on separate output pairs.
//
// Tests the "one plugin, many outputs" idea before building it for 16 tracks.
// Outputs 1-2 play Source A, outputs 3-4 play Source B. On the MPC each output
// pair can be routed to its own mixer channel (submix), where MPC effects go.
//
// One StreamReader per pair; the shared read timeline keeps them sample-aligned.
// Do not load DT Track and DT Multi at the same time: each has its own USB
// connection and only one can own the Digitakt.
//
// Licence: GPL-3.0-or-later (uses Overwitch).

#include "mpc_plugin.h"
#include "bridge.h"
#include "reader.h"

#include <cmath>

namespace {

enum ParamIndex
{
    kVolume = 0,
    kSourceA,
    kSourceB,
    kExtra,
    kNumParams
};

constexpr int kPairs = 2;

float dbToGain(float dB) { return dB <= -40.0f ? 0.0f : std::pow(10.0f, dB / 20.0f); }

} // namespace

class DTMulti : public mpc::Plugin
{
public:
    DTMulti() : mpc::Plugin(makeInfo())
    {
        std::vector<std::string> sources;
        for (int i = 0; i < dtb::kNumSources; ++i) sources.push_back(dtb::sourceName(i));
        addParam(mpc::floatParam("volume", "Volume", -40.0f, 6.0f, 0.0f, "dB", 1));
        addParam(mpc::choiceParam("sourceA", "Out 1-2", sources, 1));
        addParam(mpc::choiceParam("sourceB", "Out 3-4", sources, 2));
        addParam(mpc::floatParam("extra", "Extra", 0.0f, 20.0f, 4.0f, "ms", 1));
        addProgram("Track 1 + 2", {0, 1, 2, 4});
        slot_ = dtb::acquire();
    }

    ~DTMulti() override { dtb::release(slot_); }

    void prepare(double, int maxBlockSize) override
    {
        for (dtb::StreamReader& r : readers_) r.prepare(maxBlockSize);
        reset();
    }

    void reset() override
    {
        for (dtb::StreamReader& r : readers_) r.reset();
        for (float& g : gains_) g = dbToGain(get(kVolume));
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int pairs = ctx.numOutputs / 2 < kPairs ? ctx.numOutputs / 2 : kPairs;
        if (pairs < 1) return;
        int sources[kPairs] = {
            mpc::clamp(getInt(kSourceA), 0, dtb::kNumSources - 1),
            mpc::clamp(getInt(kSourceB), 0, dtb::kNumSources - 1)};
        const float g = dbToGain(get(kVolume));

        if (slot_)
        {
            slot_->sourceMask.store((1u << sources[0]) | (1u << sources[1]), std::memory_order_relaxed);
            slot_->blocks.fetch_add(1, std::memory_order_relaxed);
            slot_->blockFrames.store(ctx.numFrames, std::memory_order_relaxed);
        }
        // One reader per output pair; the shared timeline keeps them sample-aligned. Only the first
        // counts into the slot's statistics.
        for (int p = 0; p < pairs; ++p)
            readers_[p].process(p == 0 ? slot_ : nullptr, 1u << sources[p], ctx.outputs[2 * p], ctx.outputs[2 * p + 1],
                                ctx.numFrames, get(kExtra), &gains_[p], g);
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "DT Multi";
        info.vendor       = "Shostak";
        info.uniqueId     = MPC_FOURCC('D', 't', 'M', 'x');
        info.version      = 1000;
        info.isInstrument = true;
        info.numInputs    = 0;
        info.numOutputs   = 2 * kPairs;
        info.tailSamples  = 0;
        return info;
    }

    dtb::InstanceStats* slot_ = nullptr;
    dtb::StreamReader readers_[kPairs];
    float gains_[kPairs] = {1.0f, 1.0f};
};

MPC_PLUGIN_ENTRY(DTMulti)
