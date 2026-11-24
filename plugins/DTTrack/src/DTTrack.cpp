// DT Track - one Digitakt II track, live over USB (Overbridge), on an MPC track.
//
// Put one instance on a plugin track for each Digitakt track you want, pick the
// Source, and add any MPC insert effects after it. All instances share one USB
// connection (bridge.h); each reads its own stereo pair.
//
// Signal flow per instance:
//   shared 48 kHz ring (all 42 Overbridge channels)
//     -> StreamReader (reader.h): read position steered to "stream now - Latency",
//        4-point Hermite resampling 48 kHz -> 44.1 kHz, ratio follows the
//        Digitakt clock (drift is tracked, not assumed), fades
//     -> volume -> outputs 1/2
//
// Parameters:
//   Volume   output gain (dB). Parameter 0, so the MPC's load-time nudge is harmless.
//   Source   which Overbridge pair to play: Main, Track 1-16, Delay, Reverb, Chorus, Input.
//   Extra    safety latency on top of the automatic minimum (ms). Raise it if you hear clicks.
//   Transpose  semitones added to notes from the MPC track (60 = the sample's own pitch).
//
// Starts, resyncs and Source changes fade or crossfade over 5 ms (reader.h).
// MIDI: notes from the MPC track play the Digitakt track (channel = track number,
// shifted by Transpose), sent straight to the Digitakt over USB MIDI (midi.h, notes.h).
// Licence: GPL-3.0-or-later (uses Overwitch).

#include "mpc_plugin.h"
#include "bridge.h"
#include "reader.h"
#include "midi.h"
#include "notes.h"

#include <cmath>

namespace {

enum ParamIndex
{
    kVolume = 0,
    kSource,
    kExtra,
    kTranspose,
#ifdef DTTRACK_TEST_INVERT
    kInvert,   // test builds only (build.py --define DTTRACK_TEST_INVERT=1): the null test on the MPC
#endif
    kNumParams
};

constexpr float kDefaultExtraMs = 4.0f;   // margin to underruns was only 2.5-3 ms at 2 ms

float dbToGain(float dB) { return dB <= -40.0f ? 0.0f : std::pow(10.0f, dB / 20.0f); }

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
        addParam(mpc::floatParam("extra", "Extra", 0.0f, 20.0f, kDefaultExtraMs, "ms", 1));
        addParam(mpc::intParam("transpose", "Transpose", -36, 36, 0, "st"));
#ifdef DTTRACK_TEST_INVERT
        addParam(mpc::boolParam("invert", "Invert", false));
#endif

        addProgram("Track 1", {0, 1, kDefaultExtraMs, 0});
        addProgram("Main", {0, 0, kDefaultExtraMs, 0});

        slot_ = dtb::acquire();
        midi_ = dtb::midi::acquire();
    }

    ~DTTrack() override
    {
        PortSink sink{midi_};
        notes_.allOff(sink);   // (the host no longer processes: this thread may use the port)
        dtb::midi::release(midi_);
        dtb::release(slot_);
    }

    void prepare(double sampleRate, int maxBlockSize) override
    {
        (void) sampleRate;   // the MPC runs at 44.1 kHz; the reader assumes it
        reader_.prepare(maxBlockSize);
        reset();
    }

    void reset() override
    {
        reader_.reset();
        gain_ = dbToGain(get(kVolume));
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int n = ctx.numFrames;
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : outL;   // (mono host: L gets R)
        const int source = mpc::clamp(getInt(kSource), 0, dtb::kNumSources - 1);

        if (slot_)
        {
            slot_->source.store(source, std::memory_order_relaxed);
            slot_->samplePos.store(ctx.transport.samplePos, std::memory_order_relaxed);
            slot_->blocks.fetch_add(1, std::memory_order_relaxed);
            slot_->blockFrames.store(n, std::memory_order_relaxed);
        }

        // Notes from the MPC track to the Digitakt track this instance plays.
        const int channel = source >= 1 && source <= 16 ? source - 1 : -1;
        if (midi_) midi_->setChannel(channel);
        PortSink sink{midi_};
        notes_.update(channel, getInt(kTranspose), ctx.transport.valid && ctx.transport.playing, sink);
        for (int i = 0; i < ctx.numMidiEvents; ++i)
        {
            const mpc::MidiEvent& e = ctx.midi[i];
            notes_.event(e.data[0], e.data[1], e.data[2], sink);
        }

        float* outs[2] = {outL, outR};
        float targetGain = dbToGain(get(kVolume));
#ifdef DTTRACK_TEST_INVERT
        if (getBool(kInvert)) targetGain = -targetGain;
#endif
        reader_.process(slot_, &source, 1, outs, n, get(kExtra), &gain_, &targetGain);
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

    // NoteRouter's sink: the instance's MIDI port (none: notes go nowhere).
    struct PortSink
    {
        dtb::midi::Port* port;
        bool on(int ch, int n, int v) { return port && port->noteOn(ch, n, v); }
        bool off(int ch, int n) { return port && port->noteOff(ch, n); }
    };

    dtb::InstanceStats* slot_ = nullptr;
    dtb::midi::Port* midi_ = nullptr;   // nullptr: all MIDI ports taken (32 instances)
    dtb::NoteRouter notes_;
    dtb::StreamReader reader_;
    float gain_ = 1.0f;
};

MPC_PLUGIN_ENTRY(DTTrack)
