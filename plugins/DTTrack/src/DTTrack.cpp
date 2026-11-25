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
//   Mute, SOUND and LFO controls (cc_params.h): sent to the Digitakt track as CCs when turned,
//            never on load; turning the Digitakt's own encoders moves them too.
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
#include "cc_params.h"
#include "views.h"

#include <cmath>
#include <cstdio>

namespace {

enum ParamIndex
{
    kVolume = 0,
    kSource,
    kExtra,
    kTranspose,
    kFirstCc,                                     // the legacy Digitakt controls (cc_params.h), in table order
    kStatus = kFirstCc + dtb::cc::kLegacyCount,   // display only: the connection, as text (statusText)
    kSample,              // display only: the track's sample name
    kRead,                // MAIN's Read button: every change reads the sample names again
    kFirstLfo3,           // the controls after cc::kLegacyCount (LFO3), in table order
    kAfterControls = kFirstLfo3 + dtb::cc::kCount - dtb::cc::kLegacyCount,
    kFirstFrame = kAfterControls,   // hidden: the pictures' frames (views.h), SrcView..Lfo3View
    kAfterFrames = kFirstFrame + dtb::views::kFrameParams,
#ifdef DTTRACK_TEST_INVERT
    kInvert,              // test builds only (build.py --define DTTRACK_TEST_INVERT=1): the null test on the MPC
#endif
    kNumParams
};

// What the status line says (kStatus's value).
enum StatusCode : int
{
    kStStopped = 0, kStSearching, kStStarting, kStUsbError, kStConnected, kStNoMidi, kStAudioOnly, kNumStatus
};
const char* statusText(int code)
{
    static const char* kText[kNumStatus] = {
        "Not running",
        "Looking for the Digitakt (USB)",
        "Starting Overbridge...",
        "USB error: replug the Digitakt",
        "Connected",
        "Connected, MIDI port not found",
        "Connected (audio only)",
    };
    return code >= 0 && code < kNumStatus ? kText[code] : " ";
}

constexpr float kDefaultExtraMs = 4.0f;
constexpr int kMaxNotifications = 24;     // parameter changes told to the MPC per block (Kolo's finding)
constexpr int kLoadHoldFrames = 22050;    // after a load the MPC keeps the saved display values this long   // margin to underruns was only 2.5-3 ms at 2 ms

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
        for (int i = 0; i < dtb::cc::kLegacyCount; ++i) addParam(ccParam(dtb::cc::kDefs[i]));
        addParam(displayParam("d_status", "Status", kNumStatus - 1));
        addParam(displayParam("d_sample", "Sample", 1023));
        mpc::Param read = mpc::boolParam("read", "Read", false);
        read.automatable = false;
        addParam(read);
        for (int i = dtb::cc::kLegacyCount; i < dtb::cc::kCount; ++i) addParam(ccParam(dtb::cc::kDefs[i]));
        {
            using namespace dtb::views;
            const char* ids[kFrameParams] = {"d_src", "d_fcurve", "d_fenv", "d_lfo1", "d_lfo2", "d_lfo3"};
            const char* names[kFrameParams] = {"SrcView", "FltView", "FEnvView", "Lfo1View", "Lfo2View", "Lfo3View"};
            const int lfo = kLfoWaves * kLfoDepthLevels * kLfoSpeedSteps;
            const int counts[kFrameParams] = {kSrcStartSteps * kSrcLengthSteps, kFltrFreqSteps * kFltrResoSteps,
                                              kFenvDepthLevels * kFenvDecaySteps, lfo, lfo, lfo};
            for (int i = 0; i < kFrameParams; ++i) addParam(displayParam(ids[i], names[i], counts[i] - 1));
        }
#ifdef DTTRACK_TEST_INVERT
        addParam(mpc::boolParam("invert", "Invert", false));
#endif

        static_assert(kStatus == 29 && kRead == 31 && kFirstLfo3 == 32, "parameter order is append-only");
        addProgram("Track 1", {0, 1, kDefaultExtraMs, 0});   // (the Digitakt controls stay as they are)
        addProgram("Main", {0, 0, kDefaultExtraMs, 0});

        slot_ = dtb::acquire();
        midi_ = dtb::midi::acquire();
        int v[dtb::cc::kCount];
        ccValues(v);
        sender_.rebaseline(v);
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

    // Resume, state load, program change: values now are what the Digitakt is assumed to have.
    void reset() override
    {
        reader_.reset();
        gain_ = dbToGain(get(kVolume));
        int v[dtb::cc::kCount];
        ccValues(v);
        sender_.rebaseline(v);
        for (bool& p : notifyPending_) p = false;
        shownStatus_ = shownSample_ = -1;   // tell the MPC both lines again ...
        for (int& f : shownFrame_) f = -1;
        displayHold_ = kLoadHoldFrames;     // ... and once more after the MPC's load hold
    }

    // Bipolar controls read as -64..63 (hi-res: -64.0..63.9), like on the Digitakt.
    bool formatValue(int index, float plain, std::string& out) override
    {
        // The text lines say what is true now, whatever value a saved state or the host put
        // there (the value only tells the MPC to ask again).
        if (index == kStatus)
        {
            out = statusText(statusCode(mpc::clamp(getInt(kSource), 0, dtb::kNumSources - 1)));
            return true;
        }
        if (index >= kFirstFrame && index < kAfterFrames)   // a picture's frame: no text (none a saved state could make stale)
        {
            out = " ";
            return true;
        }
        if (index == kSample)
        {
            out = sampleText(mpc::clamp(getInt(kSource), 0, dtb::kNumSources - 1));
            return true;
        }
        const int control = controlOf(index);
        if (control < 0) return false;
        const dtb::cc::Def& d = dtb::cc::kDefs[control];
        char buf[16];
        const int v = (int) std::lround(plain);
        if (d.kind == dtb::cc::Kind::Bipolar) std::snprintf(buf, sizeof buf, "%d", v - 64);
        else if (d.kind == dtb::cc::Kind::HiRes) std::snprintf(buf, sizeof buf, "%.1f", (v - 8192) / 128.0);
        else return false;
        out = buf;
        return true;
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
            // Learning: does the MPC give one nanoSeconds per host cycle? That would be a true
            // cycle id for the shared timeline (timeline.h). Only logged for now.
            if (host_ && effect_)
            {
                const VstIntPtr r = host_(effect_, audioMasterGetTime, 0, kVstNanosValid, nullptr, 0.0f);
                if (r)
                {
                    const VstTimeInfo* ti = reinterpret_cast<const VstTimeInfo*>(r);
                    slot_->hostNanos.store(ti->nanoSeconds, std::memory_order_relaxed);
                    slot_->hostFlags.store(ti->flags, std::memory_order_relaxed);
                }
                slot_->callTime.store(dtb::nowSeconds(), std::memory_order_relaxed);
            }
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

        // Controls: the Digitakt's encoders first (they set value and baseline), then what
        // changed here goes out (cc_params.h).
        int v[dtb::cc::kCount];
        ccValues(v);
        if (midi_)
        {
            dtb::midi::InCC in;
            while (midi_->popInbound(in))
            {
                int value = 0;
                const int i = sender_.inbound(in.cc, in.value, v, value);
                if (i < 0) continue;
                v[i] = value;
                set(paramOf(i), (float) value);
                notifyPending_[i] = true;
            }
        }
        sender_.process(v, channel, n, sink);
        int told = 0;
        for (int i = 0; i < dtb::cc::kCount && told < kMaxNotifications; ++i)
            if (notifyPending_[i])
            {
                notifyHostParameterChanged(paramOf(i));
                notifyPending_[i] = false;
                ++told;
            }

        // The two text lines: tell the MPC when what they say changes.
        // Sample names are read on connect, on a Source change and on Read; never by
        // polling (each read makes the Digitakt's LEDs lag, midi.h).
        const int read = getInt(kRead);
        if (source != lastSource_ || read != lastRead_)
        {
            lastSource_ = source;
            lastRead_ = read;
            dtb::midi::requestSamples();
        }
        if (displayHold_ > 0 && (displayHold_ -= n) <= 0)
        {
            shownStatus_ = shownSample_ = -1;
            for (int& f : shownFrame_) f = -1;
        }
        const int status = statusCode(source);
        uint32_t serial = 0;
        if (channel >= 0) dtb::midi::sampleName(channel, nullptr, 0, &serial);
        const int sampleKey = (int) ((serial * 32u + (uint32_t) source) & 1023u);
        if (status != shownStatus_ && told < kMaxNotifications)
        {
            set(kStatus, (float) status);
            notifyHostParameterChanged(kStatus);
            shownStatus_ = status;
            ++told;
        }
        if (sampleKey != shownSample_ && told < kMaxNotifications)
        {
            set(kSample, (float) sampleKey);
            notifyHostParameterChanged(kSample);
            shownSample_ = sampleKey;
            ++told;
        }
        // The pictures: a frame the MPC was not told yet is told now, or in a later block
        // when this one's notifications are used up.
        const dtb::views::Frames fr = dtb::views::compute(v);
        const int frames[dtb::views::kFrameParams] = {fr.src, fr.fltrCurve, fr.fltrEnv, fr.lfo[0], fr.lfo[1], fr.lfo[2]};
        for (int i = 0; i < dtb::views::kFrameParams && told < kMaxNotifications; ++i)
            if (frames[i] != shownFrame_[i])
            {
                set(kFirstFrame + i, (float) frames[i]);
                notifyHostParameterChanged(kFirstFrame + i);
                shownFrame_[i] = frames[i];
                ++told;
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

    // NoteRouter's and the controls' sink: the instance's MIDI port (none: nothing goes out).
    struct PortSink
    {
        dtb::midi::Port* port;
        bool on(int ch, int n, int v) { return port && port->noteOn(ch, n, v); }
        bool off(int ch, int n) { return port && port->noteOff(ch, n); }
        bool cc(int ch, int c, int v) { return port && port->cc(ch, c, v); }
    };

    static mpc::Param ccParam(const dtb::cc::Def& d)
    {
        using dtb::cc::Kind;
        switch (d.kind)
        {
            case Kind::Switch: return mpc::boolParam(d.id, d.name, d.def != 0);
            case Kind::Dest:
                return mpc::choiceParam(d.id, d.name, std::vector<std::string>(dtb::cc::kDestNames, dtb::cc::kDestNames + dtb::cc::kDestCount), d.def);
            case Kind::Wave:
                return mpc::choiceParam(d.id, d.name, std::vector<std::string>(dtb::cc::kWaveNames, dtb::cc::kWaveNames + dtb::cc::kWaveCount), d.def);
            default: return mpc::intParam(d.id, d.name, 0, dtb::cc::maxValue(d), d.def);
        }
    }

    // Control i of cc::kDefs <-> its parameter index (LFO3 sits after Read).
    static int paramOf(int control)
    {
        return control < dtb::cc::kLegacyCount ? kFirstCc + control : kFirstLfo3 + control - dtb::cc::kLegacyCount;
    }
    static int controlOf(int param)
    {
        if (param >= kFirstCc && param < kStatus) return param - kFirstCc;
        if (param >= kFirstLfo3 && param < kAfterControls) return dtb::cc::kLegacyCount + param - kFirstLfo3;
        return -1;
    }

    static mpc::Param displayParam(const char* id, const char* name, int max)
    {
        mpc::Param p = mpc::intParam(id, name, 0, max, 0);
        p.automatable = false;
        return p;
    }

    static int statusCode(int source)
    {
        switch (dtb::state())
        {
            case dtb::kSearching: return kStSearching;
            case dtb::kStarting: return kStStarting;
            case dtb::kError: return kStUsbError;
            case dtb::kStreaming:
                if (source < 1 || source > 16) return kStAudioOnly;
                return dtb::midi::state() == dtb::midi::kConnected ? kStConnected : kStNoMidi;
            default: return kStStopped;
        }
    }

    // The sample line: the name of the sample on the Digitakt track (Track sources only).
    static std::string sampleText(int source)
    {
        if (source < 1 || source > 16) return " ";
        char name[dtb::midi::kNameMax];
        if (!dtb::midi::sampleName(source - 1, name, sizeof name, nullptr)) return " ";
        return name;
    }

    void ccValues(int* v) const
    {
        for (int i = 0; i < dtb::cc::kCount; ++i) v[i] = getInt(paramOf(i));
    }

    dtb::InstanceStats* slot_ = nullptr;
    dtb::midi::Port* midi_ = nullptr;   // nullptr: all MIDI ports taken (32 instances)
    dtb::NoteRouter notes_;
    dtb::cc::Sender sender_;
    bool notifyPending_[dtb::cc::kCount] = {};   // set from the Digitakt, not yet told to the MPC
    int shownStatus_ = -1, shownSample_ = -1;    // what the MPC was last told the text lines are
    int displayHold_ = 0;
    int lastSource_ = -1;
    int lastRead_ = -1;
    int shownFrame_[dtb::views::kFrameParams] = {-1, -1, -1, -1, -1, -1};   // what the MPC was last told
    dtb::StreamReader reader_;
    float gain_ = 1.0f;
};

MPC_PLUGIN_ENTRY(DTTrack)
