// test_plugin.cpp - the whole DT Track plugin through its VST2 interface, with the MIDI
// worker replaced by plain ports this test reads (no thread, no ALSA). Checks the glue:
// project load sends nothing, a turned control sends its CC on the track's channel, the
// Digitakt's encoder moves a control and tells the host, notes reach the port.
//
// Built by run.sh with src/DTTrack.cpp and src/bridge.cpp (its desktop stub: silence).
#include "midi.h"
#include "bridge.h"
#include "cc_params.h"
#include "mpc_link.h"
#include "mpc_vst2_abi.h"

#include <cstdio>
#include <cmath>
#include <atomic>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include <chrono>
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>

extern "C" AEffect* VSTPluginMain(audioMasterCallback host);

// ---- the stand-in for midi.cpp ----
namespace dtb::midi {
Port g_ports[128];   // one per Plug the test creates
int g_next = 0;
Port* acquire() { Port* p = &g_ports[g_next++]; p->used.store(1); return p; }
void release(Port* p) { if (p) p->used.store(0); }
State g_state = kConnected;
const char* g_name = "BD Booming";
uint32_t g_serial = 1;
int g_requests = 0;
State state(int) { return g_state; }
bool sampleName(int, int track, char* out, int cap, uint32_t* serial)
{
    if (serial) *serial = g_serial;
    if (track != 0) return false;
    if (out && cap > 0) { std::strncpy(out, g_name, (size_t) cap - 1); out[cap - 1] = 0; }
    return true;
}
void requestSamples(int) { ++g_requests; }
} // namespace dtb::midi

namespace {

int g_failures = 0;
void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

std::atomic<int> g_automate[128] = {};   // audioMasterAutomate calls per parameter index
VstIntPtr host(AEffect*, VstInt32 opcode, VstInt32 index, VstIntPtr, void*, float)
{
    if (opcode == audioMasterVersion) return 2400;
    if (opcode == audioMasterAutomate && index >= 0 && index < 128) ++g_automate[index];
    return 0;
}
void clearAutomate() { for (auto& a : g_automate) a.store(0); }

// This device is the one there, and the instance made last has no choice yet (so it takes it).
void plugIn(dtb::Device d)
{
    dtb::testSetDevice(d);
    dtb::setWant(dtb::testLastSlot(), 0);
}

constexpr int kBlock = 128;
constexpr int kFirstCc = 4;   // Volume, Source, Extra, Transpose, then cc_params.h's table
constexpr int kLegacyCc = 24;   // controls right after Transpose; the rest (LFO3) after Read
constexpr int kStatusIdx = kFirstCc + kLegacyCc;   // 28
constexpr int kFirstLfo3 = kStatusIdx + 3;          // after Status, Sample, Read: 31
constexpr int kFirstFrame = kFirstLfo3 + 4;          // SrcView, FltView, FEnvView, Lfo1View..Lfo3View: 35..40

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

// A saved state with only the first `keep` parameters: 31 = before LFO3, 41 = before the source set.
std::vector<uint8_t> oldChunk(const std::vector<uint8_t>& full, int keep = 31)
{
    std::vector<uint8_t> out(full.begin(), full.begin() + 12);
    size_t pos = 12;
    uint32_t kept = 0;
    for (int k = 0; k < keep; ++k, ++kept)
    {
        const size_t len = 1 + full[pos] + 8;
        out.insert(out.end(), full.begin() + (long) pos, full.begin() + (long) (pos + len));
        pos += len;
    }
    for (int i = 0; i < 4; ++i) out[8 + i] = (uint8_t) (kept >> (8 * i));
    out.insert(out.end(), {0, 0, 0, 0});   // no extra state
    return out;
}

// ---- the source set (41..61) and the MIDI choice (62)
constexpr int kSrc = 41, kMidiIdx = 62, kNumSrc = 21;

uint32_t maskOf(AEffect* e)
{
    uint32_t m = 0;
    for (int s = 0; s < kNumSrc; ++s)
        if (e->getParameter(e, kSrc + s) >= 0.5f) m |= 1u << s;
    return m;
}
void setSrc(Plug& p, int s, bool on) { p.e->setParameter(p.e, kSrc + s, on ? 1.0f : 0.0f); }
void setMidi(Plug& p, int choice) { p.e->setParameter(p.e, kMidiIdx, choice / 17.0f); }
std::vector<uint8_t> saveChunk(Plug& p)
{
    void* chunk = nullptr;
    const VstIntPtr size = p.e->dispatcher(p.e, effGetChunk, 0, 0, &chunk, 0);
    return std::vector<uint8_t>((uint8_t*) chunk, (uint8_t*) chunk + size);
}
void loadChunk(Plug& p, const std::vector<uint8_t>& c)
{
    p.e->dispatcher(p.e, effSetChunk, 0, (VstIntPtr) c.size(), (void*) c.data(), 0);
}

// ---- GLOBAL (64): Volume shared by the linked instances (volume_link.h)
constexpr int kGlobalIdx = 64;
constexpr int kHoldBlocks = 22050 / kBlock + 2;   // past the load hold
float volumeOf(Plug& p) { return p.e->getParameter(p.e, 0) * 46.0f - 40.0f; }
void setVolume(Plug& p, float dB) { p.e->setParameter(p.e, 0, (dB + 40.0f) / 46.0f); }
bool near(float a, float b) { return std::fabs(a - b) < 0.06f; }

void testGlobalVolume()
{
    Plug a, b;
    check(paramName(a.e, kGlobalIdx) == "Global" && a.e->getParameter(a.e, kGlobalIdx) >= 0.5f &&
          a.e->dispatcher(a.e, effCanBeAutomated, kGlobalIdx, 0, nullptr, 0) == 0,
          "global_param: Global at 64, on by default, not automatable");
    a.process(kHoldBlocks);
    b.process(kHoldBlocks);
    clearAutomate();
    setVolume(a, -10.0f);
    a.process();
    b.process();
    check(near(volumeOf(b), -10.0f) && g_automate[0] == 1, "global_follow: Volume on A moves B and tells the host");
    a.process(5);
    b.process(5);
    check(near(volumeOf(a), -10.0f) && g_automate[0] == 1, "global_settled: nothing bounces back");

    Plug c;
    c.e->setParameter(c.e, kGlobalIdx, 0.0f);
    c.process(kHoldBlocks);
    setVolume(a, -5.0f);
    a.process();
    b.process();
    c.process();
    check(near(volumeOf(b), -5.0f) && near(volumeOf(c), 0.0f), "global_off: an instance with Global off keeps its Volume");

    Plug d;
    d.process(kHoldBlocks);
    check(near(volumeOf(d), -5.0f), "global_new: a new instance takes the group value");

    // The MPC's prepare nudge of parameter 0 (to 1.0 and straight back) stays local.
    const float prev = a.e->getParameter(a.e, 0);
    a.e->setParameter(a.e, 0, 1.0f);
    a.e->setParameter(a.e, 0, prev);
    a.process();
    b.process();
    check(near(volumeOf(a), -5.0f) && near(volumeOf(b), -5.0f), "global_nudge: parameter 0's nudge reaches no one");

    // A project load: the saved Volume wins over the group.
    std::vector<uint8_t> saved;
    {
        Plug e;   // (never processed: it publishes nothing)
        setVolume(e, 2.0f);
        saved = saveChunk(e);
    }
    loadChunk(b, saved);
    for (int i = 0; i < kHoldBlocks; ++i) { a.process(); b.process(); d.process(); }
    check(near(volumeOf(b), 2.0f) && near(volumeOf(a), 2.0f) && near(volumeOf(d), 2.0f),
          "global_load: a loaded instance's saved Volume wins, the others follow");

    // A program change (program 0 sets Volume 0 dB): the linked instance takes the group value back.
    a.e->dispatcher(a.e, effSetProgram, 0, 0, nullptr, 0);
    for (int i = 0; i < kHoldBlocks; ++i) { a.process(); b.process(); }
    check(near(volumeOf(a), 2.0f) && near(volumeOf(b), 2.0f), "global_program: a program change adopts the group value");
}

// ---- REC (65..68): Rec, Rec All (linked), Rec Int (linked), the REC line (recorder.h)
constexpr int kRecIdx = 65, kRecAllIdx = 66, kRecIntIdx = 67, kRecLineIdx = 68;

std::string displayOf(Plug& p, int index)
{
    char text[64] = "";
    p.e->dispatcher(p.e, effGetParamDisplay, index, 0, text, 0);
    return text;
}

void testRec()
{
    char tmpl[] = "/tmp/dtt_plug_rec_XXXXXX";
    const std::string root = mkdtemp(tmpl);
    setenv("DTTRACK_REC_DIR", root.c_str(), 1);
    {
        Plug a, b;
        bool names = paramName(a.e, kRecIdx) == "Rec" && paramName(a.e, kRecAllIdx) == "Rec All" &&
                     paramName(a.e, kRecIntIdx) == "Rec Int" && paramName(a.e, kRecLineIdx) == "Rec Line";
        for (int i = kRecIdx; i <= kRecLineIdx; ++i)
            names = names && a.e->dispatcher(a.e, effCanBeAutomated, i, 0, nullptr, 0) == 0 && a.e->getParameter(a.e, i) == 0.0f;
        check(names, "rec_params: Rec, Rec All, Rec Int, Rec Line at 65..68, off, not automatable");

        // Nothing armed: no line, no folder, however long it runs.
        for (int i = 0; i < 1000; ++i) { a.process(); b.process(); }
        check(displayOf(a, kRecLineIdx) == " ", "rec_idle: the REC line is empty with nothing armed");
        struct stat st;
        check(stat((root + "/DT Track Recordings").c_str(), &st) != 0, "rec_idle: no folder made");

        // ALL and INT follow from one instance to the other.
        a.e->setParameter(a.e, kRecAllIdx, 1.0f);
        a.e->setParameter(a.e, kRecIntIdx, 1.0f);
        for (int i = 0; i < kHoldBlocks; ++i) { a.process(); b.process(); }
        check(b.e->getParameter(b.e, kRecAllIdx) >= 0.5f && b.e->getParameter(b.e, kRecIntIdx) >= 0.5f,
              "rec_all_linked: ALL and INT turned on in A are on in B");
        b.e->setParameter(b.e, kRecAllIdx, 0.0f);
        a.process(); b.process(); a.process();
        check(a.e->getParameter(a.e, kRecAllIdx) < 0.5f, "rec_all_linked: ALL turned off in B is off in A");
        bool cleared = false;   // (ALL had armed them: wait for the recorder to clear the line)
        for (int i = 0; i < 400 && !cleared; ++i)
        {
            a.process();
            b.process();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            cleared = displayOf(a, kRecLineIdx) == " ";
        }
        check(cleared, "rec_all_off: nothing armed again, the line clears");

        // Rec on: the line says where the take would go, and the host is told.
        clearAutomate();
        a.e->setParameter(a.e, kRecIdx, 1.0f);
        bool shown = false;
        for (int i = 0; i < 400 && !shown; ++i)
        {
            a.process();
            b.process();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            shown = displayOf(a, kRecLineIdx).rfind("REC -> Internal", 0) == 0;
        }
        a.process();   // (the text can change between a block and the read above: the next block tells)
        check(shown && g_automate[kRecLineIdx] >= 1, "rec_line: Rec on shows the drive and tells the host");
        check(displayOf(b, kRecLineIdx).rfind("REC -> Internal", 0) == 0, "rec_line: every instance shows it");
    }
    std::string cmd = "rm -rf '" + root + "'";
    check(std::system(cmd.c_str()) == 0, "rec: temp folder removed");
}

void testSourceSet()
{
    {
        Plug p;
        bool names = paramName(p.e, kSrc) == "Src Main" && paramName(p.e, kSrc + 1) == "Src 1" &&
                     paramName(p.e, kSrc + 16) == "Src 16" && paramName(p.e, kSrc + 17) == "Src Delay" &&
                     paramName(p.e, kSrc + 20) == "Src Input" && paramName(p.e, kMidiIdx) == "MIDI";
        bool autom = p.e->dispatcher(p.e, effCanBeAutomated, kMidiIdx, 0, nullptr, 0) == 1;
        for (int s = 0; s < kNumSrc; ++s) autom &= p.e->dispatcher(p.e, effCanBeAutomated, kSrc + s, 0, nullptr, 0) == 0;
        check(names && autom && maskOf(p.e) == 1u << 1, "new_params: Src Main..Src Input, MIDI at 41..62; default {Track 1}");
    }
    {
        // Old projects: Source is the set.
        Plug a;
        a.setPlain(1, 3, 20);
        const std::vector<uint8_t> full = saveChunk(a);
        Plug b, c;
        loadChunk(b, oldChunk(full, 41));
        loadChunk(c, oldChunk(full, 31));
        b.process(400);
        c.process(400);
        check(maskOf(b.e) == 1u << 3 && maskOf(c.e) == 1u << 3, "old_chunk_track3: Source = Track 3 loads as {Track 3}");
        Plug m;
        m.setPlain(1, 0, 20);
        Plug d;
        loadChunk(d, oldChunk(saveChunk(m), 41));
        d.process(10);
        check(maskOf(d.e) == 1u, "old_chunk_main: Source = Main loads as {Main}");
    }
    {
        // A new project: the set survives save, load and the MPC writing the values again.
        Plug a;
        a.setPlain(1, 5, 20);   // a stale legacy Source
        setSrc(a, 5, false);
        setSrc(a, 2, true);
        setSrc(a, 7, true);
        setSrc(a, 17, true);
        a.process(2);
        const uint32_t set = (1u << 2) | (1u << 7) | (1u << 17);
        check(maskOf(a.e) == set, "new_set: toggles build {Track 2, Track 7, Delay}");
        const std::vector<uint8_t> saved = saveChunk(a);
        Plug b;
        b.process(2);
        loadChunk(b, saved);
        b.process(2);
        check(maskOf(b.e) == set, "new_chunk_roundtrip: the set loads back");
        b.e->setParameter(b.e, 1, a.e->getParameter(a.e, 1));
        b.process(2);
        check(maskOf(b.e) == set, "replay_keeps_set: the same Source written again changes nothing");

        // The MPC's load shape: values written one by one in index order, blocks in between, then all again.
        float v[64];
        for (int k = 0; k < 64; ++k) v[k] = a.e->getParameter(a.e, k);
        Plug c;
        c.process(2);
        for (int k = 0; k < 64; ++k) { c.e->setParameter(c.e, k, v[k]); c.process(1); }
        for (int k = 0; k < 64; ++k) { c.e->setParameter(c.e, k, v[k]); c.process(1); }
        check(maskOf(c.e) == set, "stepwise_load_then_replay: the set survives the MPC's writes");

        b.setPlain(1, 9, 20);
        b.process(2);
        check(maskOf(b.e) == 1u << 9, "legacy_change_collapses: a new Source value makes the set that source");
    }
    {
        Plug p;
        setSrc(p, 1, false);
        setSrc(p, 2, true);
        setSrc(p, 7, true);
        p.process(400);
        clearAutomate();
        setSrc(p, 0, true);
        p.process(2);
        check(maskOf(p.e) == 1u, "main_exclusive: Main on turns the others off");
        bool told = g_automate[kSrc] == 1 && g_automate[kSrc + 2] == 1 && g_automate[kSrc + 7] == 1;
        int others = 0;
        for (int s = 0; s < kNumSrc; ++s) if (s != 0 && s != 2 && s != 7) others += g_automate[kSrc + s];
        check(told && others == 0, "pads_redraw: each changed toggle told once, the others not");
        setSrc(p, 4, true);
        p.process(2);
        check(maskOf(p.e) == 1u << 4, "main_exclusive: a Track on turns Main off");
    }
    {
        // Main tapped from another thread while process() runs: never an empty set.
        Plug p;
        p.process(2);
        bool ok = true;
        for (int round = 0; round < 200 && ok; ++round)
        {
            std::atomic<bool> done{false};
            std::thread tap([&] {
                for (int i = 0; i < 10; ++i) { setSrc(p, 3, true); setSrc(p, 0, true); }
                done = true;
            });
            while (!done) p.process(1);
            tap.join();
            p.process(1);
            ok = maskOf(p.e) == 1u;
        }
        check(ok, "main_tap_race: Main tapped last is the whole set");
    }
    {
        Plug p;
        p.process(400);
        p.sent();
        setSrc(p, 1, false);
        setSrc(p, 5, true);
        p.process(2);
        p.sent();
        p.midi(0x90, 60, 100);
        p.process(1);
        auto s = p.sent();
        check(s.size() == 1 && s[0].kind == dtb::midi::kNoteOn && s[0].channel == 4, "midi_follows_track: Auto plays Track 5");
        setSrc(p, 6, true);
        p.process(2);
        p.sent();
        p.midi(0x90, 61, 100);
        p.process(1);
        bool none = true;
        for (auto& o : p.sent()) none &= o.kind != dtb::midi::kNoteOn;
        check(none, "midi_follows_track: Auto with two Tracks sends no notes");
        setMidi(p, 7);   // Track 6
        p.process(2);
        p.sent();
        p.midi(0x90, 62, 100);
        p.process(1);
        s = p.sent();
        check(s.size() == 1 && s[0].kind == dtb::midi::kNoteOn && s[0].channel == 5, "midi_follows_track: MIDI = Track 6");
    }
    {
        Plug p;
        p.process(400);
        const int before = dtb::midi::g_requests;
        for (int c = 0; c < 18; ++c) { setMidi(p, c); p.process(1); }
        setSrc(p, 4, true);
        setSrc(p, 4, false);
        p.process(10);
        check(dtb::midi::g_requests == before, "no_read_on_midi_change: MIDI sweep and pads read no names");
        p.setPlain(30, 1, 1);   // Read
        p.process(2);
        check(dtb::midi::g_requests == before + 1, "no_read_on_midi_change: Read still reads");
    }
    {
        // After a load the toggles are told again once the MPC's load hold is over.
        Plug a;
        setSrc(a, 3, true);
        const std::vector<uint8_t> saved = saveChunk(a);
        Plug b;
        b.process(400);
        loadChunk(b, saved);
        clearAutomate();
        b.process(400);
        bool all = true;
        for (int s = 0; s < kNumSrc; ++s) all &= g_automate[kSrc + s] >= 1;
        check(all, "toggles_told_after_load: every pad is told again after the load hold");

        // Budget: 25 encoder CCs and a pad change in one block; all told within a few blocks, once each.
        b.process(20);
        clearAutomate();
        const uint8_t ccs[] = {74, 75, 77, 71, 79, 81, 90, 89, 16, 20, 21, 23, 84, 85, 12, 57,
                               102, 109, 106, 112, 119, 116, 78, 86, 29};
        for (uint8_t cc : ccs) b.port->in.push(dtb::midi::InCC{cc, 3});
        setSrc(b, 0, true);
        b.process(4);
        check(g_automate[kSrc] == 1 && g_automate[kSrc + 1] == 1 && g_automate[kSrc + 3] == 1,
              "toggles_budget: pads told once even when 25 encoder moves come in the same block");
        b.sent();
    }
    {
        // The status line warns about a pair another live instance also plays (the test plays the
        // bridge's part).
        dtb::testSetState(dtb::kStreaming);
        Plug p;
        dtb::InstanceStats* slot = dtb::testLastSlot();
        p.process(400);
        clearAutomate();
        slot->othersMask.store(1u << 1);
        p.process(2);
        char text[64] = "";
        p.e->dispatcher(p.e, effGetParamDisplay, kStatusIdx, 0, text, 0);
        check(std::string(text) == "Track 1 also on another DT" && g_automate[kStatusIdx] >= 1,
              "status_warns: Track 1 on another instance too");
        clearAutomate();
        slot->othersMask.store(0);
        p.process(2);
        p.e->dispatcher(p.e, effGetParamDisplay, kStatusIdx, 0, text, 0);
        check(std::string(text) == "Connected: Digitakt II" && g_automate[kStatusIdx] >= 1, "status_warns: gone when the other stops");
        setSrc(p, 1, false);
        p.process(2);
        p.e->dispatcher(p.e, effGetParamDisplay, kStatusIdx, 0, text, 0);
        check(std::string(text) == "No source on", "status_no_source: nothing on");
        setSrc(p, 3, true);
        setSrc(p, 4, true);
        p.process(2);
        p.e->dispatcher(p.e, effGetParamDisplay, kStatusIdx + 1, 0, text, 0);
        check(std::string(text) == "MIDI off: several tracks", "sample_line: Auto with two tracks says why");

        // A first Digitakt on the port (device.h).
        plugIn(dtb::kDigitakt1);
        p.process(2);
        p.e->dispatcher(p.e, effGetParamDisplay, kStatusIdx, 0, text, 0);
        check(std::string(text) == "Connected: Digitakt 1", "dt1_status: names the first Digitakt");
        p.e->dispatcher(p.e, effGetParamDisplay, ccIndex("x_chorus"), 0, text, 0);
        check(std::string(text) == "n/a", "dt1_display: Chorus is n/a on a DT1");
        p.e->dispatcher(p.e, effGetParamDisplay, ccIndex("l3_speed"), 0, text, 0);
        check(std::string(text) == "n/a", "dt1_display: LFO3 is n/a on a DT1");
        p.e->dispatcher(p.e, effGetParamDisplay, ccIndex("a_attack"), 0, text, 0);
        check(std::string(text) != "n/a", "dt1_display: Attack is there");
        setSrc(p, 9, true);
        p.process(2);
        p.e->dispatcher(p.e, effGetParamDisplay, kStatusIdx, 0, text, 0);
        check(std::string(text) == "Track 9: not on Digitakt 1", "dt1_status: Track 9 is not on a DT1");
        setSrc(p, 9, false);
        setMidi(p, 10);   // Track 9
        p.process(2);
        p.e->dispatcher(p.e, effGetParamDisplay, kStatusIdx + 1, 0, text, 0);
        check(std::string(text) == "T9: unsupported on Digitakt 1", "dt1_sample_line: MIDI Track 9 is unsupported");
        setMidi(p, 13);   // Track 12
        clearAutomate();
        p.process(2);
        p.e->dispatcher(p.e, effGetParamDisplay, kStatusIdx + 1, 0, text, 0);
        check(std::string(text) == "T12: unsupported on Digitakt 1" && g_automate[kStatusIdx + 1] >= 1,
              "dt1_sample_line: switching to Track 12 tells the MPC the new text");
        setMidi(p, 0);
        plugIn(dtb::kDigitakt2);
        slot->othersMask.store(0);
        dtb::testSetState(dtb::kStopped);
    }
}

// Several devices (units.h): an instance takes the first one and stays with it, there or not.
void testStaysWithItsUnit()
{
    const dtb::Ident dt2 = dtb::makeIdent(dtb::kDigitakt2, "one"), ar = dtb::makeIdent(dtb::kRytm2, "two");
    dtb::testSetState(dtb::kStreaming);
    dtb::testSetUnit(0, dt2);
    Plug p;
    dtb::InstanceStats* slot = dtb::testLastSlot();
    p.process(2);
    check(slot->unit.load() == 0 && slot->want.load() == dt2, "stays: a new instance takes the first device and remembers it");
    dtb::testSetUnit(1, ar);
    p.process(2);
    check(slot->unit.load() == 0, "stays: another device came, nothing changes");
    dtb::testSetUnit(0, 0);
    p.process(2);
    check(slot->unit.load() == -1 && slot->want.load() == dt2, "stays: its device is unplugged: it waits, it does not take the other");
    check(p.e->getParameter(p.e, 94) == 0.0f, "stays: its screen stays the Digitakt II's");
    dtb::testSetUnit(2, dt2);
    p.process(2);
    check(slot->unit.load() == 2, "stays: back at another place, it plays again");
    Plug q;
    dtb::InstanceStats* second = dtb::testLastSlot();
    dtb::setWant(second, ar);
    q.process(2);
    check(second->unit.load() == 1 && q.e->getParameter(q.e, 94) == 1.0f && p.e->getParameter(p.e, 94) == 0.0f,
          "stays: two instances, each its own device and screen");
    dtb::testSetUnit(1, 0);
    dtb::testSetUnit(2, 0);
    dtb::testSetDevice(dtb::kDigitakt2);
    dtb::testSetState(dtb::kStopped);
}

// DEVICE (95), shown while there is another device to switch to (Devices, 96); the choice is saved with the project.
void testDeviceButton()
{
    constexpr int kDevice = 95, kDevices = 96, kRytmIdx = 94;
    const dtb::Ident dt2 = dtb::makeIdent(dtb::kDigitakt2, "one"), ar = dtb::makeIdent(dtb::kRytm2, "two");
    auto show = [](Plug& p, int i) {
        char text[64] = "";
        p.e->dispatcher(p.e, effGetParamDisplay, i, 0, text, 0);
        return std::string(text);
    };
    auto press = [](Plug& p) { p.e->setParameter(p.e, kDevice, p.e->getParameter(p.e, kDevice) >= 0.5f ? 0.0f : 1.0f); };
    dtb::testSetState(dtb::kStreaming);
    dtb::testSetUnit(0, dt2);
    std::vector<uint8_t> onRytm, onDt2;
    {
        Plug p;
        check(paramName(p.e, kDevice) == "Device" && paramName(p.e, kDevices) == "Devices" &&
                  p.e->dispatcher(p.e, effCanBeAutomated, kDevice, 0, nullptr, 0) == 0 &&
                  p.e->dispatcher(p.e, effCanBeAutomated, kDevices, 0, nullptr, 0) == 0, "device: Device and Devices, not automatable");
        p.process(kHoldBlocks);
        check(p.e->getParameter(p.e, kDevices) == 0.0f && show(p, kStatusIdx) == "Connected: Digitakt II", "device: one device: no button, the line as before");
        press(p);
        p.process(2);
        check(show(p, kStatusIdx) == "Connected: Digitakt II" && p.e->getParameter(p.e, kDevices) == 0.0f, "device: a press with one device does nothing");
        clearAutomate();
        dtb::testSetUnit(1, ar);
        p.process(2);
        check(p.e->getParameter(p.e, kDevices) == 1.0f && g_automate[kDevices] == 1 && g_automate[kStatusIdx] == 1 &&
                  show(p, kStatusIdx) == "Connected: Digitakt II 1/2", "device: a second one: the button shows, the line counts them");

        p.sent();
        p.midi(0x90, 60, 100);
        p.process(1);
        clearAutomate();
        press(p);
        p.process(2);
        auto s = p.sent();
        check(s.size() == 2 && s[0].kind == dtb::midi::kNoteOn && s[0].unit == 0 && s[1].kind == dtb::midi::kNoteOff && s[1].unit == 0 && s[1].a == 60,
              "device: a press releases the held note on the old device, and sends the new one nothing");
        check(show(p, kStatusIdx) == "Connected: Rytm MKII 2/2" && g_automate[kStatusIdx] >= 1 && p.e->getParameter(p.e, kRytmIdx) == 1.0f,
              "device: the line and the pads are the Rytm's");
        p.midi(0x90, 60, 100);
        p.process(1);
        s = p.sent();
        check(s.size() == 1 && s[0].unit == 1 && s[0].a == 0, "device: notes go to the Rytm now");
        p.process(200);
        p.sent();
        p.setPlain(ccIndex("f_freq"), 40, 127);
        p.process(2);
        s = p.sent();
        check(s.size() == 1 && s[0].kind == dtb::midi::kCC && s[0].unit == 1, "device: and so do its knobs");
        onRytm = saveChunk(p);
        press(p);
        p.process(2);
        check(show(p, kStatusIdx) == "Connected: Digitakt II 1/2", "device: the next press goes round to the first");
        onDt2 = saveChunk(p);
    }
    {
        Plug p;
        loadChunk(p, onRytm);
        p.process(kHoldBlocks);
        check(show(p, kStatusIdx) == "Connected: Rytm MKII 2/2", "device_saved: a loaded project plays its device, not the first");
        loadChunk(p, onDt2);   // (its Device value is the other one: a load is no press)
        p.process(kHoldBlocks);
        check(show(p, kStatusIdx) == "Connected: Digitakt II 1/2", "device_saved: loading is no press");

        loadChunk(p, onRytm);
        dtb::testSetUnit(1, 0);
        p.process(kHoldBlocks);
        check(show(p, kStatusIdx) == "Rytm MKII not connected" && p.e->getParameter(p.e, kDevices) == 1.0f && p.e->getParameter(p.e, kRytmIdx) == 1.0f,
              "device_missing: it says so and waits; DEVICE offers the other one");
        p.sent();
        p.midi(0x90, 60, 100);
        p.process(2);
        check(p.sent().empty(), "device_missing: no MIDI anywhere");
        check(saveChunk(p).size() == onRytm.size() && dtb::testLastSlot()->want.load() == ar, "device_missing: saving keeps the choice");
        clearAutomate();
        dtb::testSetUnit(3, ar);
        p.process(2);
        check(show(p, kStatusIdx) == "Connected: Rytm MKII 2/2" && g_automate[kStatusIdx] >= 1, "device_missing: back, it plays again by itself");
        dtb::testSetUnit(3, 0);
        p.process(2);
        press(p);
        p.process(2);
        check(show(p, kStatusIdx) == "Connected: Digitakt II" && dtb::testLastSlot()->want.load() == dt2, "device_missing: DEVICE takes the one that is there");
    }
    {
        // A project from 1.4.0 or older: the extra state is the byte 1.
        std::vector<uint8_t> old(onRytm.begin(), onRytm.end() - 9 - 4);
        old.insert(old.end(), {1, 0, 0, 0, 1});
        dtb::testSetUnit(1, ar);
        Plug p;
        loadChunk(p, old);
        p.process(kHoldBlocks);
        check(show(p, kStatusIdx) == "Connected: Digitakt II 1/2", "device_old_project: no choice in it: the first device");
    }
    {
        // Two of one model, and one the MPC gave no stream.
        dtb::testSetUnit(1, dtb::makeIdent(dtb::kDigitakt2, "three"));
        Plug p, q;
        p.process(2);
        dtb::setWant(dtb::testLastSlot(), dtb::units().ident[1]);
        q.process(2);
        const std::string a = show(p, kStatusIdx), b = show(q, kStatusIdx);
        check((a == "Connected: Digitakt II A 1/2" && b == "Connected: Digitakt II B 2/2") ||
                  (a == "Connected: Digitakt II B 1/2" && b == "Connected: Digitakt II A 2/2"), "device: two Digitakt II: A and B");
        dtb::testSetUnit(1, ar);
        dtb::setWant(dtb::testLastSlot(), ar);
        dtb::testSetRefused(1, true);
        clearAutomate();
        p.process(2);
        q.process(2);
        check(show(q, kStatusIdx) == "Rytm MKII: USB refused" && show(p, kStatusIdx) == "Connected: Digitakt II 1/2", "device: no stream for the Rytm: only its instance says so");
        dtb::testSetRefused(1, false);
    }
    dtb::testSetUnit(1, 0);
    dtb::testSetDevice(dtb::kDigitakt2);
    dtb::testSetState(dtb::kStopped);
}

// BUILD: a new instance says it plays its source only after the MPC was told its pads, and a while later. The
// last one's word makes the script go back to the first track, and a pad told during that change lights on the
// first track's page (docs/feasibility.md step 16).
void testBuildOrder()
{
    namespace ml = dtb::mpclink;
    Plug first;
    first.process(400);
    const std::vector<uint8_t> state = saveChunk(first);
    ml::Link& l = ml::link();
    l.received('h', "1|1.0", dtb::nowSeconds());
    check(l.startBuild({8}, dtb::kDigitakt1, dtb::nowSeconds()), "build_order: started");
    l.received('N', "", dtb::nowSeconds());
    {
        Plug made;
        loadChunk(made, state);
        int appliedAt = -1, toldAt = -1, doneAt = -1;
        for (int b = 0; b < 600 && doneAt < 0; ++b)
        {
            clearAutomate();
            made.process(1);
            if (appliedAt < 0 && maskOf(made.e) == (1u << 8)) appliedAt = b;
            if (appliedAt >= 0) for (int s = 0; s < kNumSrc; ++s) if (g_automate[kSrc + s]) toldAt = b;
            l.tick(dtb::nowSeconds());
            if (l.progress().made == 1) doneAt = b;
        }
        const bool order = appliedAt >= 0 && toldAt >= 0 && doneAt >= 0 && (doneAt - toldAt) * kBlock >= 2205;
        if (!order) std::printf("      applied %d told %d done %d (blocks)\n", appliedAt, toldAt, doneAt);
        check(order, "build_order: done is said 50 ms or more after the last pad was told");
    }
    // An instance closed before it said so gives its source back.
    check(l.startBuild({5}, dtb::kDigitakt1, dtb::nowSeconds()), "build_order: started again");
    l.received('N', "", dtb::nowSeconds());
    {
        Plug gone;
        loadChunk(gone, state);
        for (int b = 0; b < 600 && maskOf(gone.e) != (1u << 5); ++b) gone.process(1);
        check(l.nextSource() == ml::kNoSource && l.building(), "build_order: taken, not said yet");
    }
    check(l.nextSource() == 5, "build_order: closed before saying so, the source is queued again");
    l.received('F', "test over", dtb::nowSeconds());
}

} // namespace

int main()
{
    testStaysWithItsUnit();
    testDeviceButton();
    {
        Plug p;
        bool none = true;
        for (int i = 0; i < p.e->numParams; ++i) none &= paramName(p.e, i) != "Mute";
        check(none, "no_mute: no Mute parameter");
    }
    {
        constexpr int kModelIdx = 63;
        Plug p;
        check(paramName(p.e, kModelIdx) == "Model" && p.e->dispatcher(p.e, effCanBeAutomated, kModelIdx, 0, nullptr, 0) == 0,
              "model: a hidden parameter, not automatable");
        plugIn(dtb::kDigitakt1);
        clearAutomate();
        p.process(2);
        char text[64] = "";
        p.e->dispatcher(p.e, effGetParamDisplay, kModelIdx, 0, text, 0);
        check(p.e->getParameter(p.e, kModelIdx) == 1.0f && g_automate[kModelIdx] >= 1 && std::string(text) == "Not supported on Digitakt 1",
              "model: 1 on a DT1, the host is told, the note names the device");
        plugIn(dtb::kDigitakt2);
        p.process(2);
        check(p.e->getParameter(p.e, kModelIdx) == 0.0f, "model: 0 on a Digitakt II");
        plugIn(dtb::kDigitakt1);
        p.process(2);
        dtb::testSetDevice(dtb::kNoDevice);
        p.process(2);
        check(p.e->getParameter(p.e, kModelIdx) == 1.0f, "model: still 1 while its DT1 is unplugged");
        plugIn(dtb::kNoDevice);
        p.process(2);
        check(p.e->getParameter(p.e, kModelIdx) == 0.0f, "model: 0 while no Digitakt is known");
        plugIn(dtb::kDigitakt2);
    }
    {
        // A Tonverk (device.h): its flag, both lines, notes to its 8 tracks, its CCs, its buses, and no MIDI port.
        constexpr int kAudioIdx = 69, kBuildIdx = 70, kPickIdx = 72, kTonverkIdx = 98, kDn2Idx = 99;
        Plug p;
        check(paramName(p.e, kTonverkIdx) == "Tonverk" && p.e->dispatcher(p.e, effCanBeAutomated, kTonverkIdx, 0, nullptr, 0) == 0 &&
                  paramName(p.e, kDn2Idx) == "Digitone II" && p.e->dispatcher(p.e, effCanBeAutomated, kDn2Idx, 0, nullptr, 0) == 0 &&
                  paramName(p.e, kAudioIdx) == "Audio Only" && p.e->dispatcher(p.e, effCanBeAutomated, kAudioIdx, 0, nullptr, 0) == 0,
              "tonverk, dn2: hidden parameters, not automatable");
        dtb::testSetState(dtb::kStreaming);
        plugIn(dtb::kTonverk);
        clearAutomate();
        p.process(400);
        p.sent();
        auto display = [&](int i) {
            char text[64] = "";
            p.e->dispatcher(p.e, effGetParamDisplay, i, 0, text, 0);
            return std::string(text);
        };
        auto value = [&](int i) { return p.e->getParameter(p.e, i); };
        check(value(kTonverkIdx) == 1.0f && g_automate[kTonverkIdx] >= 1 && value(63) == 1.0f && value(94) == 0.0f && value(97) == 0.0f &&
                  value(kDn2Idx) == 0.0f && value(kAudioIdx) == 0.0f, "tonverk: Tonverk 1, Model 1, the other flags 0");
        check(display(kStatusIdx) == "Connected: Tonverk (beta)", "tonverk: the status line");
        check(display(63) == "Not supported on Tonverk" && display(ccIndex("s_start")) == "n/a" && display(ccIndex("l1_wave")) == "n/a" &&
                  display(ccIndex("x_delay")) == "Send1 0" && display(ccIndex("x_chorus")) == "Send3 0", "tonverk: what it lacks, and its sends");
        setSrc(p, 3, true);
        setSrc(p, 1, false);
        setSrc(p, 9, true);   // Track 3 and Bus 1: a bus is no track, so Auto still plays Track 3
        p.process(2);
        p.sent();
        p.midi(0x90, 64, 100);
        p.process(1);
        auto played = p.sent();
        check(played.size() == 1 && played[0].kind == dtb::midi::kNoteOn && played[0].channel == 2 && played[0].a == 64, "tonverk: a note goes to Track 3's channel, pitched");
        p.midi(0x80, 64, 0);
        p.process(1);
        p.sent();
        p.setPlain(ccIndex("x_reverb"), 50, 127);
        p.process(2);
        auto out = p.sent();
        check(out.size() == 1 && out[0].kind == dtb::midi::kCC && out[0].channel == 2 && out[0].a == 45 && out[0].b == 50, "tonverk: Send 2 is CC 45");
        setSrc(p, 3, false);
        p.process(2);
        p.sent();
        p.midi(0x90, 64, 100);
        p.process(1);
        check(p.sent().empty(), "tonverk: a bus alone gets no notes");
        p.e->setParameter(p.e, kBuildIdx, 1.0f);
        p.process(2);
        bool picks = true;
        for (int s = 0; s < 21; ++s) picks &= (value(kPickIdx + s) > 0.5f) == (s >= 1 && s <= 8);
        check(picks, "tonverk: BUILD picks Tracks 1-8 by itself, no buses");
        p.e->setParameter(p.e, kBuildIdx, 0.0f);

        // No MIDI port: after three seconds of stream the knobs give way to a note; they return with the port.
        setSrc(p, 1, true);
        setSrc(p, 9, false);
        dtb::midi::g_state = dtb::midi::kSearching;
        p.process(2 * 44100 / kBlock);
        check(value(kAudioIdx) == 0.0f && display(kStatusIdx) == "Connected, MIDI port not found", "tonverk: no port: said at once, the knobs stay for a while");
        clearAutomate();
        p.process(2 * 44100 / kBlock);
        check(value(kAudioIdx) == 1.0f && g_automate[kAudioIdx] >= 1 && display(kAudioIdx) == "No MIDI port on Tonverk", "tonverk: no port for 3 s: the skin is told");
        dtb::midi::g_state = dtb::midi::kConnected;
        p.process(2);
        check(value(kAudioIdx) == 0.0f && display(kStatusIdx) == "Connected: Tonverk (beta)", "tonverk: the port came: the knobs are back");

        // A Digitone II: the Digitakt II's screen, 16 tracks with notes, its CCs. A missing port does not hide its knobs.
        plugIn(dtb::kDigitone2);
        p.process(400);
        p.sent();
        check(value(kDn2Idx) == 1.0f && value(kTonverkIdx) == 0.0f && value(63) == 0.0f, "dn2: Digitone II 1, Model 0 (the Digitakt II's layout)");
        check(display(kStatusIdx) == "Connected: Digitone II (beta)" && display(kDn2Idx) == "Not supported on Digitone II" &&
                  display(ccIndex("s_tune")) == "n/a" && display(ccIndex("l1_dest")) == "n/a" && display(ccIndex("l3_speed")) == "n/a" &&
                  display(ccIndex("x_delay")) == "0", "dn2: the status line and what it lacks");
        setSrc(p, 16, true);
        setSrc(p, 1, false);
        p.process(2);
        p.sent();
        for (const int note : {60, 64}) p.midi(0x90, (uint8_t) note, 100);
        p.process(1);
        played = p.sent();
        check(played.size() == 2 && played[0].channel == 15 && played[0].a == 60 && played[1].a == 64, "dn2: a chord goes to Track 16's channel, pitched");
        p.setPlain(ccIndex("l1_speed"), 50 << 7 | 5, 16383);
        p.process(2);
        out = p.sent();
        check(out.size() == 1 && out[0].a == 102 && out[0].b == 50, "dn2: LFO speed is CC 102 alone, no LSB (58 is a SYN knob there)");
        dtb::midi::g_state = dtb::midi::kSearching;
        p.process(4 * 44100 / kBlock);
        check(value(kAudioIdx) == 0.0f && display(kStatusIdx) == "Connected, MIDI port not found", "dn2: no port: the status line says so, the knobs stay");
        dtb::midi::g_state = dtb::midi::kConnected;
        plugIn(dtb::kDigitakt2);
        p.process(2);
        check(value(kDn2Idx) == 0.0f && value(kTonverkIdx) == 0.0f && display(kStatusIdx) == "Connected: Digitakt II", "dn2, tonverk: 0 on a Digitakt II");
        dtb::testSetState(dtb::kStopped);
    }

    {
        // An Analog Rytm MKII (device.h): its flag, both lines, trigger notes, its CCs, the shared outputs.
        constexpr int kRytmIdx = 94;
        Plug p;
        check(paramName(p.e, kRytmIdx) == "Rytm" && p.e->dispatcher(p.e, effCanBeAutomated, kRytmIdx, 0, nullptr, 0) == 0,
              "rytm: a hidden parameter, not automatable");
        dtb::testSetState(dtb::kStreaming);
        plugIn(dtb::kRytm2);
        p.process(400);
        p.sent();
        auto display = [&](int i) {
            char text[64] = "";
            p.e->dispatcher(p.e, effGetParamDisplay, i, 0, text, 0);
            return std::string(text);
        };
        check(p.e->getParameter(p.e, kRytmIdx) == 1.0f && p.e->getParameter(p.e, 63) == 1.0f && p.e->getParameter(p.e, 69) == 0.0f,
              "rytm: Rytm 1, Model 1 (the small layout), Audio Only 0");
        check(display(kStatusIdx) == "Connected: Rytm MKII (beta)" && display(kStatusIdx + 1) == "MIDI: BD", "rytm: both lines");
        check(display(kRytmIdx) == "Not supported on Rytm MKII", "rytm: the LFO2 page's note");
        check(p.port->target.load() == dtb::midi::Port::targetOf(0, 0), "rytm: the MIDI port is on its device, channel 1");
        check(display(ccIndex("s_length")) == "End 120" && display(ccIndex("l1_dest")) == "n/a", "rytm: Length reads as its END, no destination");
        setSrc(p, 8, true);
        setSrc(p, 1, false);
        clearAutomate();
        p.process(2);
        check(display(kStatusIdx + 1) == "MIDI: CY (CB: MIDI Track 12)" && g_automate[kStatusIdx + 1] >= 1, "rytm: pad CY/CB plays CY (Auto)");
        p.sent();
        p.midi(0x90, 60, 100);
        p.process(1);
        auto played = p.sent();
        check(played.size() == 1 && played[0].kind == dtb::midi::kNoteOn && played[0].channel == 10 && played[0].a == 10 && played[0].b == 100,
              "rytm: an MPC note on pad CY/CB is CY's trigger: note 10 on channel 11");
        p.midi(0x80, 60, 0);
        p.process(1);
        p.sent();
        setMidi(p, 12);   // Track 11: CY again, without the hint
        clearAutomate();
        p.process(2);
        check(display(kStatusIdx + 1) == "MIDI: CY" && g_automate[kStatusIdx + 1] >= 1, "rytm: the same track picked by hand: the MPC is told the new text");
        setMidi(p, 13);   // Track 12
        p.process(400);
        p.sent();
        p.midi(0x90, 72, 90);
        p.process(1);
        played = p.sent();
        check(played.size() == 1 && played[0].channel == 11 && played[0].a == 11, "rytm: MIDI Track 12 plays CB: note 11 on channel 12");
        p.midi(0x80, 72, 0);
        p.process(1);
        p.sent();
        p.setPlain(ccIndex("s_level"), 50, 127);
        p.process(2);
        const auto out = p.sent();
        check(out.size() == 1 && out[0].kind == dtb::midi::kCC && out[0].channel == 11 && out[0].a == 31, "rytm: Track 12 (CB) gets Level as CC 31 on channel 12");
        setMidi(p, 0);
        plugIn(dtb::kDigitakt2);
        p.process(2);
        check(p.e->getParameter(p.e, kRytmIdx) == 0.0f && p.e->getParameter(p.e, 63) == 0.0f, "rytm: 0 on a Digitakt II");
        dtb::testSetState(dtb::kStopped);
    }

    {
        // The first Digitone (device.h): its flag for the skin, both lines, pitched notes, its CCs, 4 tracks.
        constexpr int kDn1Idx = 97;
        Plug p;
        check(paramName(p.e, kDn1Idx) == "Digitone" && p.e->dispatcher(p.e, effCanBeAutomated, kDn1Idx, 0, nullptr, 0) == 0,
              "dn1: a hidden parameter, not automatable");
        dtb::testSetState(dtb::kStreaming);
        plugIn(dtb::kDigitone1);
        clearAutomate();
        p.process(400);
        p.sent();
        auto display = [&](int i) {
            char text[64] = "";
            p.e->dispatcher(p.e, effGetParamDisplay, i, 0, text, 0);
            return std::string(text);
        };
        check(p.e->getParameter(p.e, kDn1Idx) == 1.0f && g_automate[kDn1Idx] >= 1 && p.e->getParameter(p.e, 63) == 1.0f &&
                  p.e->getParameter(p.e, 94) == 0.0f && p.e->getParameter(p.e, 69) == 0.0f,
              "dn1: Digitone 1, Model 1 (the small layout), Rytm 0, Audio Only 0");
        check(display(kStatusIdx) == "Connected: Digitone 1", "dn1: the status line");
        check(display(kDn1Idx) == "Not supported on Digitone 1" && display(ccIndex("s_tune")) == "n/a" && display(ccIndex("l1_dest")) == "n/a",
              "dn1: no SRC controls, no LFO destination");
        setSrc(p, 3, true);
        setSrc(p, 1, false);
        p.process(2);
        p.sent();
        for (const int note : {60, 64, 67}) p.midi(0x90, (uint8_t) note, 100);
        p.process(1);
        auto played = p.sent();
        bool chord = played.size() == 3;
        for (size_t i = 0; chord && i < 3; ++i)
            chord = played[i].kind == dtb::midi::kNoteOn && played[i].channel == 2 && played[i].a == (i == 0 ? 60 : i == 1 ? 64 : 67);
        check(display(kStatusIdx + 1) == "T3", "dn1: the line names the track, no sample");
        check(chord, "dn1: a chord goes to Track 3's channel, pitched");
        setSrc(p, 4, true);
        setSrc(p, 3, false);
        p.process(1);
        played = p.sent();
        int offs = 0;
        for (const auto& e : played) offs += e.kind == dtb::midi::kNoteOff && e.channel == 2;
        check(offs == 3, "dn1: a source change releases the whole chord");
        p.setPlain(ccIndex("f_freq"), 50, 127);
        p.process(2);
        const auto out = p.sent();
        check(out.size() == 1 && out[0].kind == dtb::midi::kCC && out[0].channel == 3 && out[0].a == 23, "dn1: Freq is CC 23 on Track 4's channel");
        setMidi(p, 6);   // Track 5: a MIDI track of the Digitone, drives external gear
        p.process(400);
        p.sent();
        p.midi(0x90, 60, 100);
        p.process(1);
        check(p.sent().empty() && display(kStatusIdx + 1) == "T5: unsupported on Digitone 1", "dn1: nothing to its MIDI tracks");
        setMidi(p, 0);
        plugIn(dtb::kDigitakt2);
        p.process(2);
        check(p.e->getParameter(p.e, kDn1Idx) == 0.0f, "dn1: 0 on a Digitakt II");
        dtb::testSetState(dtb::kStopped);
    }

    const int freq = ccIndex("f_freq");
    dtb::midi::Port* qPort = nullptr;   // the port of instance q below, read after q is gone
    {
        Plug p;
        check(paramName(p.e, 30) == "Read" && paramName(p.e, 27) == "LFO2 Wav" && paramName(p.e, 28) == "Status",
              "indices: Status 28, Read 30");
        check(paramName(p.e, 31) == "LFO3 Spd" && paramName(p.e, 32) == "LFO3 Dep" && paramName(p.e, 33) == "LFO3 Dst" &&
                  paramName(p.e, 34) == "LFO3 Wav",
              "indices: LFO3 is parameters 31..34");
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
        check(std::fabs(b.e->getParameter(b.e, 32) - 0.5f) < 0.001f && b.e->getParameter(b.e, 33) == 0.0f,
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
        check(named, "frame params: SrcView..Lfo3View at 35..40, not automatable");
        check(blank, "frame_text_blank: frame params show no text");
        // The pictures are gone: the frame parameters stay as inert placeholders.
        p.process(400);
        p.sent();
        float before[6];
        for (int i = 0; i < 6; ++i) before[i] = p.e->getParameter(p.e, kFirstFrame + i);
        clearAutomate();
        p.setPlain(freq, 10, 127);
        p.setPlain(ccIndex("l1_depth"), 100, 16383);
        p.process(2);
        p.port->in.push(dtb::midi::InCC{74, 100});
        p.process(2);
        bool inert = true;
        for (int i = 0; i < 6; ++i) inert &= g_automate[kFirstFrame + i] == 0 && p.e->getParameter(p.e, kFirstFrame + i) == before[i];
        check(inert, "frames_inert: controls no longer move or announce the frame parameters");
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
        clearAutomate();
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
        check(dtb::midi::g_requests == requests, "a Source change does not read the sample names (only connect and Read do)");
        q.e->dispatcher(q.e, effGetParamDisplay, sampleIdx, 0, text, 0);
        check(std::string(text) == "T1: BD Booming", "sample line: the MIDI track and its sample name");
        clearAutomate();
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

    testSourceSet();
    testRec();
    testGlobalVolume();
    testBuildOrder();
    {
        // Closing a project: nine instances alive, the audio thread running, then all closed while it
        // still runs (the host stops processing first), twice (the link thread stops and starts again).
        for (int round = 0; round < 2; ++round)
        {
            std::vector<Plug*> all;
            for (int i = 0; i < 9; ++i) all.push_back(new Plug);
            std::atomic<bool> stop{false};
            std::thread audio([&] {
                while (!stop.load()) for (Plug* q : all) q->process();
            });
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            stop.store(true);
            audio.join();
            for (Plug* q : all) delete q;
        }
        check(true, "teardown: nine instances closed together, twice");
    }
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
