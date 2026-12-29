// dtmidi: checks, on the MPC, that a program (and so a plugin in the MPC process) can talk
// to the Digitakt II's own USB MIDI port through its own ALSA sequencer client, while
// DT Track streams Overbridge audio. Uses the plugin's alsa_dl and elektron_sysex code.
//
// Usage (over SSH, from /nvme/DigitaktBridge-probe/):
//   dtmidi clients                    list /proc/asound/seq/clients
//   dtmidi note <ch> <note> [vel]     one note, 300 ms (channels 1-16)
//   dtmidi sweep <ch> <cc> [sec]      CC 0..127..0 over sec seconds (default 4)
//   dtmidi cc <ch> <cc> <value>       one CC
//   dtmidi listen [sec]               print what the Digitakt sends (default 20 s)
//   dtmidi echo <ch> <cc> [sec]       send CC values slowly, report which come back
//   dtmidi sysex                      ping, OS version, 16 tracks' sample slots and names
//   dtmidi soak <sec>                 sysex every 2 s + CC 35 on ch 16 (no Digitakt II assignment) for sec seconds,
//                                     counting failures (run while restarting DT Track / replugging)
//
// Licence: GPL-3.0-or-later.

#include "alsa_dl.h"
#include "elektron_sysex.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <unistd.h>

using namespace dtb;

namespace {

alsa::SeqApi A;
void* h = nullptr;
int outPort = -1, inPort = -1, target = -1;
sysex::Assembler<16384> assembler;

double now()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

void sleepMs(int ms) { usleep(ms * 1000); }

bool openClient()
{
    A = alsa::loadAlsa();
    if (!A.ok) { std::printf("no libasound.so.2\n"); return false; }
    if (A.open(&h, "default", alsa::kSeqOpenDuplex, 0) < 0 || !h) { std::printf("snd_seq_open failed\n"); return false; }
    A.setName(h, "DT Track probe");
    A.nonblock(h, 1);
    const unsigned type = alsa::kSeqTypeMidiGeneric | alsa::kSeqTypeApplication;
    // Owner-only ports (no SUBS_*): the MPC app cannot subscribe, so nothing echoes into its tracks.
    outPort = A.createPort(h, "DT Track out", alsa::kSeqCapRead, type);
    inPort = A.createPort(h, "DT Track in", alsa::kSeqCapWrite, type);
    if (outPort < 0 || inPort < 0) { std::printf("create port failed (%d, %d)\n", outPort, inPort); return false; }
    return true;
}

bool connectDigitakt()
{
    // "Elektron Digitakt" (DT1) or "Digitakt II"; DTMIDI_DEVICE=Digitone for another
    const char* device = std::getenv("DTMIDI_DEVICE") ? std::getenv("DTMIDI_DEVICE") : "Digitakt";
    target = A.findClient(device);
    if (target < 0) { std::printf("no ALSA client with \"%s\" in its name\n", device); return false; }
    const int a = A.connectTo(h, outPort, target, 0);
    const int b = A.connectFrom(h, inPort, target, 0);
    std::printf("Digitakt = client %d; connect out %d, in %d\n", target, a, b);
    return a >= 0;
}

bool send(alsa::SeqEvent& ev)
{
    const int r = A.outputDirect(h, &ev);
    if (r < 0) std::printf("  send failed: %d\n", r);
    return r >= 0;
}

bool sendSysex(const uint8_t* msg, size_t len)
{
    alsa::SeqEvent ev;
    alsa::sysexEvent(ev, outPort, msg, (unsigned) len);
    return send(ev);
}

// Reads what has arrived. onMidi(type, ch, a, b) for notes/CCs; complete SysEx to onSysex.
template <class Midi, class Sysex>
int drain(Midi onMidi, Sysex onSysex)
{
    int n = 0;
    for (;;)
    {
        void* p = nullptr;
        if (A.input(h, &p) < 0 || !p) return n;
        alsa::SeqEvent ev;
        std::memcpy(&ev, p, sizeof ev);
        ++n;
        switch (ev.type)
        {
            case alsa::kSeqEvNoteOn:
            case alsa::kSeqEvNoteOff:
                onMidi(ev.type, ev.data.raw8[0] + 1, ev.data.raw8[1], ev.data.raw8[2]);
                break;
            case alsa::kSeqEvController:
            case alsa::kSeqEvControl14:
                onMidi(ev.type, ev.data.raw8[0] + 1, (int) ev.data.raw32[1], (int) ev.data.raw32[2]);
                break;
            case alsa::kSeqEvSysex:
                if ((ev.flags & alsa::kSeqLengthMask) == alsa::kSeqLengthVariable && ev.data.ext.ptr)
                    assembler.feed((const uint8_t*) ev.data.ext.ptr, ev.data.ext.len, onSysex);
                break;
            default:
                onMidi(ev.type, -1, 0, 0);
        }
    }
}

const char* typeName(int t)
{
    switch (t)
    {
        case alsa::kSeqEvNoteOn: return "note on";
        case alsa::kSeqEvNoteOff: return "note off";
        case alsa::kSeqEvController: return "cc";
        case alsa::kSeqEvControl14: return "cc14";
        default: return "other";
    }
}

void printMidi(int t, int ch, int a, int b)
{
    if (ch < 0) std::printf("  %.3f  event type %d\n", now(), t);
    else std::printf("  %.3f  %-8s ch %2d  %3d  %3d\n", now(), typeName(t), ch, a, b);
}

// One SysEx request; waits up to timeout for the reply with the same sequence. Retries once.
bool request(const uint8_t* frame, size_t len, uint16_t seq, uint8_t* replyBuf, sysex::Reply& reply, double timeout = 1.0)
{
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        if (!sendSysex(frame, len)) return false;
        bool got = false;
        const double end = now() + timeout;
        while (!got && now() < end)
        {
            drain([](int, int, int, int) {},
                  [&](const uint8_t* m, size_t n) {
                      sysex::Reply r;
                      if (sysex::unframe(m, n, replyBuf, r) && r.seq == seq)
                      {
                          reply = r;
                          got = true;
                      }
                  });
            sleepMs(2);
        }
        if (got) return true;
        std::printf("  no reply to seq %u%s\n", seq, attempt == 0 ? ", retrying" : "");
    }
    return false;
}

uint16_t g_seq = 1;

bool sysexReport(bool verbose)
{
    static uint8_t frame[128], buf[16384];
    sysex::Reply r;
    double t0 = now();
    uint16_t s = g_seq++;
    size_t n = sysex::frame(s, sysex::kPing, nullptr, 0, frame);
    if (!request(frame, n, s, buf, r)) return false;
    if (verbose) std::printf("ping: device id %d (Digitakt II = %d), %.1f ms\n", sysex::pingDeviceId(r), sysex::kDigitakt2Id, 1e3 * (now() - t0));

    s = g_seq++;
    n = sysex::frame(s, sysex::kVersion, nullptr, 0, frame);
    char ver[32] = "?";
    if (request(frame, n, s, buf, r)) sysex::parseVersion(r, ver, sizeof ver);
    if (verbose) std::printf("OS version: %s\n", ver);

    s = g_seq++;
    n = sysex::ramRead(s, frame);
    t0 = now();
    if (!request(frame, n, s, buf, r)) return false;
    sysex::TrackSample tracks[sysex::kMaxTracks];
    int count = 0;
    if (!sysex::parseRam(r, tracks, count)) { std::printf("RAM read reply malformed (%zu bytes)\n", r.len); return false; }
    if (verbose) std::printf("RAM read: %zu bytes, %d tracks, %.1f ms\n", r.len, count, 1e3 * (now() - t0));
    for (int i = 0; i < count; ++i)
    {
        char name[64] = "";
        if (tracks[i].slot)
        {
            uint8_t pf[64];
            s = g_seq++;
            n = sysex::pathByHash(s, tracks[i].hash, tracks[i].size, pf);
            sysex::Reply pr;
            static uint8_t pbuf[4096];
            if (request(pf, n, s, pbuf, pr)) sysex::parseSampleName(pr, name, sizeof name);
        }
        if (verbose)
            std::printf("  track %2d: slot %4u  %s\n", i + 1, tracks[i].slot, tracks[i].slot ? (name[0] ? name : "(no path)") : "(no sample)");
    }
    return true;
}

int usage()
{
    std::fprintf(stderr, "usage: dtmidi clients | note <ch> <note> [vel] | sweep <ch> <cc> [sec] | cc <ch> <cc> <v> |\n"
                         "              listen [sec] | echo <ch> <cc> [sec] | sysex | soak <sec>\n");
    return 2;
}

} // namespace

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2) return usage();
    const char* cmd = argv[1];
    if (!std::strcmp(cmd, "clients"))
    {
        FILE* f = std::fopen("/proc/asound/seq/clients", "r");
        if (!f) return 1;
        char line[256];
        while (std::fgets(line, sizeof line, f)) std::fputs(line, stdout);
        std::fclose(f);
        return 0;
    }
    if (!openClient() || !connectDigitakt()) return 1;
    alsa::SeqEvent ev;

    if (!std::strcmp(cmd, "note") && argc >= 4)
    {
        const int ch = atoi(argv[2]) - 1, note = atoi(argv[3]), vel = argc > 4 ? atoi(argv[4]) : 100;
        alsa::noteEvent(ev, outPort, true, ch, note, vel);
        send(ev);
        sleepMs(300);
        alsa::noteEvent(ev, outPort, false, ch, note, 0);
        send(ev);
        std::printf("sent note %d vel %d on ch %d\n", note, vel, ch + 1);
    }
    else if (!std::strcmp(cmd, "cc") && argc >= 5)
    {
        alsa::ccEvent(ev, outPort, atoi(argv[2]) - 1, atoi(argv[3]), atoi(argv[4]));
        send(ev);
    }
    else if (!std::strcmp(cmd, "sweep") && argc >= 4)
    {
        const int ch = atoi(argv[2]) - 1, cc = atoi(argv[3]);
        const double sec = argc > 4 ? atof(argv[4]) : 4.0;
        const int steps = 254;
        for (int i = 0; i <= steps; ++i)
        {
            const int v = i <= 127 ? i : 254 - i;
            alsa::ccEvent(ev, outPort, ch, cc, v);
            send(ev);
            usleep((useconds_t) (sec * 1e6 / steps));
        }
        std::printf("swept CC %d on ch %d\n", cc, ch + 1);
    }
    else if (!std::strcmp(cmd, "listen"))
    {
        const double end = now() + (argc > 2 ? atof(argv[2]) : 20.0);
        std::printf("listening; turn encoders / press trig keys on the Digitakt\n");
        while (now() < end)
        {
            drain(printMidi, [](const uint8_t* m, size_t n) { std::printf("  %.3f  sysex %zu bytes (%02x %02x ...)\n", now(), n, m[0], n > 1 ? m[1] : 0); });
            sleepMs(2);
        }
    }
    else if (!std::strcmp(cmd, "echo") && argc >= 4)
    {
        const int ch = atoi(argv[2]) - 1, cc = atoi(argv[3]);
        const double sec = argc > 4 ? atof(argv[4]) : 5.0;
        int sent = 0, back = 0, other = 0;
        const double end = now() + sec;
        int v = 0;
        while (now() < end)
        {
            alsa::ccEvent(ev, outPort, ch, cc, v);
            if (send(ev)) ++sent;
            v = (v + 9) % 128;
            const double until = now() + 0.1;
            while (now() < until)
            {
                drain([&](int t, int c, int a, int) {
                          if (t == alsa::kSeqEvController && c == ch + 1 && a == cc) ++back; else ++other;
                      },
                      [](const uint8_t*, size_t) {});
                sleepMs(2);
            }
        }
        std::printf("sent %d CC %d on ch %d; came back %d; other events %d\n", sent, cc, ch + 1, back, other);
    }
    else if (!std::strcmp(cmd, "sysex"))
        return sysexReport(true) ? 0 : 1;
    else if (!std::strcmp(cmd, "soak") && argc >= 3)
    {
        const double end = now() + atof(argv[2]);
        int ok = 0, fail = 0, reconnects = 0;
        while (now() < end)
        {
            if (A.findClient("Digitakt II") != target)
            {
                std::printf("  %.3f  Digitakt client changed/gone; reconnecting\n", now());
                A.close(h);
                h = nullptr;
                while (now() < end && !(openClient() && connectDigitakt())) { if (h) { A.close(h); h = nullptr; } sleepMs(1000); }
                ++reconnects;
            }
            alsa::ccEvent(ev, outPort, 15, 35, ok % 128);   // ch 16 CC 35: not in the Digitakt II map
            send(ev);
            if (sysexReport(false)) ++ok; else { ++fail; std::printf("  %.3f  sysex round failed\n", now()); }
            sleepMs(2000);
        }
        std::printf("soak: %d ok, %d failed, %d reconnects\n", ok, fail, reconnects);
    }
    else
        return usage();
    if (h) A.close(h);
    return 0;
}
