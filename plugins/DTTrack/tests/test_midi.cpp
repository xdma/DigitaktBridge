// test_midi.cpp - the MIDI worker against a fake ALSA sequencer and fake devices.
#include "midi.h"
#include "units.h"

#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

// The bridge's part (the process-wide worker asks it; not used here).
namespace dtb {
UnitList units() { return UnitList(); }
uint32_t usbAddress(int) { return 0; }
}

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
    int client = -1;                 // where it went
};

// One client DT Track opened.
struct Handle
{
    int to = -1;                     // connected to this client
    std::deque<alsa::SeqEvent> input;
};

struct Fake
{
    int client = 20;                 // the Digitakt's client id; -1: unplugged
    int other = -1;                  // another device's, at another USB address
    std::vector<Handle*> handles;
    std::vector<Sent> sent;
    std::deque<std::vector<uint8_t>> inputSysex;   // payloads for queued SysEx events (kept alive)
    int opens = 0, closes = 0;
    bool answerSysex = true;
    int ramReads = 0;                // RAM read requests seen
    int sampleSlotTrack1 = 131;
    std::string path1 = "/factory/Drums/BD Booming";
} g;

constexpr uint32_t kUsb = 7 << 8 | 2, kOtherUsb = 7 << 8 | 5;   // bus 7, addresses 2 and 5

Handle* handleTo(int client)
{
    for (Handle* h : g.handles) if (h->to == client && client >= 0) return h;
    return nullptr;
}

int fOpen(void** h, const char*, int, int) { ++g.opens; g.handles.push_back(new Handle); *h = g.handles.back(); return 0; }
int fClose(void* h)
{
    ++g.closes;
    for (size_t i = 0; i < g.handles.size(); ++i)
        if (g.handles[i] == h) { delete g.handles[i]; g.handles.erase(g.handles.begin() + (long) i); break; }
    return 0;
}
int fSetName(void*, const char*) { return 0; }
int g_nextPort = 0;
int fCreatePort(void*, const char*, unsigned caps, unsigned)
{
    // Owner-only ports: the MPC app must not be able to subscribe.
    if (caps & (alsa::kSeqCapSubsRead | alsa::kSeqCapSubsWrite)) return -1;
    return g_nextPort++;
}
int fConnectTo(void* h, int, int client, int) { if (client < 0 || (client != g.client && client != g.other)) return -1; static_cast<Handle*>(h)->to = client; return 0; }
int fConnectFrom(void*, int, int, int) { return 0; }
int fNonblock(void*, int) { return 0; }
int fClientOnUsb(int bus, int address)
{
    const uint32_t usb = (uint32_t) (bus << 8 | address);
    return usb == kUsb ? g.client : usb == kOtherUsb ? g.other : -1;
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

void queueSysex(Handle* h, const std::vector<uint8_t>& bytes, size_t piece = 64)
{
    // ALSA delivers long SysEx in pieces.
    for (size_t i = 0; i < bytes.size(); i += piece)
    {
        g.inputSysex.emplace_back(bytes.begin() + i, bytes.begin() + std::min(bytes.size(), i + piece));
        alsa::SeqEvent ev;
        alsa::sysexEvent(ev, 0, g.inputSysex.back().data(), (unsigned) g.inputSysex.back().size());
        h->input.push_back(ev);
    }
}

// The fake Digitakt answers SysEx requests.
void digitaktAnswers(Handle* h, const uint8_t* raw, unsigned len)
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
        queueSysex(h, reply(seq, sysex::kRamRead, body));
    }
    else if (buf[4] == sysex::kPathByHash)
    {
        std::vector<uint8_t> body = {1, 0, 0, 0, 0, 0, 0, 0, 0};
        body.insert(body.end(), g.path1.begin(), g.path1.end());
        body.push_back(0);
        queueSysex(h, reply(seq, sysex::kPathByHash, body));
    }
}

int fOutputDirect(void* hp, void* p)
{
    Handle* h = static_cast<Handle*>(hp);
    if (h->to < 0) return -19;
    alsa::SeqEvent ev;
    std::memcpy(&ev, p, sizeof ev);
    Sent s{ev.type, ev.data.raw8[0], 0, 0, {}, h->to};
    if (ev.type == alsa::kSeqEvController) { s.a = (int) ev.data.raw32[1]; s.b = (int) ev.data.raw32[2]; }
    else if (ev.type == alsa::kSeqEvNoteOn || ev.type == alsa::kSeqEvNoteOff) { s.a = ev.data.raw8[1]; s.b = ev.data.raw8[2]; }
    else if (ev.type == alsa::kSeqEvSysex)
    {
        const uint8_t* m = static_cast<const uint8_t*>(ev.data.ext.ptr);
        s.sysex.assign(m, m + ev.data.ext.len);
        digitaktAnswers(h, m, ev.data.ext.len);
    }
    g.sent.push_back(s);
    return 0;
}

alsa::SeqEvent g_current;
int fInput(void* hp, void** out)
{
    Handle* h = static_cast<Handle*>(hp);
    if (h->input.empty()) return -11;
    g_current = h->input.front();
    h->input.pop_front();
    *out = &g_current;
    return 1;
}

alsa::SeqApi fakeApi()
{
    alsa::SeqApi a;
    a.ok = true;
    a.open = fOpen; a.close = fClose; a.setName = fSetName; a.createPort = fCreatePort;
    a.outputDirect = fOutputDirect; a.connectTo = fConnectTo; a.connectFrom = fConnectFrom;
    a.nonblock = fNonblock; a.input = fInput; a.clientOnUsb = fClientOnUsb;
    return a;
}

struct FakeClock : Clock
{
    double t = 1000;
    double nowMs() override { return t; }
    void sleepMs(int ms) override { t += ms; }
};

// The device behind this client sends a CC.
void incomingCC(int ch, int cc, int v, int client)
{
    alsa::SeqEvent ev;
    alsa::ccEvent(ev, 0, ch, cc, v);
    if (Handle* h = handleTo(client)) h->input.push_back(ev);
}
void incomingCC(int ch, int cc, int v) { incomingCC(ch, cc, v, g.client); }

int count(int type, int client)
{
    int n = 0;
    for (const Sent& s : g.sent) n += s.type == type && s.client == client;
    return n;
}

void run(Worker& w, FakeClock& c, int polls)
{
    for (int i = 0; i < polls; ++i) { w.pollOnce(); c.t += 2; }
}

// The sequencer client of the sound card on a USB address, from a made-up /proc/asound.
void testClientForUsb()
{
    char root[] = "/tmp/dttrack-asound-XXXXXX";
    if (!mkdtemp(root)) { check(false, "client_for_usb: temp folder"); return; }
    const std::string r = root;
    auto put = [&](const std::string& path, const char* text) {
        if (FILE* f = std::fopen((r + "/" + path).c_str(), "w")) { std::fputs(text, f); std::fclose(f); }
    };
    for (const char* d : {"/card0", "/card1", "/card3", "/seq"}) mkdir((r + d).c_str(), 0777);
    put("card1/usbbus", "007/002\n");   // (card 0 is the MPC's own: no usbbus)
    put("card3/usbbus", "007/012\n");
    put("seq/clients", "Client info\n  cur  clients : 5\n"
                       "Client   0 : \"System\" [Kernel]\nClient  16 : \"f_midi\" [Kernel Legacy]\n"
                       "Client  20 : \"Elektron Digitakt II\" [Kernel Legacy]\n  Port   0 : \"Elektron Digitakt II MIDI 1\" (RWeX)\n");
    check(alsa::clientForUsb(r.c_str(), 7, 2) == 20, "client_for_usb: card 1 is client 20");
    check(alsa::clientForUsb(r.c_str(), 7, 12) == -1, "client_for_usb: a card without a sequencer client yet");
    check(alsa::clientForUsb(r.c_str(), 7, 3) == -1 && alsa::clientForUsb(r.c_str(), 6, 2) == -1, "client_for_usb: another address or bus: none");
    for (const char* f : {"/card1/usbbus", "/card3/usbbus", "/seq/clients"}) unlink((r + f).c_str());
    for (const char* d : {"/card0", "/card1", "/card3", "/seq", ""}) rmdir((r + d).c_str());
}

} // namespace

int main()
{
    FakeClock clock;
    Worker w(fakeApi(), clock);
    Port* a = w.acquirePort();
    Port* b = w.acquirePort();
    check(a && b && a != b, "ports: two instances get two ports");
    w.setUnit(0, kDigitakt2, kUsb);
    a->setTarget(0, -1);
    b->setTarget(0, -1);

    run(w, clock, 3);
    check(w.state(0) == kConnected && handleTo(g.client), "connects to the Digitakt's client");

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

    a->setTarget(0, 0);
    b->setTarget(0, 2);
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
    check(w.sampleName(0, 0, name, sizeof name, &serial) && std::string(name) == "BD Booming", "reads track 1's sample name");
    check(!w.sampleName(0, 1, name, sizeof name), "track 2 has no sample");

    // The sample on track 1 changes: no polling (each read makes the Digitakt's LEDs lag),
    // so nothing is asked until a request; then the new name shows up.
    g.sampleSlotTrack1 = 5;
    g.path1 = "/factory/Snares/SD Crack";
    g.sent.clear();
    clock.t += 60000;
    run(w, clock, 20);
    bool polled = false;
    for (const Sent& s : g.sent) polled |= s.type == alsa::kSeqEvSysex;
    check(!polled && w.sampleName(0, 0, name, sizeof name) && std::string(name) == "BD Booming", "no SysEx without a request");
    w.requestSamples(0);
    run(w, clock, 150);
    uint32_t serial2 = 0;
    check(w.sampleName(0, 0, name, sizeof name, &serial2) && std::string(name) == "SD Crack" && serial2 != serial,
          "a request reads again; the new sample shows up with a new serial");

    // Requests close together: one read.
    const int readsBefore = g.ramReads;
    w.requestSamples(0);
    run(w, clock, 10);
    w.requestSamples(0);
    run(w, clock, 150);
    check(g.ramReads - readsBefore == 1, "two requests 20 ms apart: one RAM read");

    // The Digitakt does not answer: the worker times out, tries kSampleTries times, then
    // waits for a request; no hang.
    g.answerSysex = false;
    w.requestSamples(0);
    const uint32_t before = w.sysexTimeouts(0);
    for (int i = 0; i < 10; ++i)
    {
        run(w, clock, 600);
        clock.t += Worker::kRetryMs;
    }
    check(w.sysexTimeouts(0) - before == (uint32_t) Worker::kSampleTries, "a missing reply: a few tries, then it stops asking");
    g.answerSysex = true;

    // Unplugged: back to searching, names gone; plugged in again: reconnects.
    g.client = -1;
    clock.t += Worker::kRetryMs + 10;
    run(w, clock, 2);
    check(w.state(0) == kSearching && !w.sampleName(0, 0, name, sizeof name), "unplugged: searching, no names");
    a->noteOn(0, 60, 100);   // dropped quietly while unplugged
    run(w, clock, 1);
    g.client = 24;
    clock.t += Worker::kRetryMs + 10;
    run(w, clock, 30);
    check(w.state(0) == kConnected && handleTo(g.client) && w.sampleName(0, 0, name, sizeof name), "replugged: reconnects and reads names");

    // A second device, a Rytm: its own client, both at once. Notes and CCs go to the instance's own device
    // and come only from it, on the same channel too; SysEx only to the Digitakt.
    g.other = 30;
    w.setUnit(1, kRytm2, kOtherUsb);
    run(w, clock, 1);
    check(w.state(0) == kConnected && w.state(1) == kConnected && handleTo(24) && handleTo(30) && handleTo(24) != handleTo(30),
          "two devices: a client of its own for each");
    b->setTarget(1, 0);   // the same channel as a, on the other device
    g.sent.clear();
    a->noteOn(0, 60, 100);
    b->noteOn(0, 0, 90);
    b->cc(0, 74, 5);
    run(w, clock, 1);
    check(count(alsa::kSeqEvNoteOn, 24) == 1 && count(alsa::kSeqEvNoteOn, 30) == 1 && count(alsa::kSeqEvController, 30) == 1 &&
              count(alsa::kSeqEvController, 24) == 0, "two devices: each instance's notes and CCs go to its own");
    while (a->popInbound(in)) {}
    incomingCC(0, 74, 11, 24);
    incomingCC(0, 75, 22, 30);
    run(w, clock, 1);
    const bool aOwn = a->popInbound(in) && in.cc == 74 && in.value == 11 && !a->popInbound(in);
    const bool bOwn = b->popInbound(in) && in.cc == 75 && in.value == 22 && !b->popInbound(in);
    check(aOwn && bOwn, "two devices: channel 1 of one never reaches an instance on the other");
    g.sent.clear();
    w.requestSamples(1);
    run(w, clock, 300);
    check(count(alsa::kSeqEvSysex, 30) == 0 && !w.sampleName(1, 0, name, sizeof name) && w.sampleName(0, 0, name, sizeof name),
          "two devices: no SysEx to a Rytm, the Digitakt's names stay");

    // An instance moves: what it queued before still goes to the old device.
    g.sent.clear();
    b->noteOff(0, 0);
    b->setTarget(0, 3);
    b->noteOn(3, 61, 80);
    run(w, clock, 1);
    check(count(alsa::kSeqEvNoteOff, 30) == 1 && count(alsa::kSeqEvNoteOn, 24) == 1 && g.sent.size() == 2,
          "switch: the note-off goes to the old device, the next note to the new one");
    b->setTarget(-1, 3);
    check(!b->noteOn(3, 61, 80), "no device: nothing is queued");

    // The Rytm is unplugged (the bridge says so): the Digitakt's connection is not touched.
    const int closes = g.closes;
    g.other = -1;
    w.setUnit(1, kNoDevice, 0);
    run(w, clock, 5);
    check(w.state(1) == kSearching && w.state(0) == kConnected && g.closes == closes + 1 && w.sampleName(0, 0, name, sizeof name),
          "unplugged: only that device's client closes");

    // Another device takes that place, a Tonverk without a MIDI port: looked for again and again, no connection.
    w.setUnit(1, kTonverk, kOtherUsb);
    clock.t += Worker::kRetryMs + 10;
    run(w, clock, 5);
    check(w.state(1) == kSearching && !handleTo(30), "no port: no MIDI connection");
    // The port appears later: connected, and nothing is asked of it (no sample names).
    g.other = 30;
    clock.t += Worker::kRetryMs + 10;
    run(w, clock, 150);
    check(w.state(1) == kConnected && handleTo(30) && !w.sampleName(1, 0, name, sizeof name), "the port appears: connected, no sample names");

    // Two of one model: told apart by the USB address alone.
    w.setUnit(1, kDigitakt2, kOtherUsb);
    run(w, clock, 150);
    check(w.state(1) == kConnected && handleTo(24) && handleTo(30) && w.sampleName(1, 0, name, sizeof name), "two Digitakt II: both connected, names from both");
    w.setUnit(1, kNoDevice, 0);
    b->setTarget(0, 2);
    run(w, clock, 1);

    testClientForUsb();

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
