// test_plugin.cpp - the whole DT Track plugin through its VST2 interface, with the MIDI
// worker replaced by plain ports this test reads (no thread, no ALSA). Checks the glue:
// project load sends nothing, a turned control sends its CC on the track's channel, the
// Digitakt's encoder moves a control and tells the host, notes reach the port.
//
// Built by run.sh with src/DTTrack.cpp and src/bridge.cpp (its desktop stub: silence).
#include "midi.h"
#include "cc_params.h"
#include "views.h"
#include "mpc_vst2_abi.h"

#include <cstdio>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

extern "C" AEffect* VSTPluginMain(audioMasterCallback host);

// ---- the stand-in for midi.cpp ----
namespace dtb::midi {
Port g_ports[16];   // one per Plug the test creates
int g_next = 0;
Port* acquire() { Port* p = &g_ports[g_next++]; p->used.store(1); return p; }
void release(Port* p) { if (p) p->used.store(0); }
State g_state = kConnected;
const char* g_name = "BD Booming";
uint32_t g_serial = 1;
int g_requests = 0;
State state() { return g_state; }
bool sampleName(int track, char* out, int cap, uint32_t* serial)
{
    if (serial) *serial = g_serial;
    if (track != 0) return false;
    if (out && cap > 0) { std::strncpy(out, g_name, (size_t) cap - 1); out[cap - 1] = 0; }
    return true;
}
void requestSamples() { ++g_requests; }
} // namespace dtb::midi

namespace {

int g_failures = 0;
void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

int g_automate[64] = {};   // audioMasterAutomate calls per parameter index
VstIntPtr host(AEffect*, VstInt32 opcode, VstInt32 index, VstIntPtr, void*, float)
{
    if (opcode == audioMasterVersion) return 2400;
    if (opcode == audioMasterAutomate && index >= 0 && index < 64) ++g_automate[index];
    return 0;
}

constexpr int kBlock = 128;
constexpr int kFirstCc = 4;   // Volume, Source, Extra, Transpose, then cc_params.h's table
constexpr int kLegacyCc = 25;   // controls right after Transpose; the rest (LFO3) after Read
constexpr int kStatusIdx = kFirstCc + kLegacyCc;   // 29
constexpr int kFirstLfo3 = kStatusIdx + 3;          // after Status, Sample, Read: 32
constexpr int kFirstFrame = kFirstLfo3 + 4;          // SrcView, FltView, FEnvView, Lfo1View..Lfo3View: 36..41
constexpr int kFrameCounts[6] = {256, 128, 144, 189, 189, 189};

struct Plug
{
    AEffect* e;
    dtb::midi::Port* port;
    float l[kBlock], r[kBlock];

    Plug()
    {
        e = VSTPluginMain(host);
        port = &dtb::midi::g_ports[dtb::midi::g_next - 1];
        e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, 44100.0f);
        e->dispatcher(e, effSetBlockSize, 0, kBlock, nullptr, 0);
        e->dispatcher(e, effOpen, 0, 0, nullptr, 0);
        e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0);
    }
    ~Plug() { e->dispatcher(e, effClose, 0, 0, nullptr, 0); }

    void process(int blocks = 1)
    {
        for (int i = 0; i < blocks; ++i)
        {
            float* outs[2] = {l, r};
            e->processReplacing(e, nullptr, outs, kBlock);
        }
    }
    void midi(uint8_t s, uint8_t d1, uint8_t d2)
    {
        VstMidiEvent m{};
        m.type = kVstMidiType;
        m.byteSize = sizeof m;
        m.midiData[0] = (char) s; m.midiData[1] = (char) d1; m.midiData[2] = (char) d2;
        VstEvents ev{};
        ev.numEvents = 1;
        ev.events[0] = reinterpret_cast<VstEvent*>(&m);
        e->dispatcher(e, effProcessEvents, 0, 0, &ev, 0);
    }
    std::vector<dtb::midi::OutEvent> sent()
    {
        std::vector<dtb::midi::OutEvent> v;
        dtb::midi::OutEvent o;
        while (port->out.pop(o)) v.push_back(o);
        return v;
    }
    // A plain value as a parameter (the host only knows 0..1).
    void setPlain(int index, float plain, float max) { e->setParameter(e, index, plain / max); }
};

int ccIndex(const char* id)
{
    for (int i = 0; i < dtb::cc::kCount; ++i)
        if (!std::strcmp(dtb::cc::kDefs[i].id, id)) return i < kLegacyCc ? kFirstCc + i : kFirstLfo3 + i - kLegacyCc;
    return -1;
}

std::string paramName(AEffect* e, int index)
{
    char name[64] = "";
    e->dispatcher(e, effGetParamName, index, 0, name, 0);
    return name;
}

// A saved state with only the parameters that existed before LFO3 (indices 0..31).
std::vector<uint8_t> oldChunk(const std::vector<uint8_t>& full)
{
    std::vector<uint8_t> out(full.begin(), full.begin() + 12);
    size_t pos = 12;
    uint32_t kept = 0;
    for (int k = 0; k < 32; ++k, ++kept)
    {
        const size_t len = 1 + full[pos] + 8;
        out.insert(out.end(), full.begin() + (long) pos, full.begin() + (long) (pos + len));
        pos += len;
    }
    for (int i = 0; i < 4; ++i) out[8 + i] = (uint8_t) (kept >> (8 * i));
    out.insert(out.end(), {0, 0, 0, 0});   // no extra state
    return out;
}

} // namespace

int main()
{
    const int freq = ccIndex("f_freq");
    dtb::midi::Port* qPort = nullptr;   // the port of instance q below, read after q is gone
    {
        Plug p;
        check(paramName(p.e, 31) == "Read" && paramName(p.e, 28) == "LFO2 Wav" && paramName(p.e, 29) == "Status",
              "old_indices_kept: parameters 0..31 keep their places");
        check(paramName(p.e, 32) == "LFO3 Spd" && paramName(p.e, 33) == "LFO3 Dep" && paramName(p.e, 34) == "LFO3 Dst" &&
                  paramName(p.e, 35) == "LFO3 Wav",
              "old_indices_kept: LFO3 is parameters 32..35");
    }
    {
        // A project saved before LFO3 existed: loads intact, LFO3 at defaults, nothing sent.
        Plug a;
        a.setPlain(freq, 30, 127);
        a.setPlain(1, 3, 20);   // Source = Track 3
        void* chunk = nullptr;
        const VstIntPtr size = a.e->dispatcher(a.e, effGetChunk, 0, 0, &chunk, 0);
        const std::vector<uint8_t> old = oldChunk(std::vector<uint8_t>((uint8_t*) chunk, (uint8_t*) chunk + size));
        Plug b;
        b.process(2);
        b.sent();
        check(b.e->dispatcher(b.e, effSetChunk, 0, (VstIntPtr) old.size(), (void*) old.data(), 0) == 1, "old_state_loads: accepted");
        b.process(400);
        check(std::fabs(b.e->getParameter(b.e, freq) * 127 - 30) < 0.5f && std::fabs(b.e->getParameter(b.e, 1) * 20 - 3) < 0.5f,
              "old_state_loads: Freq and Source intact");
        check(std::fabs(b.e->getParameter(b.e, 33) - 0.5f) < 0.001f && b.e->getParameter(b.e, 34) == 0.0f,
              "old_state_loads: LFO3 at defaults");
        check(b.sent().empty(), "old_state_loads: nothing sent");
    }
    {
        // The pictures' hidden frame parameters.
        const char* names[6] = {"SrcView", "FltView", "FEnvView", "Lfo1View", "Lfo2View", "Lfo3View"};
        Plug p;
        bool named = true, blank = true;
        for (int i = 0; i < 6; ++i)
        {
            named &= paramName(p.e, kFirstFrame + i) == names[i];
            char text[64] = "x";
            p.e->dispatcher(p.e, effGetParamDisplay, kFirstFrame + i, 0, text, 0);
            blank &= std::string(text) == " ";
            named &= p.e->dispatcher(p.e, effCanBeAutomated, kFirstFrame + i, 0, nullptr, 0) == 0;
        }
        check(named, "frame params: SrcView..Lfo3View at 36..41, not automatable");
        check(blank, "frame_text_blank: frame params show no text");
        const auto frame = [&](int i) { return (int) std::lround(p.e->getParameter(p.e, kFirstFrame + i) * (kFrameCounts[i] - 1)); };
        p.process(400);
        p.sent();
        std::memset(g_automate, 0, sizeof g_automate);
        p.setPlain(freq, 10, 127);
        p.process(2);
        check(g_automate[kFirstFrame + 1] == 1 && frame(1) == dtb::views::filterCurveFrame(10, 0),
              "freq_moves_picture: Freq tells the filter curve frame once");
        std::memset(g_automate, 0, sizeof g_automate);
        p.setPlain(ccIndex("a_pan"), 20, 127);
        p.process(2);
        check(g_automate[kFirstFrame + 1] == 0, "freq_moves_picture: an unrelated control leaves it alone");
        p.process(20);   // past the 50 ms echo guard of the Freq just sent
        p.port->in.push(dtb::midi::InCC{74, 100});
        p.process(2);
        check(frame(1) == dtb::views::filterCurveFrame(100, 0), "inbound_cc_moves_picture: the Digitakt's encoder moves it");

        // Many changes in one block: frames still told, once each, in later blocks.
        std::memset(g_automate, 0, sizeof g_automate);
        const uint8_t ccs[] = {74, 75, 77, 71, 79, 81, 90, 89, 16, 20, 21, 23, 84, 85, 12, 57,
                               102, 109, 106, 112, 119, 116, 78, 86, 29};
        for (uint8_t c : ccs) p.port->in.push(dtb::midi::InCC{c, 3});
        p.process(4);
        bool once = true;
        for (int i = 0; i < 6; ++i) once &= g_automate[kFirstFrame + i] == 1;
        check(once, "frames_told_after_budget: every changed frame told exactly once");
        p.sent();

        // Source = Main: no channel, pictures still follow, nothing is sent.
        p.setPlain(1, 0, 20);
        p.process(400);
        p.sent();
        p.setPlain(freq, 120, 127);
        p.process(2);
        check(frame(1) == dtb::views::filterCurveFrame(120, 0) && p.sent().empty(),
              "pictures_follow_without_channel: Main moves the picture, sends nothing");
    }
    {
        Plug p;
        p.process(10);
        check(p.sent().empty(), "a fresh instance sends nothing");

        // Save a state with Freq = 30, load it into a second instance: nothing goes out.
        p.setPlain(freq, 30, 127);
        void* chunk = nullptr;
        const VstIntPtr size = p.e->dispatcher(p.e, effGetChunk, 0, 0, &chunk, 0);
        std::vector<uint8_t> saved((uint8_t*) chunk, (uint8_t*) chunk + size);
        p.process(1);

        Plug q;
        q.process(2);
        q.e->dispatcher(q.e, effSetChunk, 0, (VstIntPtr) saved.size(), saved.data(), 0);
        q.process(400);   // > 0.5 s
        check(q.sent().empty(), "a project load sends nothing");

        // Turning Freq on Track 1 (the default Source): CC 74 on channel 1.
        q.setPlain(freq, 64, 127);
        q.process(1);
        auto s = q.sent();
        check(s.size() == 1 && s[0].kind == dtb::midi::kCC && s[0].channel == 0 && s[0].a == 74 && s[0].b == 64,
              "a turned control sends its CC on the track's channel");

        // Program change: nothing goes out.
        q.e->dispatcher(q.e, effSetProgram, 0, 1, nullptr, 0);   // "Main"
        q.process(400);
        check(q.sent().empty(), "a program change sends nothing");
        q.e->dispatcher(q.e, effSetProgram, 0, 0, nullptr, 0);   // back to "Track 1"
        q.process(400);
        q.sent();

        // The Digitakt's filter encoder: the control follows, the host is told, nothing is sent back.
        std::memset(g_automate, 0, sizeof g_automate);
        q.port->in.push(dtb::midi::InCC{74, 100});
        q.process(1);
        const float norm = q.e->getParameter(q.e, freq);
        check(std::fabs(norm * 127 - 100) < 0.5f, "the Digitakt's encoder moves the control");
        check(g_automate[freq] == 1, "the host is told the control moved");
        q.process(10);
        check(q.sent().empty(), "the value from the Digitakt is not sent back");

        // A pad: note 60 on channel 1, then its note-off.
        q.midi(0x90, 60, 110);
        q.process(1);
        q.midi(0x80, 60, 0);
        q.process(1);
        s = q.sent();
        check(s.size() == 2 && s[0].kind == dtb::midi::kNoteOn && s[0].a == 60 && s[0].b == 110 && s[1].kind == dtb::midi::kNoteOff,
              "a pad plays the Digitakt track");

        // Source = Track 3: channel 3 gets the notes, the controls send nothing for the switch.
        q.setPlain(1, 3, 20);
        q.process(400);
        q.midi(0x90, 62, 90);
        q.process(1);
        s = q.sent();
        check(s.size() == 1 && s[0].channel == 2 && s[0].a == 62, "Source Track 3: notes on channel 3, no CCs on the switch");

        // The text lines (display parameters after the controls).
        const int statusIdx = kStatusIdx, sampleIdx = statusIdx + 1;
        char text[256] = "";
        q.e->dispatcher(q.e, effGetParamDisplay, statusIdx, 0, text, 0);
        check(std::string(text) == "Not running", "status line: the desktop bridge is not running");
        q.setPlain(1, 1, 20);   // Track 1
        const int requests = dtb::midi::g_requests;
        q.process(2);
        check(dtb::midi::g_requests > requests, "a Source change asks for the sample names");
        q.e->dispatcher(q.e, effGetParamDisplay, sampleIdx, 0, text, 0);
        check(std::string(text) == "BD Booming", "sample line: the track's sample name");
        std::memset(g_automate, 0, sizeof g_automate);
        dtb::midi::g_serial = 2;   // the sample changed on the Digitakt
        q.process(1);
        check(g_automate[sampleIdx] == 1, "a new sample name is told to the MPC");
        q.process(5);
        check(g_automate[sampleIdx] == 1 && g_automate[statusIdx] == 0, "unchanged lines are not told again");

        // Read: no requests while nothing changes; each press (either way) asks once.
        const int readIdx = sampleIdx + 1;
        int before = dtb::midi::g_requests;
        q.process(50);
        check(dtb::midi::g_requests == before, "no sample-name requests while nothing changes");
        q.setPlain(readIdx, 1, 1);
        q.process(2);
        check(dtb::midi::g_requests == before + 1, "Read on: one request");
        q.setPlain(readIdx, 0, 1);
        q.process(2);
        check(dtb::midi::g_requests == before + 2, "Read off: one more");
        q.setPlain(1, 3, 20);
        q.process(1);
        q.midi(0x90, 62, 90);   // held through the end (released by unload, checked below)
        q.process(1);
        q.sent();
        qPort = q.port;
    }
    // q was destroyed with note 62 held: its port got the note-off.
    dtb::midi::OutEvent o;
    bool released = false;
    while (qPort && qPort->out.pop(o)) released |= o.kind == dtb::midi::kNoteOff && o.a == 62 && o.channel == 2;
    check(released, "unload releases a held note");

    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
