// DT Track - one Digitakt track, live over USB (Overbridge), on an MPC track.
// Works with a Digitakt II and with the first Digitakt (device.h: 8 mono tracks, no FX returns,
// other CC numbers; the bridge and cc_params.h hide the differences). Betas: Analog Rytm MKII, Digitone II, Tonverk.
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
#include "mpc_link.h"

#include <algorithm>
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
    kModel,                         // display only: 1 with a first Digitakt, a Rytm, a first Digitone or a Tonverk (the skin
                                    // hides what they lack), else 0
    kGlobal,                        // GLOBAL: Volume shared with the other instances whose Global is on
    kRec,                           // REC: record this instance
    kRecAll,                        // ALL: record every live instance (linked)
    kRecInt,                        // INT: record to the internal drive (linked)
    kRecLine,                       // display only: the REC line (recorder.h)
    kAudioOnly,                     // display only: 1 with a Tonverk that has no MIDI port (device.h, midiOptional()): the
                                    // skin hides the knobs and READ and shows this text instead
    kBuild,                         // BUILD: build mode on MAIN (the pads pick tracks to make; mpc_link.h)
    kCreate,                        // CREATE (build mode): every change makes the picked tracks
    kFirstPick,                     // build mode's picks: one per Overbridge pair, like the source set
    kAfterPick = kFirstPick + dtb::kNumSources,
    kPool = kAfterPick,             // POOL: takes go into the MPC's sample pool (linked)
    kRytm,                          // display only: 1 with an Analog Rytm (named pads; hides what only it lacks)
    kDevice,                        // DEVICE: every change plays the next connected device (units.h)
    kDevices,                       // display only: 1 when there is another device to switch to (shows DEVICE)
    kDigitone,                      // display only: 1 with a first Digitone (4 tracks, no SRC controls, no READ)
    kTonverk,                       // display only: 1 with a Tonverk (its buses and sends, its controls, no READ)
    kDigitone2,                     // display only: 1 with a Digitone II (no SRC, LFO3 and LFO destination controls, no READ)
#ifdef DTTRACK_TEST_INVERT
    kInvert,              // test builds only (build.py --define DTTRACK_TEST_INVERT=1): the null test on the MPC
#endif
    kNumParams
};

constexpr int kEndParam = kFirstCc + 10;   // Length (cc_params.h), a Rytm's sample END
static_assert(dtb::cc::kDefs[10].ar.cc == 29, "Length is control 10");
constexpr int kFirstSend = kFirstCc + 12;  // Delay, Reverb, Chorus: a Tonverk's Send 1-3
static_assert(dtb::cc::kDefs[12].tv == 44 && dtb::cc::kDefs[14].tv == 46, "the sends are controls 12-14");

constexpr float kDefaultExtraMs = 4.0f;
// Make-up gain for everything but Main (docs/feasibility.md step 13): the Overbridge track outputs come
// before the Digitakt's master section, ~10 dB below Main (DT1: kick -15 dBFS peak, Main -5.5). +9 dB puts
// a kick near -6 dBFS at Volume 0 dB; Main already sits there and gets none. A Digitone (1) needs it too: its
// tracks come out as loud as a Digitakt's, and without it they got lost next to them (step 18).
constexpr float kMakeupDb = 9.0f;
constexpr int kMaxNotifications = 24;     // parameter changes told to the MPC per block (Kolo's finding)
constexpr int kClaimExtraFrames = 11025;  // BUILD: a queued source is applied this long after the load hold
constexpr int kAppliedSayFrames = 4410;   // ... and the link is told this long after that (100 ms)
constexpr double kBuildResultSeconds = 5.0;   // how long the status line shows a build's result
constexpr int kNoPortFrames = 3 * 44100;  // a stream that long without a MIDI port: it has none (the port may come later)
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
        addParam(displayParam("d_status", "Status", 1023));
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
        {
            // MPC Link (2026-12-18): BUILD, CREATE, the picks and POOL. Touch only, never saved as on:
            // build mode ends on load, CREATE is a press.
            for (auto [id, name] : {std::pair<const char*, const char*>{"build", "Build"}, {"create", "Create"}})
            {
                mpc::Param p = mpc::boolParam(id, name, false);
                p.automatable = false;
                addParam(p);
            }
            static const char* ids[dtb::kNumSources] = {"pick_main", "pick_t1", "pick_t2", "pick_t3", "pick_t4",
                "pick_t5", "pick_t6", "pick_t7", "pick_t8", "pick_t9", "pick_t10", "pick_t11", "pick_t12", "pick_t13",
                "pick_t14", "pick_t15", "pick_t16", "pick_delay", "pick_reverb", "pick_chorus", "pick_input"};
            static const char* names[dtb::kNumSources] = {"Pick Main", "Pick 1", "Pick 2", "Pick 3", "Pick 4",
                "Pick 5", "Pick 6", "Pick 7", "Pick 8", "Pick 9", "Pick 10", "Pick 11", "Pick 12", "Pick 13",
                "Pick 14", "Pick 15", "Pick 16", "Pick Delay", "Pick Reverb", "Pick Chorus", "Pick Input"};
            for (int s = 0; s < dtb::kNumSources; ++s)
            {
                mpc::Param p = mpc::boolParam(ids[s], names[s], false);
                p.automatable = false;
                addParam(p);
            }
            mpc::Param pool = mpc::boolParam("rec_pool", "Rec Pool", false);
            pool.automatable = false;
            addParam(pool);
        }
        addParam(displayParam("rytm", "Rytm", 1));
        mpc::Param device = mpc::boolParam("device", "Device", false);
        device.automatable = false;
        addParam(device);
        addParam(displayParam("devices", "Devices", 1));
        addParam(displayParam("digitone", "Digitone", 1));
        addParam(displayParam("tonverk", "Tonverk", 1));
        addParam(displayParam("digitone2", "Digitone II", 1));
#ifdef DTTRACK_TEST_INVERT
        addParam(mpc::boolParam("invert", "Invert", false));
#endif

        static_assert(kStatus == 28 && kRead == 30 && kFirstLfo3 == 31, "the skin and tests know these indices");
        static_assert(kFirstFrame == 35 && kFirstSrc == 41 && kMidi == 62 && kModel == 63 && kGlobal == 64,
                      "the skin and tests know these indices");
        static_assert(kRec == 65 && kRecAll == 66 && kRecInt == 67 && kRecLine == 68 && kAudioOnly == 69,
                      "the skin and tests know these indices");
        static_assert(kBuild == 70 && kCreate == 71 && kFirstPick == 72 && kPool == 93 && kRytm == 94 && kDevice == 95 && kDevices == 96 && kDigitone == 97 &&
                          kTonverk == 98 && kDigitone2 == 99,
                      "the skin and tests know these indices");
        static_assert(dtb::kNumSources == dtb::sources::kNumSources, "one toggle per Overbridge pair");
        addProgram("Track 1", {0, 1, kDefaultExtraMs, 0});   // (the Digitakt controls stay as they are)
        addProgram("Main", {0, 0, kDefaultExtraMs, 0});

        slot_ = dtb::acquire();
        dtb::link::join();
        recSlot_ = dtb::rec::join();
        dtb::link::g_recAll.join();
        dtb::link::g_recInternal.join();
        dtb::link::g_recPool.join();
        dtb::mpclink::join();
        serial_ = dtb::mpclink::link().newSerial();
        dtb::rec::setTakeSaved(&takeSaved);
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
        dtb::link::g_recPool.leave();
        for (const int claimed : {pendingSource_.load(), unsaidSource_.load()})
            if (claimed >= 0) dtb::mpclink::link().unclaim(claimed);
        dtb::mpclink::leave();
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
        poolLink_.baseline(getInt(kPool));
        lastBuild_ = -1;      // build mode ends on a load (process() turns a loaded BUILD off)
        lastCreate_ = lastDevice_ = -1;
        for (int& v : toldPick_) v = -1;
        shownRecLine_ = -1;
        int v[dtb::cc::kCount];
        ccValues(v);
        sender_.rebaseline(v);
        for (bool& p : notifyPending_) p = false;
        forgetShown();                      // tell the MPC both lines (and Model) again ...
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

    // The extra state: a version byte (2), then the unit this instance plays (units.h, 8 bytes, low first; 0: none
    // chosen). Up to 1.4.0 it was the byte 1 alone: no choice, so the first device is taken. Never empty: the SDK
    // skips loadExtraState() then, and a loaded instance's Volume must win over the GLOBAL group (volume_link.h).
    void saveExtraState(std::vector<uint8_t>& out) override
    {
        out.push_back(2);
        const dtb::Ident w = want();
        for (int i = 0; i < 8; ++i) out.push_back((uint8_t) (w >> (8 * i)));
    }
    void loadExtraState(const uint8_t* data, size_t size) override
    {
        dtb::Ident w = 0;
        if (size >= 9 && data[0] >= 2)
            for (int i = 0; i < 8; ++i) w |= (dtb::Ident) data[1 + i] << (8 * i);
        dtb::setWant(slot_, w);
        link_.markLoaded();
        allLink_.markLoaded();
        intLink_.markLoaded();
        poolLink_.markLoaded();
        // BUILD made this instance (it was created after the build started): take the source queued
        // for it. It is applied once the MPC's load hold is over (process()).
        dtb::mpclink::Link& l = dtb::mpclink::link();
        const int next = l.nextSource();
        if (!claimTried_ && next != dtb::mpclink::kNoSource && l.claim(next, serial_))
        {
            pendingFrames_ = kLoadHoldFrames + kClaimExtraFrames;
            pendingSource_.store(next);
        }
        claimTried_ = true;
    }

    // Bipolar controls read as -64..63 (hi-res: -64.0..63.9), like on the Digitakt.
    bool formatValue(int index, float plain, std::string& out) override
    {
        // The text lines say what is true now, whatever value a saved state or the host put
        // there (the value only tells the MPC to ask again).
        const dtb::Device dev = device();
        if (index == kStatus)
        {
            const dtb::UnitList list = dtb::units();
            const int unit = unit_.load(std::memory_order_relaxed);
            out = dtb::status::text(statusNow(playedMask(), currentMidiTrack(), dev), dev, dtb::unitName(list, unit), dtb::unitPlace(list, unit));
            return true;
        }
        if (index == kAudioOnly)   // shown by the skin only while it is 1, where the knobs would be
        {
            out = std::string("No MIDI port on ") + dtb::deviceName(dev);
            return true;
        }
        if (index == kModel || index == kRytm || index == kDigitone || index == kTonverk || index == kDigitone2)   // shown by the skin where the knobs a device lacks would be (LFO3, LFO2, SRC)
        {
            out = std::string("Not supported on ") + dtb::deviceName(dev);
            return true;
        }
        if ((index >= kFirstFrame && index < kAfterFrames) || index == kDevices)   // a retired frame parameter, or only a flag for the skin: no text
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
        const int v = dtb::cc::inRange(d, (int) std::lround(plain), dev);
        if (!dtb::cc::available(d, v, dev))   // e.g. Chorus or LFO3 on a first Digitakt: nothing is sent
        {
            out = "n/a";
            return true;
        }
        if (dev == dtb::kRytm2 && index == kEndParam) std::snprintf(buf, sizeof buf, "End %d", v);   // (its sample END)
        else if (dev == dtb::kTonverk && index >= kFirstSend && index < kFirstSend + 3) std::snprintf(buf, sizeof buf, "Send%d %d", index - kFirstSend + 1, v);
        else if (dev == dtb::kRytm2 && d.kind == dtb::cc::Kind::Value) std::snprintf(buf, sizeof buf, "%d", v);
        else if (d.kind == dtb::cc::Kind::Bipolar) std::snprintf(buf, sizeof buf, "%d", v - 64);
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
        // A new instance BUILD made plays nothing until its own source is applied (stepBuild()): the
        // template's sources it was loaded with would double that track for a moment.
        const bool pending = pendingSource_.load(std::memory_order_relaxed) >= 0;
        const uint32_t mask = pending ? 0u : dtb::sources::sanitize(pads);
        stepDevice();
        stepUnit();
        const int unit = unit_.load(std::memory_order_relaxed);
        const dtb::Device dev = device();                                 // the screen: also while its unit is not there
        const dtb::Device ccDev = unit >= 0 ? dev : dtb::kNoDevice;       // CC numbers: only for a unit that is there
        const int channel = unit >= 0 ? midiTrackFor(mask, getInt(kMidi), dev) : -1;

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
        PortSink sink{midi_};
        if (unit != midiUnit_)   // another device: release its notes there, then start from the values as they are
        {
            notes_.allOff(sink);
            midiUnit_ = unit;
            int values[dtb::cc::kCount];
            ccValues(values);
            sender_.rebaseline(values);
        }
        if (midi_) midi_->setTarget(unit, channel);
        notes_.update(channel, getInt(kTranspose), ctx.transport.valid && ctx.transport.playing, sink,
                      dtb::triggerNote(dev, channel));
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
            if (lastRead_ >= 0) dtb::midi::requestSamples(unit);
            lastRead_ = read;
        }
        if (displayHold_ > 0 && (displayHold_ -= n) <= 0)
        {
            forgetShown();
            for (int& v : toldSrc_) v = -1;
        }
        // What the status line depends on: the message, and which devices are there (their names and places).
        const uint64_t status = (uint64_t) dtb::unitsEpoch() << 32 | (uint32_t) (unit + 1) << 16 | (uint32_t) dtb::status::code(statusNow(mask, channel, dev));
        uint32_t serial = 0;
        if (channel >= 0) dtb::midi::sampleName(unit, channel, nullptr, 0, &serial);
        // What the sample line depends on: the name (its serial) and which case it shows.
        const int midiChoice = getInt(kMidi);
        const uint32_t tracks = mask & dtb::trackPairs(dev);
        const bool sharedPad = dev == dtb::kRytm2 && midiChoice == 0 && dtb::ar2::partner(channel) >= 0;
        const uint32_t lineCase = sharedPad ? (channel == 2 ? 28u : 26u + (uint32_t) channel / 2)   // 28..31: tracks 2, 6, 8, 10
                                  : channel >= 0 ? (uint32_t) channel + 1 : midiChoice == 1 ? 17u
                                  : midiChoice >= 2 && midiChoice - 2 >= dtb::trackCount(dev)
                                    ? 19u + (uint32_t) (midiChoice - 2 - dtb::trackCount(dev))   // 19 on: one per track (the device is in the key too)
                                  : (tracks & (tracks - 1)) ? 18u : 0u;
        const uint64_t sampleKey = (uint64_t) serial << 32 | (uint32_t) (unit + 1) << 16 | (uint32_t) dev << 8 | lineCase;
        tellText(kStatus, status, shownStatus_, told);
        // The skin's flags (none known yet: the Digitakt II's full screen).
        tellFlag(kModel, dtb::smallLayout(dev), shownModel_, told);
        tellFlag(kRytm, dev == dtb::kRytm2, shownRytm_, told);
        tellFlag(kDigitone, dev == dtb::kDigitone1, shownDigitone_, told);
        tellFlag(kTonverk, dev == dtb::kTonverk, shownTonverk_, told);
        tellFlag(kDigitone2, dev == dtb::kDigitone2, shownDigitone2_, told);
        tellFlag(kDevices, dtb::canSwitch(dtb::units(), unit), shownDevices_, told);
        const bool noPort = unit >= 0 && dtb::midiOptional(dev) && dtb::state(unit) == dtb::kStreaming && dtb::midi::state(unit) != dtb::midi::kConnected;
        noPortFrames_ = noPort ? std::min(noPortFrames_ + n, kNoPortFrames) : 0;
        tellFlag(kAudioOnly, noPortFrames_ >= kNoPortFrames, shownAudioOnly_, told);
        tellText(kSample, sampleKey, shownSample_, told);
        // MPC Link (mpc_link.h): BUILD mode, CREATE, and a source BUILD queued for this new instance.
        stepBuild(pads, dev, n, told);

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
            stepSwitch(poolLink_, kPool, dtb::link::g_recPool, told);
            dtb::mpclink::g_pool.store(dtb::link::g_recPool.read().value != 0, std::memory_order_relaxed);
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
        reader_.process(unit, slot_, mask, outL, outR, n, get(kExtra), &gain_, targetGain);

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
            dtb::rec::onBlock(recSlot_, reader_.unit(), ctx.transport.valid && ctx.transport.playing, reader_.lastPosValid(),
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
        info.version      = 1600;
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
        using namespace dtb::status;
        if (getBool(kBuild)) return {kBuildPick, __builtin_popcount(pickedMask())};
        const dtb::mpclink::Link::Progress p = dtb::mpclink::link().progress();
        if (p.running) return {kBuilding, p.made};
        if (p.result != dtb::mpclink::Link::kNone && dtb::nowSeconds() - p.resultAt < kBuildResultSeconds)
        {
            if (p.result == dtb::mpclink::Link::kDone) return {kBuilt, p.made};
            if (p.result == dtb::mpclink::Link::kFailed) return {kBuildFailed, p.made};
            return {kBuildNoScript, 0};
        }
        const uint32_t others = slot_ ? slot_->othersMask.load(std::memory_order_relaxed) : 0;
        const int unit = unit_.load(std::memory_order_relaxed);
        if (unit < 0 && want() && dtb::bridgeState() == dtb::kSearching) return {kNotConnected, 0};
        if (unit >= 0 && dtb::refused(unit)) return {kUsbRefused, 0};
        return dtb::status::compute((int) (unit >= 0 ? dtb::state(unit) : dtb::bridgeState()), dtb::midi::state(unit) == dtb::midi::kConnected, midiTrack, mask, others, dev);
    }

    // The Digitakt track MIDI goes to (-1: none). Not past this Digitakt's audio tracks: on a first
    // Digitakt, channels 9-16 belong to its MIDI tracks (and often its FX and Auto channels). Auto does not
    // count what is no track there (a Tonverk's buses).
    static int midiTrackFor(uint32_t mask, int midiChoice, dtb::Device dev)
    {
        int t = dtb::sources::midiTrack(mask & dtb::trackPairs(dev), midiChoice);
        if (midiChoice == 0) t = dtb::autoTrack(dev, t);
        return t < dtb::trackCount(dev) ? t : -1;
    }

    // The sample line: the MIDI track's sample name, or why no MIDI goes out.
    std::string sampleText(int midiChoice, uint32_t mask, int midiTrack, dtb::Device dev) const
    {
        char name[dtb::midi::kNameMax];
        const bool known = midiTrack >= 0 && dtb::midi::sampleName(unit_.load(std::memory_order_relaxed), midiTrack, name, sizeof name, nullptr);
        return dtb::status::sampleLine(midiChoice, mask, midiTrack, known ? name : nullptr, dev);
    }

    uint32_t pickedMask() const
    {
        uint32_t m = 0;
        for (int s = 0; s < dtb::kNumSources; ++s)
            if (getBool(kFirstPick + s)) m |= 1u << s;
        return m;
    }

    // BUILD (mpc_link.h), once per block on the audio thread: atomics and parameters only.
    //  - BUILD on: pick the device's tracks that no live instance plays yet (the user changes the picks).
    //    A loaded BUILD (a project saved in build mode) is turned off.
    //  - CREATE pressed in build mode: ask the link thread for a build of the picks, leave build mode.
    //  - a source BUILD queued for this instance: apply it after the load hold, tell the MPC the pads, then the link.
    void stepBuild(uint32_t pads, dtb::Device dev, int n, int& told)
    {
        const int build = getInt(kBuild);
        if (displayHold_ > 0 && build)
        {
            set(kBuild, 0.0f);
            notifyHostParameterChanged(kBuild);
            lastBuild_ = 0;
        }
        else if (build != lastBuild_)
        {
            if (build && lastBuild_ == 0)
            {
                const uint32_t others = slot_ ? slot_->othersMask.load(std::memory_order_relaxed) : 0;
                const uint32_t missing = dtb::trackPairs(dev) & dtb::pairsOf(dev) & ~(pads | others);
                for (int s = 0; s < dtb::kNumSources; ++s) set(kFirstPick + s, ((missing >> s) & 1u) ? 1.0f : 0.0f);
            }
            lastBuild_ = build;
        }
        const int create = getInt(kCreate);
        if (lastCreate_ < 0) lastCreate_ = create;
        else if (create != lastCreate_)
        {
            lastCreate_ = create;
            const uint32_t picks = pickedMask() & dtb::pairsOf(dev);
            if (build && displayHold_ <= 0 && picks)
            {
                dtb::mpclink::requestBuild(picks, dev, unit_.load(std::memory_order_relaxed));
                set(kBuild, 0.0f);
                notifyHostParameterChanged(kBuild);
                lastBuild_ = 0;
            }
        }
        for (int s = 0; s < dtb::kNumSources && told < kMaxNotifications; ++s)
        {
            const int on = getBool(kFirstPick + s) ? 1 : 0;
            if (toldPick_[s] == on) continue;
            notifyHostParameterChanged(kFirstPick + s);
            toldPick_[s] = on;
            ++told;
        }
        const int pending = pendingSource_.load();
        if (pending >= 0 && displayHold_ <= 0 && (pendingFrames_ -= n) <= 0)
        {
            lastLegacySource_.store(pending);
            set(kSource, (float) pending);
            applyMask(1u << pending);
            for (int& v : toldSrc_) v = -1;   // tell the MPC every pad again
            unsaidSource_.store(pending);
            unsaidFrames_ = kAppliedSayFrames;
            pendingSource_.store(-1);
        }
        // Not at once: the last track's word makes the script go back to the track BUILD was pressed on, and the
        // MPC shows pads told within about 20 ms of that on that track's page (docs/feasibility.md step 16).
        else if (const int unsaid = unsaidSource_.load(); unsaid >= 0 && (unsaidFrames_ -= n) <= 0)
        {
            dtb::mpclink::link().applied(unsaid);
            unsaidSource_.store(-1);
        }
    }

    // POOL: the take's files go into the MPC's sample pool (the recorder's disk thread).
    static void takeSaved(const std::vector<std::pair<std::string, std::string>>& files)
    {
        if (dtb::mpclink::g_pool.load(std::memory_order_relaxed)) dtb::mpclink::link().addTakes(files);
    }

    uint32_t currentMask() const
    {
        uint32_t m = 0;
        for (int s = 0; s < dtb::kNumSources; ++s)
            if (getBool(kFirstSrc + s)) m |= 1u << s;
        return m;
    }
    uint32_t playedMask() const { return dtb::sources::sanitize(currentMask()); }
    int currentMidiTrack() const
    {
        return unit_.load(std::memory_order_relaxed) >= 0 ? midiTrackFor(playedMask(), getInt(kMidi), device()) : -1;
    }

    // The unit this instance plays (units.h). Looked up again only when a device came or went, or some instance
    // chose another one. A new instance takes the first device and remembers it: it never moves by itself.
    void stepUnit()
    {
        const uint32_t epoch = dtb::unitsEpoch();
        if (epoch == unitEpoch_) return;
        unitEpoch_ = epoch;   // (a change from here on is seen next block)
        const int u = dtb::placeFor(slot_, want());
        if (u >= 0) dtb::setFirstWant(slot_, dtb::units().ident[u]);
        unit_.store(u, std::memory_order_relaxed);
        if (slot_) slot_->unit.store(u, std::memory_order_relaxed);
    }
    // DEVICE pressed: the next device there (the first, if this instance's own is missing). Not during the load hold:
    // the MPC writes the loaded value then.
    void stepDevice()
    {
        const int pressed = getInt(kDevice);
        if (pressed == lastDevice_) return;
        const bool press = lastDevice_ >= 0 && displayHold_ <= 0;
        lastDevice_ = pressed;
        if (!press) return;
        const dtb::UnitList list = dtb::units();
        const int now = unit_.load(std::memory_order_relaxed);
        if (dtb::canSwitch(list, now)) dtb::setWant(slot_, list.ident[dtb::nextUnit(list, now)]);
    }

    // A text line whose key changed: another value for its parameter, so the MPC asks for the text again.
    void tellText(int index, uint64_t key, uint64_t& shown, int& told)
    {
        if (key == shown || told >= kMaxNotifications) return;
        set(index, (float) ((getInt(index) + 1) & 1023));
        notifyHostParameterChanged(index);
        shown = key;
        ++told;
    }
    // A flag the skin hides and shows things by.
    void tellFlag(int index, bool on, int& shown, int& told)
    {
        if ((int) on == shown || told >= kMaxNotifications) return;
        set(index, on ? 1.0f : 0.0f);
        notifyHostParameterChanged(index);
        shown = on;
        ++told;
    }
    void forgetShown()
    {
        shownStatus_ = shownSample_ = kNothing;
        shownModel_ = shownAudioOnly_ = shownRytm_ = shownDevices_ = shownDigitone_ = shownTonverk_ = shownDigitone2_ = -1;
    }
    dtb::Ident want() const { return slot_ ? slot_->want.load(std::memory_order_acquire) : 0; }
    // The model of the unit this instance plays or waits for (kNoDevice: none seen yet).
    dtb::Device device() const
    {
        if (const dtb::Ident w = want()) return dtb::identDevice(w);
        const int u = unit_.load(std::memory_order_relaxed);
        return u >= 0 ? dtb::identDevice(dtb::units().ident[u]) : dtb::kNoDevice;
    }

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
    std::atomic<int> unit_{-1};         // the place of its unit now (bridge.h), -1: not there
    int midiUnit_ = -1;                 // the one MIDI goes to (audio thread)
    uint32_t unitEpoch_ = 0;            // dtb::unitsEpoch() when it was looked up
    dtb::midi::Port* midi_ = nullptr;   // nullptr: all MIDI ports taken (64 instances)
    dtb::NoteRouter notes_;
    dtb::cc::Sender sender_;
    bool notifyPending_[dtb::cc::kCount] = {};   // set from the Digitakt, not yet told to the MPC
    static constexpr uint64_t kNothing = ~0ull;
    uint64_t shownStatus_ = kNothing, shownSample_ = kNothing;   // what the MPC was last told the text lines are about
    int shownDevices_ = -1;
    int lastDevice_ = -1;
    int shownModel_ = -1;                        // ... and Model
    int shownAudioOnly_ = -1;                    // ... and Audio Only
    int shownRytm_ = -1;                         // ... and Rytm
    int shownDigitone_ = -1;                     // ... and Digitone
    int shownTonverk_ = -1, shownDigitone2_ = -1;
    int noPortFrames_ = 0;                       // how long a Tonverk has streamed without a MIDI port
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
    // MPC Link
    dtb::link::SwitchLink poolLink_;
    uint32_t serial_ = 0;          // this instance's place in creation order (mpc_link.h: claim())
    bool claimTried_ = false;      // only the first state load may claim a BUILD source
    std::atomic<int> pendingSource_{-1};   // the source BUILD queued for this new instance, not applied yet
    int pendingFrames_ = 0;
    std::atomic<int> unsaidSource_{-1};    // applied, the link not told yet
    int unsaidFrames_ = 0;
    int lastBuild_ = -1, lastCreate_ = -1;
    int toldPick_[dtb::kNumSources] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
};

MPC_PLUGIN_ENTRY(DTTrack)
