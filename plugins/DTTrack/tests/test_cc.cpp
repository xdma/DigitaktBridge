// test_cc.cpp - the Q-Link controls: what goes out, when, and what comes back.
#include "cc_params.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace dtb::cc;

namespace {

int g_failures = 0;
void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

struct Msg { int ch, cc, v; };
struct Sink
{
    std::vector<Msg> got;
    bool full = false;
    bool cc(int ch, int c, int v) { if (full) return false; got.push_back({ch, c, v}); return true; }
};

int index(const char* id)
{
    for (int i = 0; i < kCount; ++i)
        if (std::string(kDefs[i].id) == id) return i;
    return -1;
}

constexpr int kBlock = 128;

void blocks(Sender& s, const int* v, int ch, Sink& sink, int n)
{
    for (int i = 0; i < n; ++i) s.process(v, ch, kBlock, sink);
}

} // namespace

int main()
{
    int v[kCount];
    for (int i = 0; i < kCount; ++i) v[i] = kDefs[i].def;
    const int freq = index("f_freq"), speed = index("l1_speed"), dest = index("l1_dest");

    Sender s;
    Sink sink;
    s.rebaseline(v);
    blocks(s, v, 0, sink, 400);
    check(sink.got.empty(), "load: nothing is sent while values stay put");

    Sender fresh;
    fresh.rebaseline(v);
    v[freq] = 10;
    blocks(fresh, v, 0, sink, 10);   // inside the 0.5 s quiet time (the MPC writing loaded values again)
    check(sink.got.empty(), "quiet time after load: changes are absorbed, not sent");
    v[freq] = 127;

    v[freq] = 40;
    blocks(s, v, 0, sink, 1);
    check(sink.got.size() == 1 && sink.got[0].ch == 0 && sink.got[0].cc == 74 && sink.got[0].v == 40, "a turned knob sends its CC once");
    blocks(s, v, 0, sink, 20);
    check(sink.got.size() == 1, "an unchanged value is not sent again");

    sink.got.clear();
    for (int i = 0; i < 40; ++i) { v[freq] = 41 + i; s.process(v, 0, 32, sink); }   // a fast turn, 32-frame blocks
    blocks(s, v, 0, sink, 10);
    check(sink.got.size() <= 1 + 40 * 32 / Sender::kMinFrames + 1 && !sink.got.empty() && sink.got.back().v == 80,
          "a fast turn is rate-limited and ends on the newest value");

    sink.got.clear();
    v[speed] = 8192 + 300;
    blocks(s, v, 0, sink, 1);
    check(sink.got.size() == 2 && sink.got[0].cc == 102 && sink.got[0].v == (8492 >> 7) && sink.got[1].cc == 58 && sink.got[1].v == (8492 & 127),
          "hi-res LFO speed: MSB then LSB");

    sink.got.clear();
    v[dest] = 10;   // "Freq"
    blocks(s, v, 0, sink, 1);
    check(sink.got.size() == 1 && sink.got[0].cc == 105 && sink.got[0].v == 36, "LFO destination sends the Digitakt's code");

    check(index("mute") < 0, "no_mute: no Mute control");
    {
        int value = 0;
        check(s.inbound(94, 127, v, value) == -1, "no_mute: CC 94 from the Digitakt is ignored");
    }

    sink.got.clear();
    v[freq] = 5;
    s.process(v, 3, kBlock, sink);   // Source changed in the same block
    blocks(s, v, 3, sink, 400);
    check(sink.got.empty(), "a Source change sends nothing (the new track keeps its sound)");
    s.process(v, 4, kBlock, sink);   // another switch ...
    v[freq] = 7;
    s.process(v, 4, kBlock, sink);   // ... and a quick turn right after it
    check(sink.got.size() == 1 && sink.got[0].ch == 4 && sink.got[0].v == 7, "a turn right after a Source change reaches the new track");
    sink.got.clear();
    v[freq] = 5;
    blocks(s, v, 3, sink, 400);
    sink.got.clear();

    v[freq] = 6;
    blocks(s, v, -1, sink, 1);
    check(sink.got.empty(), "no channel (Main): nothing is sent");
    blocks(s, v, 3, sink, 400);
    check(sink.got.empty(), "back on a track: still nothing for changes made meanwhile");

    // The Digitakt's encoder: value and baseline both, so it is not sent back.
    int value = -1;
    const int i = s.inbound(74, 99, v, value);
    check(i == freq && value == 99, "the Digitakt's filter encoder moves the Freq control");
    v[freq] = value;
    blocks(s, v, 3, sink, 5);
    check(sink.got.empty(), "a value from the Digitakt is not sent back");

    // Echo guard: right after we sent, the Digitakt's (late) echo is ignored.
    v[freq] = 20;
    blocks(s, v, 3, sink, 1);
    check(s.inbound(74, 21, v, value) == -1, "within 50 ms of sending, the Digitakt's value is ignored");
    blocks(s, v, 3, sink, 30);
    check(s.inbound(74, 22, v, value) == freq, "after 50 ms it counts again");
    v[freq] = 22;

    // Hi-res from the Digitakt: MSB then LSB.
    int vs = v[speed];
    s.inbound(102, 70, v, vs);
    v[speed] = vs;
    s.inbound(58, 5, v, vs);
    v[speed] = vs;
    check(v[speed] == (70 << 7 | 5), "hi-res from the Digitakt: MSB then LSB make the value");
    check(s.inbound(105, 36, v, value) == dest && value == 10, "an LFO destination code maps back to its choice");
    check(s.inbound(105, 49, v, value) == -1, "an unknown destination code is ignored");
    check(s.inbound(3, 64, v, value) == -1, "a CC DT Track has no control for is ignored");

    // LFO3 (Digitakt II): Speed 78/62, Depth 86/63, Destination 28, Waveform 29.
    {
        const int l3depth = index("l3_depth"), l3dest = index("l3_dest"), l3wave = index("l3_wave");
        check(l3depth >= 0 && l3dest >= 0 && l3wave >= 0 && index("l3_speed") >= 0, "lfo3_cc_map: LFO3 controls exist");
        if (l3depth >= 0 && l3dest >= 0 && l3wave >= 0)
        {
            Sender s3;
            Sink k3;
            int w[kCount];
            for (int i = 0; i < kCount; ++i) w[i] = kDefs[i].def;
            s3.rebaseline(w);
            blocks(s3, w, 0, k3, Sender::kQuietFrames / kBlock + 2);
            w[l3depth] = 8492;
            blocks(s3, w, 0, k3, 1);
            check(k3.got.size() == 2 && k3.got[0].cc == 86 && k3.got[0].v == (8492 >> 7) && k3.got[1].cc == 63 &&
                      k3.got[1].v == (8492 & 127),
                  "lfo3_cc_map: LFO3 depth sends CC 86 then LSB 63");
            int val = 0;
            check(s3.inbound(28, 36, w, val) == l3dest && val == 10, "lfo3_cc_map: CC 28 code 36 sets LFO3 Dest to Freq");
            check(s3.inbound(29, 3, w, val) == l3wave && val == 3, "lfo3_cc_map: CC 29 sets LFO3 Wave");
        }
    }

    sink.got.clear();
    sink.full = true;
    v[freq] = 90;
    blocks(s, v, 3, sink, 1);
    sink.full = false;
    blocks(s, v, 3, sink, 5);
    check(sink.got.size() == 1 && sink.got[0].v == 90, "a full ring: sent again on a later block");

    {
        // dt1_cc_map: the first Digitakt's numbers (read off a DT1 on 2026-11-26), MSB only, nothing
        // for controls it does not have.
        using dtb::kDigitakt1;
        Sender s1;
        Sink k1;
        int w[kCount];
        for (int i = 0; i < kCount; ++i) w[i] = kDefs[i].def;
        s1.rebaseline(w);
        auto settle = [&] { for (int i = 0; i < Sender::kQuietFrames / kBlock + 2; ++i) s1.process(w, 0, kBlock, k1, kDigitakt1); };
        auto turn = [&](const char* id, int value) {
            k1.got.clear();
            w[index(id)] = value;
            for (int i = 0; i < 2; ++i) s1.process(w, 0, kBlock, k1, kDigitakt1);
        };
        settle();
        check(k1.got.empty(), "dt1_cc_map: nothing on load");
        turn("a_attack", 20);
        check(k1.got.size() == 1 && k1.got[0].cc == 78 && k1.got[0].v == 20, "dt1_cc_map: Attack is CC 78");
        turn("a_pan", 70);
        check(k1.got.size() == 1 && k1.got[0].cc == 10, "dt1_cc_map: Pan is CC 10");
        turn("a_volume", 90);
        check(k1.got.size() == 1 && k1.got[0].cc == 7, "dt1_cc_map: Amp Vol is CC 7");
        turn("x_delay", 30);
        check(k1.got.size() == 1 && k1.got[0].cc == 82, "dt1_cc_map: Delay send is CC 82");
        turn("x_drive", 30);
        check(k1.got.size() == 1 && k1.got[0].cc == 81, "dt1_cc_map: Drive is overdrive, CC 81");
        turn("l1_depth", 8492);
        check(k1.got.size() == 1 && k1.got[0].cc == 109 && k1.got[0].v == (8492 >> 7), "dt1_cc_map: LFO1 depth: CC 109, no LSB");
        turn("l2_speed", 9000);
        check(k1.got.size() == 1 && k1.got[0].cc == 112 && k1.got[0].v == (9000 >> 7), "dt1_cc_map: LFO2 speed: CC 112, no LSB");
        turn("l1_dest", 10);
        check(k1.got.size() == 1 && k1.got[0].cc == 105 && k1.got[0].v == 26, "dt1_cc_map: LFO1 Dest Freq sends code 26");
        turn("l2_dest", 33);
        check(k1.got.size() == 1 && k1.got[0].cc == 115 && k1.got[0].v == 19, "dt1_cc_map: LFO2 Dest Bit Red sends code 19");
        turn("l1_dest", 3);
        check(k1.got.empty() && !available(kDefs[index("l1_dest")], 3, kDigitakt1), "dt1_cc_map: Bank is no DT1 destination: nothing sent");
        turn("x_chorus", 50);
        check(k1.got.empty(), "dt1_cc_map: no chorus on a DT1: nothing sent");
        turn("l3_speed", 9000);
        turn("l3_dest", 10);
        check(k1.got.empty(), "dt1_cc_map: no LFO3 on a DT1: nothing sent (its CC 78 is Attack there)");
        for (int i = 0; i < Sender::kGuardFrames / kBlock + 2; ++i) s1.process(w, 0, kBlock, k1, kDigitakt1);   // past the echo guard
        int val = 0;
        check(s1.inbound(78, 40, w, val, kDigitakt1) == index("a_attack") && val == 40, "dt1_cc_map: inbound CC 78 is Attack, not LFO3");
        check(s1.inbound(105, 45, w, val, kDigitakt1) == index("l1_dest") && val == 32, "dt1_cc_map: inbound code 45 is Volume");
        check(s1.inbound(115, 3, w, val, kDigitakt1) == -1, "dt1_cc_map: LFO2 aimed at LFO1 (code 3) is ignored");
        check(s1.inbound(59, 5, w, val, kDigitakt1) == -1, "dt1_cc_map: no LSBs on a DT1");
        check(s1.inbound(12, 5, w, val, kDigitakt1) == -1, "dt1_cc_map: CC 12 is not chorus on a DT1");
        check(s1.inbound(81, 40, w, val, dtb::kNoDevice) == -1, "no_device: inbound CCs are ignored while no Digitakt is found");
        int dt1Codes = 0;
        for (int i = 0; i < kDestCount; ++i) dt1Codes += kDestCodes1[i] >= 0;
        check(dt1Codes == 29, "dt1_cc_map: None + the 28 destinations the DT1's DEST encoder sent");

        // The device changes (or is not known yet): nothing goes out for values set meanwhile.
        k1.got.clear();
        w[index("f_freq")] = 33;
        s1.process(w, 0, kBlock, k1, dtb::kNoDevice);
        s1.process(w, 0, kBlock, k1, dtb::kDigitakt2);
        s1.process(w, 0, kBlock, k1, dtb::kDigitakt2);
        check(k1.got.empty(), "dt1_cc_map: no device known, then a new one: no sends");
    }

    {
        // Analog Rytm MKII (manual appendix C): its numbers, its ranges, nothing for what it lacks.
        using dtb::kRytm2;
        Sender s2;
        Sink k;
        int w[kCount];
        for (int i = 0; i < kCount; ++i) w[i] = kDefs[i].def;
        s2.rebaseline(w);
        for (int i = 0; i < Sender::kQuietFrames / kBlock + 2; ++i) s2.process(w, 3, kBlock, k, kRytm2);
        check(k.got.empty(), "rytm: nothing on load");
        auto turn = [&](const char* id, int value) {
            k.got.clear();
            w[index(id)] = value;
            for (int i = 0; i < 4; ++i) s2.process(w, 3, kBlock, k, kRytm2);
        };
        struct { const char* id; int v, cc, out; } const sent[] = {
            {"f_freq", 50, 74, 50}, {"f_reso", 50, 75, 50}, {"f_env", 50, 77, 50}, {"f_decay", 50, 71, 50}, {"a_attack", 50, 78, 50},
            {"a_decay", 50, 80, 50}, {"a_pan", 50, 10, 50}, {"a_volume", 50, 7, 50}, {"s_tune", 70, 24, 70}, {"s_tune", 10, 24, 40},
            {"s_tune", 127, 24, 88}, {"s_start", 50, 28, 50}, {"s_start", 125, 28, 120}, {"s_length", 100, 29, 100}, {"s_length", 126, 29, 120},
            {"s_level", 50, 31, 50}, {"x_delay", 50, 82, 50}, {"x_reverb", 50, 83, 50}, {"x_drive", 50, 81, 50}, {"l1_speed", 50 << 7, 102, 50},
            {"l1_wave", 3, 106, 3}};
        for (const auto& t : sent)
        {
            turn(t.id, t.v);
            char what[80];
            std::snprintf(what, sizeof what, "rytm: %s %d is CC %d = %d", t.id, t.v, t.cc, t.out);
            check(k.got.size() == 1 && k.got[0].ch == 3 && k.got[0].cc == t.cc && k.got[0].v == t.out, what);
        }
        turn("l1_depth", 8492);
        check(k.got.size() == 2 && k.got[0].cc == 109 && k.got[0].v == (8492 >> 7) && k.got[1].cc == 118 && k.got[1].v == (8492 & 127),
              "rytm: LFO depth is CC 109 then its LSB 118");
        for (const char* id : {"x_chorus", "l1_dest", "l2_speed", "l2_depth", "l2_dest", "l2_wave", "l3_speed", "l3_depth", "l3_dest", "l3_wave"})
        {
            turn(id, 2);
            check(k.got.empty() && !available(kDefs[index(id)], 2, kRytm2), id);
        }
        int count = 0;
        bool synth = false;
        for (const Def& d : kDefs) { count += d.ar.cc >= 0; synth |= d.ar.cc >= 16 && d.ar.cc <= 23; }
        check(count == 18 && !synth, "rytm: 18 controls, none on a SYNTH page CC (16-23)");
        for (int i = 0; i < Sender::kGuardFrames / kBlock + 2; ++i) s2.process(w, 3, kBlock, k, kRytm2);
        int val = 0;
        check(s2.inbound(24, 60, w, val, kRytm2) == index("s_tune") && val == 60, "rytm: inbound CC 24 is Tune");
        check(s2.inbound(16, 60, w, val, kRytm2) == -1 && s2.inbound(105, 9, w, val, kRytm2) == -1, "rytm: SYNTH and LFO destination CCs are ignored");
        w[index("l1_depth")] = 64 << 7;
        check(s2.inbound(118, 5, w, val, kRytm2) == index("l1_depth") && val == ((64 << 7) | 5), "rytm: inbound LSB 118 is LFO depth's");
    }

    {
        // The first Digitone: its own numbers (read off a unit, cc_params.h), nothing for what it lacks.
        using dtb::kDigitone1;
        Sender s2;
        Sink k;
        int w[kCount];
        for (int i = 0; i < kCount; ++i) w[i] = kDefs[i].def;
        s2.rebaseline(w);
        for (int i = 0; i < Sender::kQuietFrames / kBlock + 2; ++i) s2.process(w, 2, kBlock, k, kDigitone1);
        check(k.got.empty(), "dn1: nothing on load");
        auto turn = [&](const char* id, int value) {
            k.got.clear();
            w[index(id)] = value;
            for (int i = 0; i < 4; ++i) s2.process(w, 2, kBlock, k, kDigitone1);
        };
        struct { const char* id; int v, cc, out; } const sent[] = {
            {"f_freq", 50, 23, 50}, {"f_reso", 50, 24, 50}, {"f_env", 50, 25, 50}, {"f_decay", 50, 71, 50}, {"a_attack", 50, 104, 50},
            {"a_decay", 50, 105, 50}, {"a_pan", 50, 10, 50}, {"a_volume", 50, 7, 50}, {"x_delay", 50, 13, 50}, {"x_reverb", 50, 14, 50},
            {"x_chorus", 50, 12, 50}, {"x_drive", 50, 9, 50}, {"l1_wave", 3, 111, 3}, {"l2_wave", 3, 117, 3}};
        int count = 0;
        for (const auto& t : sent)
        {
            turn(t.id, t.v);
            char what[80];
            std::snprintf(what, sizeof what, "dn1: %s %d is CC %d = %d", t.id, t.v, t.cc, t.out);
            check(k.got.size() == 1 && k.got[0].ch == 2 && k.got[0].cc == t.cc && k.got[0].v == t.out, what);
            ++count;
        }
        struct { const char* id; int cc; } const fine[] = {{"l1_speed", 28}, {"l1_depth", 29}, {"l2_speed", 30}, {"l2_depth", 31}};
        for (const auto& t : fine)
        {
            turn(t.id, (50 << 7) | 5);
            check(k.got.size() == 2 && k.got[0].cc == t.cc && k.got[0].v == 50 && k.got[1].cc == t.cc + 32 && k.got[1].v == 5, t.id);
            ++count;
        }
        for (const char* id : {"s_tune", "s_start", "s_length", "s_level", "l1_dest", "l2_dest", "l3_speed", "l3_depth", "l3_dest", "l3_wave"})
        {
            turn(id, 2);
            check(k.got.empty() && !available(kDefs[index(id)], 2, kDigitone1), id);
            ++count;
        }
        check(count == kCount, "dn1: every control is in one of the two lists");
        for (int i = 0; i < Sender::kGuardFrames / kBlock + 2; ++i) s2.process(w, 2, kBlock, k, kDigitone1);
        int val = 0;
        check(s2.inbound(23, 60, w, val, kDigitone1) == index("f_freq") && val == 60, "dn1: inbound CC 23 is Freq");
        w[index("l1_speed")] = 80 << 7;
        check(s2.inbound(60, 5, w, val, kDigitone1) == index("l1_speed") && val == ((80 << 7) | 5) &&
                  s2.inbound(55, 5, w, val, kDigitone1) == -1, "dn1: inbound LSB 60 is LFO1 Spd's; Freq's (55) is not used");
        check(s2.inbound(74, 2, w, val, kDigitone1) == -1 && s2.inbound(16, 2, w, val, kDigitone1) == -1,
              "dn1: its filter type (74) and Ratio B (16) are not our Freq and Tune");
    }

    {
        // The Digitone II and the Tonverk (their manuals, cc_params.h): every control's number, no LSB ever, nothing for
        // what they lack.
        struct Row { const char* id; int dn2, tv; };
        const Row rows[] = {
            {"f_freq", 16, 74}, {"f_reso", 17, 75}, {"f_env", 24, 77}, {"f_decay", 21, 71}, {"a_attack", 84, 83}, {"a_decay", 86, 85},
            {"a_pan", 89, 10}, {"a_volume", 90, 89}, {"s_tune", -1, 16}, {"s_start", -1, -1}, {"s_length", -1, -1}, {"s_level", -1, 95},
            {"x_delay", 30, 44}, {"x_reverb", 31, 45}, {"x_chorus", 29, 46}, {"x_drive", 81, 88},
            {"l1_speed", 102, 102}, {"l1_depth", 109, 104}, {"l1_dest", -1, -1}, {"l1_wave", 106, -1},
            {"l2_speed", 111, 105}, {"l2_depth", 118, 107}, {"l2_dest", -1, -1}, {"l2_wave", 115, -1},
            {"l3_speed", -1, -1}, {"l3_depth", -1, -1}, {"l3_dest", -1, -1}, {"l3_wave", -1, -1}};
        check(sizeof rows / sizeof rows[0] == (size_t) kCount, "dn2, tonverk: every control is in the table");
        for (const dtb::Device dev : {dtb::kDigitone2, dtb::kTonverk})
        {
            const std::string name = dev == dtb::kTonverk ? "tonverk: " : "dn2: ";
            Sender s2;
            Sink k;
            int w[kCount];
            for (int i = 0; i < kCount; ++i) w[i] = kDefs[i].def;
            s2.rebaseline(w);
            for (int i = 0; i < Sender::kQuietFrames / kBlock + 2; ++i) s2.process(w, 5, kBlock, k, dev);
            check(k.got.empty(), (name + "nothing on load").c_str());
            for (const Row& r : rows)
            {
                const int i = index(r.id), want = dev == dtb::kTonverk ? r.tv : r.dn2;
                const Kind kind = kDefs[i].kind;
                const int value = kind == Kind::HiRes ? (50 << 7) | 5 : kind == Kind::Wave || kind == Kind::Dest ? 3 : 50;
                k.got.clear();
                w[i] = value;
                for (int b = 0; b < 4; ++b) s2.process(w, 5, kBlock, k, dev);
                const bool right = want < 0 ? k.got.empty() && !available(kDefs[i], value, dev)
                                            : k.got.size() == 1 && k.got[0].ch == 5 && k.got[0].cc == want && k.got[0].v == (kind == Kind::Wave ? 3 : 50);
                check(right, (name + r.id).c_str());
            }
            for (int i = 0; i < Sender::kGuardFrames / kBlock + 2; ++i) s2.process(w, 5, kBlock, k, dev);
            bool back = true;
            for (int cc = 0; cc < 128; ++cc)   // each CC from the device moves the control that sends it, or none
            {
                int value = 0, owner = -1;
                for (const Row& r : rows)
                    if ((dev == dtb::kTonverk ? r.tv : r.dn2) == cc) owner = index(r.id);
                back &= s2.inbound(cc, 2, w, value, dev) == owner;
            }
            check(back, (name + "its own encoders move the same controls, other CCs none").c_str());
        }
    }

    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
