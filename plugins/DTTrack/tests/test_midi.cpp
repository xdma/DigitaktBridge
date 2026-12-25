// test_midi.cpp - the MIDI worker against a fake ALSA sequencer and a fake Digitakt.
#include "midi.h"

#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

using namespace dtb;
using namespace dtb::midi;

namespace {

int g_failures = 0;
void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// ---- the fake sequencer ----

struct Sent
{
    int type, ch, a, b;
    std::vector<uint8_t> sysex;
};

struct Fake
{
    int client = 20;                 // the Digitakt's client id; -1: unplugged
    bool connected = false;
    std::vector<Sent> sent;
    std::deque<alsa::SeqEvent> input;
    std::deque<std::vector<uint8_t>> inputSysex;   // payloads for queued SysEx events (kept alive)
    int opens = 0, closes = 0;
    bool answerSysex = true;
    int ramReads = 0;                // RAM read requests seen
    int sampleSlotTrack1 = 131;
    std::string path1 = "/factory/Drums/BD Booming";
} g;

int fOpen(void** h, const char*, int, int) { ++g.opens; *h = &g; return 0; }
int fClose(void*) { ++g.closes; g.connected = false; return 0; }
int fSetName(void*, const char*) { return 0; }
int g_nextPort = 0;
int g_connectedTo = -1;
extern int g_rytm;
int fCreatePort(void*, const char*, unsigned caps, unsigned)
{
    // Owner-only ports: the MPC app must not be able to subscribe.
    if (caps & (alsa::kSeqCapSubsRead | alsa::kSeqCapSubsWrite)) return -1;
    return g_nextPort++;
}
int fConnectTo(void*, int, int client, int) { if (client < 0 || (client != g.client && client != g_rytm)) return -1; g.connected = true; g_connectedTo = client; return 0; }
int fConnectFrom(void*, int, int, int) { return 0; }
int fNonblock(void*, int) { return 0; }
// Like alsa_dl's findClient: the part matched inside the client's name (a Digitakt II's here; a
// first Digitakt's is "Elektron Digitakt").
// With `rytm` >= 0 an Analog Rytm MKII is there as well, as that client.
int g_rytm = -1;
int fFindClient(const char* part)
{
    if (std::strstr("Elektron Analog Rytm MKII", part)) return g_rytm;
    return std::strstr("Elektron Digitakt II", part) ? g.client : -1;
}

std::vector<uint8_t> reply(uint16_t seq, uint8_t opcode, const std::vector<uint8_t>& body)
{
    std::vector<uint8_t> msg = {0, 0, (uint8_t) (seq >> 8), (uint8_t) seq, (uint8_t) (opcode | 0x80)};
    msg.insert(msg.end(), body.begin(), body.end());
    std::vector<uint8_t> out(sysex::kHeader, sysex::kHeader + 6);
    std::vector<uint8_t> packed(msg.size() * 2 + 8);
    packed.resize(sysex::encode(msg.data(), msg.size(), packed.data()));
    out.insert(out.end(), packed.begin(), packed.end());
    out.push_back(0xF7);
    return out;
}
void u32(std::vector<uint8_t>& b, uint32_t v) { for (int k = 0; k < 4; ++k) b.push_back((uint8_t) (v >> (24 - 8 * k))); }
void u16(std::vector<uint8_t>& b, uint16_t v) { b.push_back((uint8_t) (v >> 8)); b.push_back((uint8_t) v); }

void queueSysex(const std::vector<uint8_t>& bytes, size_t piece = 64)
{
    // ALSA delivers long SysEx in pieces.
    for (size_t i = 0; i < bytes.size(); i += piece)
    {
        g.inputSysex.emplace_back(bytes.begin() + i, bytes.begin() + std::min(bytes.size(), i + piece));
        alsa::SeqEvent ev;
        alsa::sysexEvent(ev, 0, g.inputSysex.back().data(), (unsigned) g.inputSysex.back().size());
        g.input.push_back(ev);
    }
}

// The fake Digitakt answers SysEx requests.
void digitaktAnswers(const uint8_t* raw, unsigned len)
{
    uint8_t buf[256];
    const size_t n = sysex::decode(raw + 6, len - 7, buf);
    if (n < 5) return;
    if (buf[4] == sysex::kRamRead) ++g.ramReads;
    if (!g.answerSysex) return;
    const uint16_t seq = sysex::u16(buf);
    if (buf[4] == sysex::kRamRead)
    {
        std::vector<uint8_t> body;
        u32(body, 0);    // no pool slots listed
        u32(body, 16);
        for (int t = 0; t < 16; ++t)
        {
            u32(body, t == 0 ? 0x11223344 : 0);
            u32(body, t == 0 ? 5000 : 0);
            u16(body, (uint16_t) (t == 0 ? g.sampleSlotTrack1 : 0));
        }
        queueSysex(reply(seq, sysex::kRamRead, body));
    }
    else if (buf[4] == sysex::kPathByHash)
    {
        std::vector<uint8_t> body = {1, 0, 0, 0, 0, 0, 0, 0, 0};
        body.insert(body.end(), g.path1.begin(), g.path1.end());
        body.push_back(0);
        queueSysex(reply(seq, sysex::kPathByHash, body));
    }
}

int fOutputDirect(void*, void* p)
{
    if (!g.connected) return -19;
    alsa::SeqEvent ev;
    std::memcpy(&ev, p, sizeof ev);
    Sent s{ev.type, ev.data.raw8[0], 0, 0, {}};
    if (ev.type == alsa::kSeqEvController) { s.a = (int) ev.data.raw32[1]; s.b = (int) ev.data.raw32[2]; }
    else if (ev.type == alsa::kSeqEvNoteOn || ev.type == alsa::kSeqEvNoteOff) { s.a = ev.data.raw8[1]; s.b = ev.data.raw8[2]; }
    else if (ev.type == alsa::kSeqEvSysex)
    {
        const uint8_t* m = static_cast<const uint8_t*>(ev.data.ext.ptr);
        s.sysex.assign(m, m + ev.data.ext.len);
        digitaktAnswers(m, ev.data.ext.len);
    }
    g.sent.push_back(s);
    return 0;
}

alsa::SeqEvent g_current;
int fInput(void*, void** out)
{
    if (g.input.empty()) return -11;
    g_current = g.input.front();
    g.input.pop_front();
    *out = &g_current;
    return 1;
}

alsa::SeqApi fakeApi()
{
    alsa::SeqApi a;
    a.ok = true;
    a.open = fOpen; a.close = fClose; a.setName = fSetName; a.createPort = fCreatePort;
    a.outputDirect = fOutputDirect; a.connectTo = fConnectTo; a.connectFrom = fConnectFrom;
    a.nonblock = fNonblock; a.input = fInput; a.findClient = fFindClient;
    return a;
}

struct FakeClock : Clock
{
    double t = 1000;
    double nowMs() override { return t; }
    void sleepMs(int ms) override { t += ms; }
};

void incomingCC(int ch, int cc, int v)
{
    alsa::SeqEvent ev;
    alsa::ccEvent(ev, 0, ch, cc, v);
    g.input.push_back(ev);
}

void run(Worker& w, FakeClock& c, int polls)
{
    for (int i = 0; i < polls; ++i) { w.pollOnce(); c.t += 2; }
}

} // namespace

int main()
{
    FakeClock clock;
    Worker w(fakeApi(), clock);
    Port* a = w.acquirePort();
    Port* b = w.acquirePort();
    check(a && b && a != b, "ports: two instances get two ports");

    run(w, clock, 3);
    check(w.state.load() == kConnected && g.connected, "connects to the Digitakt's client");

    a->noteOn(0, 60, 100);
    a->cc(0, 74, 33);
    a->noteOff(0, 60);
    b->cc(2, 74, 99);
    g.sent.clear();
    run(w, clock, 1);
    int notes = 0, ccs = 0;
    bool order = false;
    for (size_t i = 0; i < g.sent.size(); ++i)
    {
        const Sent& s = g.sent[i];
        if (s.type == alsa::kSeqEvNoteOn || s.type == alsa::kSeqEvNoteOff) ++notes;
        if (s.type == alsa::kSeqEvController) ++ccs;
        if (i + 2 < g.sent.size() && s.type == alsa::kSeqEvNoteOn && g.sent[i + 1].type == alsa::kSeqEvController &&
            g.sent[i + 2].type == alsa::kSeqEvNoteOff && s.a == 60 && g.sent[i + 1].a == 74 && g.sent[i + 1].b == 33)
            order = true;
    }
    check(notes == 2 && ccs == 2, "sends notes and CCs from both instances");
    check(order, "keeps one instance's order");

    a->setChannel(0);
    b->setChannel(2);
    incomingCC(0, 74, 10);
    incomingCC(2, 75, 20);
    incomingCC(5, 74, 30);
    run(w, clock, 1);
    InCC in;
    const bool aGot = a->popInbound(in) && in.cc == 74 && in.value == 10 && !a->popInbound(in);
    const bool bGot = b->popInbound(in) && in.cc == 75 && in.value == 20 && !b->popInbound(in);
    check(aGot && bGot, "routes the Digitakt's CCs by channel");

    run(w, clock, 20);
    char name[32] = "";
    uint32_t serial = 0;
    check(w.sampleName(0, name, sizeof name, &serial) && std::string(name) == "BD Booming", "reads track 1's sample name");
    check(!w.sampleName(1, name, sizeof name), "track 2 has no sample");

    // The sample on track 1 changes: no polling (each read makes the Digitakt's LEDs lag),
    // so nothing is asked until a request; then the new name shows up.
    g.sampleSlotTrack1 = 5;
    g.path1 = "/factory/Snares/SD Crack";
    g.sent.clear();
    clock.t += 60000;
    run(w, clock, 20);
    bool polled = false;
    for (const Sent& s : g.sent) polled |= s.type == alsa::kSeqEvSysex;
    check(!polled && w.sampleName(0, name, sizeof name) && std::string(name) == "BD Booming", "no SysEx without a request");
    w.wantSamples.store(true);
    run(w, clock, 150);
    uint32_t serial2 = 0;
    check(w.sampleName(0, name, sizeof name, &serial2) && std::string(name) == "SD Crack" && serial2 != serial,
          "a request reads again; the new sample shows up with a new serial");

    // Requests close together: one read.
    const int readsBefore = g.ramReads;
    w.wantSamples.store(true);
    run(w, clock, 10);
    w.wantSamples.store(true);
    run(w, clock, 150);
    check(g.ramReads - readsBefore == 1, "two requests 20 ms apart: one RAM read");

    // The Digitakt does not answer: the worker times out, tries kSampleTries times, then
    // waits for a request; no hang.
    g.answerSysex = false;
    w.wantSamples.store(true);
    const uint32_t before = w.sysexTimeouts.load();
    for (int i = 0; i < 10; ++i)
    {
        run(w, clock, 600);
        clock.t += Worker::kRetryMs;
    }
    check(w.sysexTimeouts.load() - before == (uint32_t) Worker::kSampleTries, "a missing reply: a few tries, then it stops asking");
    g.answerSysex = true;

    // Unplugged: back to searching, names gone; plugged in again: reconnects.
    g.client = -1;
    clock.t += Worker::kRetryMs + 10;
    run(w, clock, 2);
    check(w.state.load() == kSearching && !w.sampleName(0, name, sizeof name), "unplugged: searching, no names");
    a->noteOn(0, 60, 100);   // dropped quietly while unplugged
    run(w, clock, 1);
    g.client = 24;
    clock.t += Worker::kRetryMs + 10;
    run(w, clock, 30);
    check(w.state.load() == kConnected && g.connected && w.sampleName(0, name, sizeof name), "replugged: reconnects and reads names");

    // The bridge plays a Rytm: its port, even with a Digitakt plugged in too; no SysEx; then back.
    g_rytm = 30;
    g.sent.clear();
    a->cc(0, 74, 1);   // meant for the Digitakt: goes there first
    w.device.store(kRytm2);
    run(w, clock, 1);
    bool toOld = false;
    for (const Sent& s : g.sent) toOld |= s.type == alsa::kSeqEvController;
    check(toOld && g_connectedTo == 30 && w.state.load() == kConnected && !w.sampleName(0, name, sizeof name),
          "rytm: connects to its port at once, the Digitakt's names gone");
    g.sent.clear();
    w.wantSamples.store(true);
    a->noteOn(0, 0, 100);
    run(w, clock, 300);
    bool sysexSent = false, noteSent = false;
    for (const Sent& s : g.sent) { sysexSent |= s.type == alsa::kSeqEvSysex; noteSent |= s.type == alsa::kSeqEvNoteOn; }
    check(!sysexSent && noteSent, "rytm: notes go out, never SysEx");
    g_rytm = -1;
    clock.t += Worker::kRetryMs + 10;
    run(w, clock, 2);
    check(w.state.load() == kSearching, "rytm: unplugged: searching, not the Digitakt's port");
    w.device.store(kDigitakt2);
    run(w, clock, 150);
    check(w.state.load() == kConnected && g_connectedTo == 24 && w.sampleName(0, name, sizeof name), "rytm: a Digitakt again: its port and names");

    // Ring full: dropped and counted, never blocks.
    int pushed = 0;
    for (int i = 0; i < 5000; ++i) pushed += a->cc(0, 74, i & 127) ? 1 : 0;
    check(pushed == 1024 && a->dropped.load() == 5000 - 1024, "a full ring drops and counts");
    run(w, clock, 1);

    // A released port gets no more inbound CCs.
    w.releasePort(b);
    incomingCC(2, 75, 21);
    run(w, clock, 1);
    check(!b->popInbound(in), "a released port receives nothing");

    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
