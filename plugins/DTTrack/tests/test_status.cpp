// test_status.cpp - the status and sample lines (status_text.h): which message, its text, the
// 31-byte limit of the MPC's display strings.
#include "status_text.h"

#include <cstdio>
#include <string>

namespace {
int g_failures = 0;
void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool fits(const std::string& s)
{
    if (s.size() > 31) return false;
    for (unsigned char c : s) if (c < 32 || c > 126) return false;
    return true;
}
constexpr int kStreaming = 3;   // bridge.h State
uint32_t bit(int s) { return 1u << s; }
} // namespace

int main()
{
    using namespace dtb::status;
    bool all = true;
    for (int m = 0; m < kNumMsg; ++m)
        for (int p = 0; p < 21; ++p) all &= fits(text(Status{(Msg) m, p}));
    check(all, "texts_fit: every status text is ASCII and at most 31 bytes");

    Status s = compute(kStreaming, true, 4, bit(5), bit(5));
    check(s.msg == kAlsoOnOther && s.pair == 5 && text(s) == "Track 5 also on another DT", "dup_same_track");
    s = compute(kStreaming, true, -1, bit(17), bit(17) | bit(3));
    check(text(s) == "Delay also on another DT", "dup_same_return");
    s = compute(kStreaming, true, -1, bit(0), bit(3) | bit(9));
    check(s.msg == kMainDoubles && text(s) == "Main doubles Track 3", "dup_main_here");
    s = compute(kStreaming, true, 2, bit(3), bit(0));
    check(s.msg == kAlsoInMain && text(s) == "Track 3 also in a Main DT", "dup_main_elsewhere");
    s = compute(kStreaming, true, 2, bit(3), bit(4));
    check(s.msg == kConnected && text(s) == "Connected: Digitakt II", "no_dup: different tracks");
    s = compute(kStreaming, true, -1, bit(20), bit(0));
    check(s.msg == kConnected, "input_not_in_main: Input on one, Main on another is no double");
    check(compute(kStreaming, true, -1, 0, 0).msg == kNoSource && text(Status{kNoSource, 0}) == "No source on", "no_source");
    check(compute(kStreaming, false, 2, bit(3), 0).msg == kNoMidiPort, "no_midi_port: a MIDI track but no port");
    check(compute(kStreaming, false, -1, bit(3) | bit(4), 0).msg == kConnected, "no_midi_port: no MIDI track, no complaint");
    {
        using dtb::kDigitakt1;
        Status d = compute(kStreaming, true, 0, bit(1), 0, kDigitakt1);
        check(d.msg == kConnectedDt1 && text(d) == "Connected: Digitakt 1", "dt1: connected names the Digitakt");
        d = compute(kStreaming, true, -1, bit(1) | bit(9), 0, kDigitakt1);
        check(d.msg == kNotOnDt1 && text(d) == "Track 9: not on Digitakt 1", "dt1: Track 9 is not on a DT1");
        d = compute(kStreaming, true, -1, bit(18), 0, kDigitakt1);
        check(d.msg == kNotOnDt1 && text(d) == "Reverb: not on Digitakt 1", "dt1: no FX returns on a DT1");
        check(compute(kStreaming, true, -1, bit(0), 0, kDigitakt1).msg == kConnectedDt1 &&
                  compute(kStreaming, true, -1, bit(20), 0, kDigitakt1).msg == kConnectedDt1,
              "dt1: Main and Input are there");
        check(sampleLine(10, bit(1), -1, nullptr, kDigitakt1) == "T9: unsupported on Digitakt 1" &&
                  sampleLine(17, 0, -1, nullptr, kDigitakt1) == "T16: unsupported on Digitakt 1" &&
                  fits(sampleLine(17, 0, -1, nullptr, kDigitakt1)),
              "dt1: MIDI to Track 9-16 is off, and says it is unsupported");
    }
    {
        // Several devices (units.h): the lines name the unit and its place; without them the texts are as before.
        using namespace dtb;
        check(text(Status{kConnected, 0}, kDigitakt2, "Digitakt II A", "1/2") == "Connected: Digitakt II A 1/2" &&
                  text(Status{kConnectedRytm, 0}, kRytm2, "Rytm MKII", "2/2") == "Connected: Rytm MKII 2/2" &&
                  text(Status{kConnectedDt1, 0}, kDigitakt1, "Digitakt 1", "2/3") == "Connected: Digitakt 1 2/3",
              "several: connected names the unit and its place");
        check(text(Status{kConnectedDn2, 0}, kDigitone2, "Digitone II", "1/2") == "Connected: Digitone II 1/2" &&
                  text(Status{kConnectedTonverk, 0}, kTonverk, "Tonverk B", "2/2") == "Connected: Tonverk B 2/2", "several: the betas too");
        check(text(Status{kNotConnected, 0}, kRytm2) == "Rytm MKII not connected" &&
                  text(Status{kUsbRefused, 0}, kRytm2, "Rytm MKII", "2/2") == "Rytm MKII: USB refused",
              "several: its device is missing, or got no stream");
        bool fit = true;
        for (int i = kNoDevice; i <= kLastDevice; ++i)
        {
            const Device d = (Device) i;
            for (int m = 0; m < kNumMsg; ++m)
                for (int p = 0; p < 21; ++p)
                    fit &= fits(text(Status{(Msg) m, p}, d)) && fits(text(Status{(Msg) m, p}, d, std::string(deviceName(d)) + " B", "2/8"));
            for (int c = 0; c < 18; ++c)
                for (int t = -1; t < trackCount(d); ++t) fit &= fits(sampleLine(c, bit(1), t, nullptr, d));
            if (d) check(text(compute(kStreaming, true, 0, bit(1), 0, d), d).find(deviceName(d)) != std::string::npos, "connected names the device");
        }
        check(fit, "several: every text still fits, with a letter and a place");
    }
    {
        using dtb::kDigitone2;
        check(text(compute(kStreaming, true, 15, bit(16), 0, kDigitone2), kDigitone2) == "Connected: Digitone II (beta)", "dn2: connected names it");
        check(compute(kStreaming, true, -1, bit(17) | bit(20), 0, kDigitone2).msg == kConnectedDn2, "dn2: the returns and Input are there");
        check(compute(kStreaming, false, 0, bit(1), 0, kDigitone2).msg == kNoMidiPort, "dn2: no MIDI port is said");
        check(sampleLine(0, bit(16), 15, nullptr, kDigitone2) == "T16", "dn2: the MIDI line");
    }
    {
        using dtb::kTonverk;
        check(text(compute(kStreaming, true, 0, bit(1), 0, kTonverk), kTonverk) == "Connected: Tonverk (beta)", "tonverk: connected names it");
        check(compute(kStreaming, true, -1, bit(9) | bit(12) | bit(17) | bit(19) | bit(20), 0, kTonverk).msg == kConnectedTonverk, "tonverk: buses, sends and Input are there");
        check(text(compute(kStreaming, true, -1, bit(13), 0, kTonverk), kTonverk) == "Track 13: not on Tonverk", "tonverk: no Track 13");
        check(text(compute(kStreaming, true, -1, bit(9), bit(9), kTonverk), kTonverk) == "Bus 1 also on another DT" &&
                  text(compute(kStreaming, true, -1, bit(18), bit(0), kTonverk), kTonverk) == "Send 2 also in a Main DT", "tonverk: warnings use its names");
        check(compute(kStreaming, false, 0, bit(1), 0, kTonverk).msg == kNoMidiPort, "tonverk: no MIDI port is said");
        check(sampleLine(0, bit(1) | bit(9), 0, nullptr, kTonverk) == "T1" && sampleLine(0, bit(9) | bit(10), -1, nullptr, kTonverk) == " " &&
                  sampleLine(0, bit(1) | bit(2), -1, nullptr, kTonverk) == "MIDI off: several tracks" &&
                  sampleLine(10, bit(1), -1, nullptr, kTonverk) == "T9: unsupported on Tonverk", "tonverk: the MIDI line; a bus is no track");
    }
    {
        using dtb::kDigitone1;
        Status d = compute(kStreaming, true, 0, bit(1), 0, kDigitone1);
        check(d.msg == kConnectedDn1 && text(d, kDigitone1) == "Connected: Digitone 1", "dn1: connected names it");
        check(text(d, kDigitone1, "Digitone 1", "2/2") == "Connected: Digitone 1 2/2", "dn1: with its place");
        d = compute(kStreaming, true, -1, bit(1) | bit(5), 0, kDigitone1);
        check(text(d, kDigitone1) == "Track 5: not on Digitone 1", "dn1: Track 5 is not on it");
        check(compute(kStreaming, true, -1, bit(0) , 0, kDigitone1).msg == kConnectedDn1, "dn1: Main is there");
        check(sampleLine(0, bit(3), 2, nullptr, kDigitone1) == "T3" &&
                  sampleLine(17, 0, -1, nullptr, kDigitone1) == "T16: unsupported on Digitone 1", "dn1: the MIDI line");
        bool ok = true;
        for (int m = 0; m < kNumMsg; ++m)
            for (int p = 0; p < 21; ++p) ok &= fits(text(Status{(Msg) m, p}, kDigitone1));
        for (int c = 0; c < 18; ++c) ok &= fits(sampleLine(c, bit(1), -1, nullptr, kDigitone1));
        check(ok, "dn1: every text fits 31 bytes");
    }
    {
        using dtb::kRytm2;
        Status r = compute(kStreaming, true, 2, bit(3), 0, kRytm2);
        check(r.msg == kConnectedRytm && text(r, kRytm2) == "Connected: Rytm MKII (beta)", "rytm: connected names it");
        r = compute(kStreaming, true, -1, bit(1) | bit(17), 0, kRytm2);
        check(text(r, kRytm2) == "Delay: not on Rytm MKII", "rytm: no returns");
        r = compute(kStreaming, true, 2, bit(3), bit(3), kRytm2);
        check(text(r, kRytm2) == "RS/CP also on another DT", "rytm: warnings use its output names");
        check(sampleLine(0, bit(1), 0, nullptr, kRytm2) == "MIDI: BD", "rytm: the line names the track MIDI plays");
        check(sampleLine(0, bit(3), 2, nullptr, kRytm2) == "MIDI: RS (CP: MIDI Track 4)", "rytm: Auto on a shared output says how to reach the other");
        check(sampleLine(5, bit(3), 3, nullptr, kRytm2) == "MIDI: CP", "rytm: MIDI Track 4 is CP");
        check(sampleLine(14, bit(3), -1, nullptr, kRytm2) == "T13: unsupported on Rytm MKII", "rytm: no track 13");
        bool ok = true;
        for (int m = 0; m < kNumMsg; ++m)
            for (int p = 0; p < 21; ++p) ok &= fits(text(Status{(Msg) m, p}, kRytm2));
        for (int c = 0; c < 18; ++c)
            for (int t = -1; t < 12; ++t) ok &= fits(sampleLine(c, bit(1), t, nullptr, kRytm2));
        check(ok, "rytm: every text fits 31 bytes");
    }
    check(compute(1, true, 0, bit(1), bit(1)).msg == kSearching, "not_streaming: no warnings while searching");
    bool round = true;
    for (int m = 0; m < kNumMsg; ++m)
        for (int p = 0; p < 21; ++p)
        {
            const Status d = decode(code(Status{(Msg) m, p}));
            round &= d.msg == m && d.pair == p;
        }
    check(round, "code_roundtrip: decode(code(s)) == s");

    check(sampleLine(0, bit(5), 4, "PC Track") == "T5: PC Track", "sample_line: the MIDI track's sample");
    check(sampleLine(0, bit(5) | bit(6), -1, nullptr) == "MIDI off: several tracks", "sample_line: Auto, several tracks");
    check(sampleLine(1, bit(5), -1, nullptr) == "MIDI off", "sample_line: Off");
    check(sampleLine(0, bit(17), -1, nullptr) == " ", "sample_line: no track, nothing");
    const std::string longName(40, 'x');
    const std::string cut = sampleLine(12, bit(1), 10, longName.c_str());
    check(cut.size() == 31 && cut.compare(0, 5, "T11: ") == 0, "sample_line: a long name is cut to 31 bytes");
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
