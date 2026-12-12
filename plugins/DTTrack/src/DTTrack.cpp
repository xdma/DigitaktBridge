// DT Track - one Digitakt track, live over USB (Overbridge), on an MPC track.
// Works with a Digitakt II and with the first Digitakt (device.h: 8 mono tracks, no FX returns,
// other CC numbers; the bridge and cc_params.h hide the differences).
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
//   Volume   output gain (dB). Parameter 0, so the MPC's load-time nudge is harmless. Tracks, FX returns
//            and Input get kMakeupDb on top (they leave the Digitakt before its master section).
//   Global   on (default): Volume is shared with every instance whose Global is on (volume_link.h).
//   Source   which Overbridge pair to play: Main, Track 1-16, Delay, Reverb, Chorus, Input.
//   Extra    safety latency on top of the automatic minimum (ms). Raise it if you hear clicks.
//   Transpose  semitones added to notes from the MPC track (60 = the sample's own pitch).
//   Rec      REC: write what this instance plays to a WAV file from the MPC's Play to its Stop (recorder.h).
//   Rec All  ALL: record every live instance with a source (linked across instances, shared_switch.h).
//   Rec Int  INT: record to the internal drive instead of the biggest external one (linked).
//   Rec Line display only: where the next take goes, the take's time, its result.
//   SOUND and LFO controls (cc_params.h): sent to the Digitakt track as CCs when turned,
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
#include "source_set.h"
#include "status_text.h"
#include "volume_link.h"
#include "recorder.h"
#include "shared_switch.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

enum ParamIndex
{
    kVolume = 0,
    kSource,
    kExtra,
    kTranspose,
    kFirstCc,                                     // the legacy Digitakt controls (cc_params.h), in table order
    kStatus = kFirstCc + dtb::cc::kLegacyCount,   // display only: the connection, as text (status_text.h)
    kSample,              // display only: the track's sample name
    kRead,                // MAIN's Read button: every change reads the sample names again
    kFirstLfo3,           // the controls after cc::kLegacyCount (LFO3), in table order
    kAfterControls = kFirstLfo3 + dtb::cc::kCount - dtb::cc::kLegacyCount,
    kFirstFrame = kAfterControls,   // retired: the old pictures' frames, SrcView..Lfo3View (inert placeholders)
    kAfterFrames = kFirstFrame + 6,
    kFirstSrc = kAfterFrames,       // the source set: one on/off per Overbridge pair (source_set.h), touch only
    kAfterSrc = kFirstSrc + dtb::kNumSources,
    kMidi = kAfterSrc,              // which Digitakt track MIDI goes to: Auto, Off, Track 1-16
    kModel,                         // display only: 1 with a first Digitakt (the skin hides what it lacks), else 0
    kGlobal,                        // GLOBAL: Volume shared with the other instances whose Global is on
    kRec,                           // REC: record this instance
    kRecAll,                        // ALL: record every live instance (linked)
    kRecInt,                        // INT: record to the internal drive (linked)
    kRecLine,                       // display only: the REC line (recorder.h)
    kAudioOnly,                     // display only: 1 with an audio-only device (device.h): the skin hides the
                                    // knobs and READ and shows this text instead
#ifdef DTTRACK_TEST_INVERT
    kInvert,              // test builds only (build.py --define DTTRACK_TEST_INVERT=1): the null test on the MPC
#endif
    kNumParams
};

constexpr float kDefaultExtraMs = 4.0f;
// Make-up gain for everything but Main (docs/feasibility.md step 13): the Overbridge track outputs come
// before the Digitakt's master section, ~10 dB below Main (DT1: kick -15 dBFS peak, Main -5.5). +9 dB puts
// a kick near -6 dBFS at Volume 0 dB; Main already sits there and gets none.
constexpr float kMakeupDb = 9.0f;
constexpr int kMaxNotifications = 24;     // parameter changes told to the MPC per block (Kolo's finding)
constexpr int kLoadHoldFrames = 22050;    // after a load the MPC keeps the saved display values this long   // margin to underruns was only 2.5-3 ms at 2 ms

// Volume (dB) to gain; -40 dB on the knob is silence. Main plays at the Digitakt's own level, the rest with
// kMakeupDb.
float dbToGain(float dB, uint32_t mask)
{
    if (dB <= -40.0f) return 0.0f;
    return std::pow(10.0f, (dB + (mask == dtb::sources::kMain ? 0.0f : kMakeupDb)) / 20.0f);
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
        addParam(mpc::floatParam("extra", "Extra", 0.0f, 20.0f, kDefaultExtraMs, "ms", 1));
        addParam(mpc::intParam("transpose", "Transpose", -36, 36, 0, "st"));
        for (int i = 0; i < dtb::cc::kLegacyCount; ++i) addParam(ccParam(dtb::cc::kDefs[i]));
        addParam(displayParam("d_status", "Status", dtb::status::kNumMsg * 32 - 1));
        addParam(displayParam("d_sample", "Sample", 1023));
        mpc::Param read = mpc::boolParam("read", "Read", false);
        read.automatable = false;
        addParam(read);
        for (int i = dtb::cc::kLegacyCount; i < dtb::cc::kCount; ++i) addParam(ccParam(dtb::cc::kDefs[i]));
        {
            // The pictures' frame parameters (2026-11-25, retired the same day): kept so saved projects keep
            // their indices; never set, never told to the host. Ranges as they were.
            const char* ids[6] = {"d_src", "d_fcurve", "d_fenv", "d_lfo1", "d_lfo2", "d_lfo3"};
            const char* names[6] = {"SrcView", "FltView", "FEnvView", "Lfo1View", "Lfo2View", "Lfo3View"};
            const int counts[6] = {256, 128, 144, 189, 189, 189};
            for (int i = 0; i < 6; ++i) addParam(displayParam(ids[i], names[i], counts[i] - 1));
        }
        {
            // Named "Src ..." because Delay, Reverb and Chorus are already the FX sends' names.
            static const char* ids[dtb::kNumSources] = {"src_main", "src_t1", "src_t2", "src_t3", "src_t4", "src_t5",
                "src_t6", "src_t7", "src_t8", "src_t9", "src_t10", "src_t11", "src_t12", "src_t13", "src_t14", "src_t15",
                "src_t16", "src_delay", "src_reverb", "src_chorus", "src_input"};
            static const char* names[dtb::kNumSources] = {"Src Main", "Src 1", "Src 2", "Src 3", "Src 4", "Src 5",
                "Src 6", "Src 7", "Src 8", "Src 9", "Src 10", "Src 11", "Src 12", "Src 13", "Src 14", "Src 15",
                "Src 16", "Src Delay", "Src Reverb", "Src Chorus", "Src Input"};
            for (int s = 0; s < dtb::kNumSources; ++s)
            {
                mpc::Param p = mpc::boolParam(ids[s], names[s], s == 1);
                p.automatable = false;
                addParam(p);
            }
            std::vector<std::string> midi = {"Auto", "Off"};
            for (int i = 1; i <= 16; ++i) midi.push_back("Track " + std::to_string(i));
            addParam(mpc::choiceParam("midi", "MIDI", midi, 0));
        }
        addParam(displayParam("model", "Model", 1));   // an int, not a choice: the skin shows its text as is
        mpc::Param global = mpc::boolParam("global", "Global", true);
        global.automatable = false;
        addParam(global);
        for (auto [id, name] : {std::pair<const char*, const char*>{"rec", "Rec"}, {"rec_all", "Rec All"}, {"rec_int", "Rec Int"}})
        {
            mpc::Param p = mpc::boolParam(id, name, false);
            p.automatable = false;
            addParam(p);
        }
        addParam(displayParam("d_rec", "Rec Line", 1023));
        addParam(displayParam("audio_only", "Audio Only", 1));
#ifdef DTTRACK_TEST_INVERT
        addParam(mpc::boolParam("invert", "Invert", false));
#endif

        static_assert(kStatus == 28 && kRead == 30 && kFirstLfo3 == 31, "the skin and tests know these indices");
        static_assert(kFirstFrame == 35 && kFirstSrc == 41 && kMidi == 62 && kModel == 63 && kGlobal == 64,
                      "the skin and tests know these indices");
        static_assert(kRec == 65 && kRecAll == 66 && kRecInt == 67 && kRecLine == 68 && kAudioOnly == 69,
                      "the skin and tests know these indices");
        static_assert(dtb::kNumSources == dtb::sources::kNumSources, "one toggle per Overbridge pair");
        addProgram("Track 1", {0, 1, kDefaultExtraMs, 0});   // (the Digitakt controls stay as they are)
        addProgram("Main", {0, 0, kDefaultExtraMs, 0});

        slot_ = dtb::acquire();
        dtb::link::join();
        recSlot_ = dtb::rec::join();
        dtb::link::g_recAll.join();
        dtb::link::g_recInternal.join();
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
        dtb::link::leave();
        dtb::rec::leave(recSlot_);
        dtb::link::g_recAll.leave();
        dtb::link::g_recInternal.leave();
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
        gain_ = dbToGain(get(kVolume), playedMask());
        link_.baseline(get(kVolume));
        allLink_.baseline(getInt(kRecAll));
        intLink_.baseline(getInt(kRecInt));
        shownRecLine_ = -1;
        int v[dtb::cc::kCount];
        ccValues(v);
        sender_.rebaseline(v);
        for (bool& p : notifyPending_) p = false;
        shownStatus_ = shownSample_ = shownModel_ = shownAudioOnly_ = -1;   // tell the MPC both lines (and Model) again ...
        displayHold_ = kLoadHoldFrames;     // ... and once more after the MPC's load hold
    }

    // The source set's rules (source_set.h). Called on every write, from any thread: atomics only.
    //  - legacy Source (old projects, programs, old automation): a CHANGED value makes the set that one
    //    source. The same value written again does nothing: the MPC writes the loaded values again
    //    shortly after a project load, and a stale Source must not collapse a saved set.
    //  - a toggle turned on: Main exclusive. Turning off needs nothing (so the re-entrant set()s end).
    void parameterChanged(int index, float plain) override
    {
        if (index == kSource)
        {
            const int s = mpc::clamp((int) std::lround(plain), 0, dtb::kNumSources - 1);
            if (lastLegacySource_.exchange(s) == s) return;
            applyMask(1u << s);
        }
        else if (index >= kFirstSrc && index < kAfterSrc && plain >= 0.5f)
            applyMask(dtb::sources::turnOn(currentMask(), index - kFirstSrc));
    }

    // A one-byte extra state, only so that a state load reaches loadExtraState() (the SDK skips it for an
    // empty one): a loaded instance's Volume wins over the GLOBAL group (volume_link.h).
    void saveExtraState(std::vector<uint8_t>& out) override { out.push_back(1); }
    void loadExtraState(const uint8_t*, size_t) override
    {
        link_.markLoaded();
        allLink_.markLoaded();
        intLink_.markLoaded();
    }

    // Bipolar controls read as -64..63 (hi-res: -64.0..63.9), like on the Digitakt.
    bool formatValue(int index, float plain, std::string& out) override
    {
        // The text lines say what is true now, whatever value a saved state or the host put
        // there (the value only tells the MPC to ask again).
        const dtb::Device dev = dtb::device();
        if (index == kStatus)
        {
            out = dtb::status::text(statusNow(playedMask(), currentMidiTrack(), dev), dev);
            return true;
        }
        if (index == kAudioOnly)   // shown by the skin only on an audio-only device, where the knobs would be
        {
            out = std::string("Audio only on ") + dtb::deviceName(dev);
            return true;
        }
        if (index == kModel)   // shown by the skin only on a first Digitakt, where LFO3's knobs would be
        {
            out = std::string("Not supported on ") + dtb::deviceName(dev);
            return true;
        }
        if (index >= kFirstFrame && index < kAfterFrames)   // a retired frame parameter: no text
        {
            out = " ";
            return true;
        }
        if (index == kRecLine)
        {
            out = dtb::rec::lineText();
            if (out.empty()) out = " ";
            return true;
        }
        if (index == kSample)
        {
            out = sampleText(getInt(kMidi), playedMask(), currentMidiTrack(), dev);
            return true;
        }
        const int control = controlOf(index);
        if (control < 0) return false;
        const dtb::cc::Def& d = dtb::cc::kDefs[control];
        char buf[16];
        const int v = (int) std::lround(plain);
        if (!dtb::cc::available(d, v, dev))   // e.g. Chorus or LFO3 on a first Digitakt: nothing is sent
        {
            out = "n/a";
            return true;
        }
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
        // The source set. Main and others together only if writes from two threads crossed: play the
        // others. process() never writes the toggles itself (a decision taken here can be stale by the
        // time it lands, and would race with the rule being applied); the next tap makes them consistent.
        const uint32_t pads = currentMask();
        const uint32_t mask = dtb::sources::sanitize(pads);
        const dtb::Device dev = dtb::device();         // the screen: the model last found
        const dtb::Device ccDev = dtb::liveDevice();   // CC numbers: only for the unit found now
        const int channel = midiTrackFor(mask, getInt(kMidi), dev);

        if (slot_)
        {
            slot_->sourceMask.store(mask, std::memory_order_relaxed);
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

        // Notes from the MPC track to the Digitakt track MIDI goes to.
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
                const int i = sender_.inbound(in.cc, in.value, v, value, ccDev);
                if (i < 0) continue;
                v[i] = value;
                set(paramOf(i), (float) value);
                notifyPending_[i] = true;
            }
        }
        sender_.process(v, channel, n, sink, ccDev);
        int told = 0;
        for (int i = 0; i < dtb::cc::kCount && told < kMaxNotifications; ++i)
            if (notifyPending_[i])
            {
                notifyHostParameterChanged(paramOf(i));
                notifyPending_[i] = false;
                ++told;
            }

        // The pads: tell the MPC every toggle whose value it was not told yet (rules and loads change
        // them without the host knowing), within this block's budget; the rest next block.
        for (int s = 0; s < dtb::kNumSources && told < kMaxNotifications; ++s)
        {
            const int on = (int) ((pads >> s) & 1u);
            if (toldSrc_[s] == on) continue;
            notifyHostParameterChanged(kFirstSrc + s);
            toldSrc_[s] = on;
            ++told;
        }

        // The two text lines: tell the MPC when what they say changes.
        // Sample names are read on connect and on Read only; never by polling, never on a source or
        // MIDI-track change (each read makes the Digitakt's LEDs lag, midi.h).
        const int read = getInt(kRead);
        if (read != lastRead_)
        {
            if (lastRead_ >= 0) dtb::midi::requestSamples();
            lastRead_ = read;
        }
        if (displayHold_ > 0 && (displayHold_ -= n) <= 0)
        {
            shownStatus_ = shownSample_ = shownModel_ = shownAudioOnly_ = -1;
            for (int& v : toldSrc_) v = -1;
        }
        const int status = dtb::status::code(statusNow(mask, channel, dev));
        uint32_t serial = 0;
        if (channel >= 0) dtb::midi::sampleName(channel, nullptr, 0, &serial);
        // What the sample line depends on: the name (its serial) and which case it shows.
        const int midiChoice = getInt(kMidi);
        const uint32_t tracks = mask & dtb::sources::kTracks;
        const uint32_t lineCase = dtb::audioOnly(dev) ? 27u
                                  : channel >= 0 ? (uint32_t) channel + 1 : midiChoice == 1 ? 17u
                                  : midiChoice >= 2 && midiChoice - 2 >= dtb::trackCount(dev)
                                    ? 19u + (uint32_t) (midiChoice - 2 - dtb::trackCount(dev))   // 19..26: one per track
                                  : (tracks & (tracks - 1)) ? 18u : 0u;
        const int sampleKey = (int) ((serial * 32u + lineCase) & 1023u);
        if (status != shownStatus_ && told < kMaxNotifications)
        {
            set(kStatus, (float) status);
            notifyHostParameterChanged(kStatus);
            shownStatus_ = status;
            ++told;
        }
        const int model = dev == dtb::kDigitakt1 ? 1 : 0;   // (none known yet: the Digitakt II's full screen)
        if (model != shownModel_ && told < kMaxNotifications)
        {
            set(kModel, (float) model);
            notifyHostParameterChanged(kModel);
            shownModel_ = model;
            ++told;
        }
        const int audioOnly = dtb::audioOnly(dev) ? 1 : 0;
        if (audioOnly != shownAudioOnly_ && told < kMaxNotifications)
        {
            set(kAudioOnly, (float) audioOnly);
            notifyHostParameterChanged(kAudioOnly);
            shownAudioOnly_ = audioOnly;
            ++told;
        }
        if (sampleKey != shownSample_ && told < kMaxNotifications)
        {
            set(kSample, (float) sampleKey);
            notifyHostParameterChanged(kSample);
            shownSample_ = sampleKey;
            ++told;
        }
        // GLOBAL (volume_link.h). Not during the load hold: the MPC writes the loaded values again then.
        if (displayHold_ > 0)
        {
            link_.baseline(get(kVolume));
            allLink_.baseline(getInt(kRecAll));
            intLink_.baseline(getInt(kRecInt));
        }
        else
        {
            stepSwitch(allLink_, kRecAll, dtb::link::g_recAll, told);
            stepSwitch(intLink_, kRecInt, dtb::link::g_recInternal, told);
            const dtb::link::VolumeLink::Action a = link_.step(getBool(kGlobal), get(kVolume), dtb::link::read());
            if (a.publish) dtb::link::publish(a.value);
            if (a.adopt && told < kMaxNotifications)
            {
                set(kVolume, a.value);
                notifyHostParameterChanged(kVolume);
                link_.adopted(get(kVolume));
                ++told;
            }
        }

        float* outs[2] = {outL, outR};
        float targetGain = dbToGain(get(kVolume), mask);
#ifdef DTTRACK_TEST_INVERT
        if (getBool(kInvert)) targetGain = -targetGain;
#endif
        (void) outs;
        reader_.process(slot_, mask, outL, outR, n, get(kExtra), &gain_, targetGain);

        // REC (recorder.h). Nothing armed and no take: two switches read, an edge check, nothing shared
        // written. Everything else happens off this thread.
        if (recSlot_)
        {
            const bool wants = getBool(kRec) || (getBool(kRecAll) && mask != 0);
            if (wants != recWants_)
            {
                recSlot_->wants.store(wants ? 1 : 0, std::memory_order_relaxed);
                recWants_ = wants;
            }
            if (wants || dtb::rec::takeActive())
            {
                recSlot_->mask.store(mask, std::memory_order_relaxed);
                recSlot_->gain.store(std::fabs(targetGain), std::memory_order_relaxed);
                recSlot_->midiTrack.store(channel, std::memory_order_relaxed);
            }
            dtb::rec::onBlock(recSlot_, ctx.transport.valid && ctx.transport.playing, reader_.lastPosValid(),
                              reader_.lastPos(), n);
        }
        const int internal = getInt(kRecInt);
        if (internal != recInternal_)
        {
            dtb::rec::setInternal(internal != 0);
            recInternal_ = internal;
        }
        const int recLine = (int) (dtb::rec::lineSerial() & 1023u);
        if (recLine != shownRecLine_ && told < kMaxNotifications)
        {
            set(kRecLine, (float) recLine);
            notifyHostParameterChanged(kRecLine);
            shownRecLine_ = recLine;
            ++told;
        }
    }

private:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "DT Track";
        info.vendor       = "Shostak";
        info.uniqueId     = MPC_FOURCC(kUid[0], kUid[1], kUid[2], kUid[3]);
        info.version      = 1100;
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

    // The status line now (any thread: atomics only).
    dtb::status::Status statusNow(uint32_t mask, int midiTrack, dtb::Device dev) const
    {
        const uint32_t others = slot_ ? slot_->othersMask.load(std::memory_order_relaxed) : 0;
        return dtb::status::compute((int) dtb::state(), dtb::midi::state() == dtb::midi::kConnected, midiTrack, mask, others, dev);
    }

    // The Digitakt track MIDI goes to (-1: none). Not past this Digitakt's audio tracks: on a first
    // Digitakt, channels 9-16 belong to its MIDI tracks (and often its FX and Auto channels). None on
    // an audio-only device.
    static int midiTrackFor(uint32_t mask, int midiChoice, dtb::Device dev)
    {
        if (dtb::audioOnly(dev)) return -1;
        const int t = dtb::sources::midiTrack(mask, midiChoice);
        return t < dtb::trackCount(dev) ? t : -1;
    }

    // The sample line: the MIDI track's sample name, or why no MIDI goes out.
    static std::string sampleText(int midiChoice, uint32_t mask, int midiTrack, dtb::Device dev)
    {
        char name[dtb::midi::kNameMax];
        const bool known = midiTrack >= 0 && dtb::midi::sampleName(midiTrack, name, sizeof name, nullptr);
        return dtb::status::sampleLine(midiChoice, mask, midiTrack, known ? name : nullptr, dev);
    }

    uint32_t currentMask() const
    {
        uint32_t m = 0;
        for (int s = 0; s < dtb::kNumSources; ++s)
            if (getBool(kFirstSrc + s)) m |= 1u << s;
        return m;
    }
    uint32_t playedMask() const { return dtb::sources::sanitize(currentMask()); }
    int currentMidiTrack() const { return midiTrackFor(playedMask(), getInt(kMidi), dtb::device()); }

    // Set the toggles to `m`: offs first, then ons (an on re-enters parameterChanged).
    void applyMask(uint32_t m)
    {
        for (int s = 0; s < dtb::kNumSources; ++s)
            if (!((m >> s) & 1u) && getBool(kFirstSrc + s)) set(kFirstSrc + s, 0.0f);
        for (int s = 0; s < dtb::kNumSources; ++s)
            if (((m >> s) & 1u) && !getBool(kFirstSrc + s)) set(kFirstSrc + s, 1.0f);
    }

    // ALL / INT (shared_switch.h): publish this instance's change, or take the group's.
    void stepSwitch(dtb::link::SwitchLink& l, int index, dtb::link::SharedWord& group, int& told)
    {
        const dtb::link::SwitchLink::Action a = l.step(getInt(index), group);
        if (a.publish) group.publish(a.value);
        if (a.adopt && told < kMaxNotifications)
        {
            set(index, (float) a.value);
            notifyHostParameterChanged(index);
            l.adopted(getInt(index));
            ++told;
        }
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
    int shownModel_ = -1;                        // ... and Model
    int shownAudioOnly_ = -1;                    // ... and Audio Only
    int displayHold_ = 0;
    int lastRead_ = -1;
    dtb::StreamReader reader_;
    float gain_ = 1.0f;
    dtb::link::VolumeLink link_;
    dtb::link::SwitchLink allLink_, intLink_;
    dtb::rec::Slot* recSlot_ = nullptr;   // nullptr: all recorder slots taken
    int shownRecLine_ = -1;               // the REC line's serial the MPC was last told
    bool recWants_ = false;               // what this instance last stored as its slot's wants
    int recInternal_ = -1;                // INT as last given to the recorder
    std::atomic<int> lastLegacySource_{1};  // the legacy Source as last seen (its default: Track 1)
    int toldSrc_[dtb::kNumSources] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
};

MPC_PLUGIN_ENTRY(DTTrack)
