// test_plugin.cpp - the whole DT Track plugin through its VST2 interface, with the MIDI
// worker replaced by plain ports this test reads (no thread, no ALSA). Checks the glue:
// project load sends nothing, a turned control sends its CC on the track's channel, the
// Digitakt's encoder moves a control and tells the host, notes reach the port.
//
// Built by run.sh with src/DTTrack.cpp and src/bridge.cpp (its desktop stub: silence).
#include "midi.h"
#include "cc_params.h"
#include "mpc_vst2_abi.h"

#include <cstdio>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

extern "C" AEffect* VSTPluginMain(audioMasterCallback host);

// ---- the stand-in for midi.cpp ----
namespace dtb::midi {
Port g_ports[4];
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
        if (!std::strcmp(dtb::cc::kDefs[i].id, id)) return kFirstCc + i;
    return -1;
}

} // namespace

int main()
{
    const int freq = ccIndex("f_freq");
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
        const int statusIdx = kFirstCc + dtb::cc::kCount, sampleIdx = statusIdx + 1;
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
    }
    // q was destroyed with note 62 held: its port got the note-off.
    dtb::midi::OutEvent o;
    bool released = false;
    while (dtb::midi::g_ports[1].out.pop(o)) released |= o.kind == dtb::midi::kNoteOff && o.a == 62 && o.channel == 2;
    check(released, "unload releases a held note");

    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
