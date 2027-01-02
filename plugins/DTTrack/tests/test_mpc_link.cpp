// test_mpc_link.cpp - the link's text codec, frames and BUILD protocol (mpc_link.h), against a fake script.
// Built by run.sh with src/mpc_link.cpp, src/companion.cpp and src/bridge.cpp (desktop stub).
#include "mpc_link.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace dtb::mpclink;

static int g_failed = 0;
#define CHECK(c)                                                                 \
    do {                                                                         \
        if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_failed; } \
    } while (0)

// The fake script: what the plugin sent, decoded.
struct Script
{
    Reassembler r;
    std::vector<std::pair<char, std::vector<std::string>>> got;
    void operator()(const std::string& frame)
    {
        CHECK(frame.size() <= 210);
        for (size_t i = 1; i + 1 < frame.size(); ++i) CHECK(((unsigned char) frame[i]) < 0x80);
        char kind = 0;
        std::string text;
        if (r.feed((const uint8_t*) frame.data(), frame.size(), kind, text)) got.push_back({kind, split(text)});
    }
};

static void testCodec()
{
    const std::string odd = std::string("a|b%c\n") + "\xC3\xA4" + "/DT Track Recordings/T01 Kick.wav";
    CHECK(unescape(escape(odd)) == odd);
    CHECK(escape("a|b") == "a%7Cb");
    CHECK(split(join({"x", "", "y|z"})) == (std::vector<std::string>{"x", "", "y|z"}));
    CHECK(split("") == std::vector<std::string>{""});

    // A long message goes in several frames and comes back whole.
    std::string longText(1000, 'q');
    const std::vector<std::string> f = frames('A', longText, 200);
    CHECK(f.size() == 5);
    Reassembler r;
    char kind = 0;
    std::string text;
    for (size_t i = 0; i < f.size(); ++i)
    {
        const bool done = r.feed((const uint8_t*) f[i].data(), f[i].size(), kind, text);
        CHECK(done == (i + 1 == f.size()));
    }
    CHECK(kind == 'A' && text == longText);
    // Not ours: ignored.
    const uint8_t other[] = {0xF0, 0x00, 0x20, 0x3C, 0x10, 0x00, 0xF7};
    CHECK(!r.feed(other, sizeof other, kind, text));

    CHECK(trackName(3, dtb::kDigitakt2) == "DT 3" && trackName(17, dtb::kDigitakt1) == "DT Delay" && trackName(0, dtb::kDigitone2) == "DN Main" &&
          trackName(3, dtb::kRytm2) == "AR RS/CP" && trackName(20, dtb::kRytm2) == "AR Input");
    CHECK(trackName(8, dtb::kTonverk) == "TV 8" && trackName(9, dtb::kTonverk) == "TV Bus 1" && trackName(18, dtb::kTonverk) == "TV Send 2" &&
          trackName(20, dtb::kTonverk) == "TV Input" && trackName(9, dtb::kDigitone2) == "DN 9");
    {
        // Several devices: the names say which one only where the usual ones would not.
        using namespace dtb;
        UnitList l;
        l.ident[0] = makeIdent(kDigitakt2, "a");
        l.ident[1] = makeIdent(kRytm2, "b");
        CHECK(trackPrefix(l, 0) == "DT" && trackPrefix(l, 1) == "AR");
        // Gone before the build starts: the usual names of the device it played.
        CHECK(trackPrefix(l, 5).empty() && trackPrefix(l, -1).empty());
        CHECK(trackName(1, kRytm2, trackPrefix(l, -1)) == "AR BD" && trackName(3, kDigitone2, trackPrefix(l, 5)) == "DN 3");
        l.ident[2] = makeIdent(kDigitakt1, "c");
        CHECK(trackPrefix(l, 0) == "DT2" && trackPrefix(l, 2) == "DT1" && trackPrefix(l, 1) == "AR");
        l.ident[2] = makeIdent(kRytm2, "d");
        CHECK(trackPrefix(l, 0) == "DT" && trackPrefix(l, 1) != trackPrefix(l, 2) && trackPrefix(l, 1).rfind("AR", 0) == 0 &&
              trackPrefix(l, 1).size() == 3);
        l.ident[3] = makeIdent(kDigitone1, "e");
        CHECK(trackPrefix(l, 3) == "DN" && trackName(4, kDigitone1, trackPrefix(l, 3)) == "DN 4");
        l.ident[4] = makeIdent(kDigitone2, "f");
        CHECK(trackPrefix(l, 3) == "DN1" && trackPrefix(l, 4) == "DN2");
        CHECK(trackName(3, kDigitakt2, "DT2") == "DT2 3" && trackName(3, kRytm2, "ARB") == "ARB RS/CP");

        // The messages on the MPC's screen: one device as ever, several by name.
        Announcer an;
        bool on[kMaxUnits] = {};
        UnitList one;
        one.ident[0] = l.ident[0];
        using Lines = std::vector<std::string>;
        CHECK(an.step(one, on).empty());
        on[0] = true;
        CHECK(an.step(one, on) == Lines{"Connected: Digitakt II"} && an.step(one, on).empty());
        UnitList two = one;
        two.ident[1] = l.ident[1];
        on[1] = true;
        CHECK(an.step(two, on) == Lines{"Connected: Rytm MKII"});
        on[1] = false;
        CHECK(an.step(one, on) == Lines{"Rytm MKII: USB connection lost"});
        on[0] = false;
        CHECK(an.step(UnitList(), on) == Lines{"USB connection lost"} && an.step(UnitList(), on).empty());
        // Another device at the same place between two looks.
        on[0] = true;
        an.step(one, on);
        UnitList other;
        other.ident[0] = l.ident[1];
        CHECK(an.step(other, on) == Lines({"USB connection lost", "Connected: Rytm MKII"}));
    }
}

static void testBuild()
{
    Script script;
    Link link([&](const std::string& f) { script(f); });
    link.opened("1.3.0", "Digitakt II");
    CHECK(script.got.size() == 1 && script.got[0].first == 'H' && script.got[0].second[2] == "Digitakt II");

    const uint32_t before = link.newSerial();   // an instance that was there already
    // No script yet: no build.
    CHECK(!link.startBuild({3, 5}, dtb::kDigitakt2, 0.0));
    CHECK(link.progress().result == Link::kNoScript);

    link.received('h', "1|1.0", 0.0);
    CHECK(link.scriptPresent());
    CHECK(script.got.back().first == 'H');   // answered with our hello

    CHECK(link.startBuild({3, 5}, dtb::kDigitakt2, 1.0));
    CHECK(!link.startBuild({7}, dtb::kDigitakt2, 1.0));   // one at a time
    CHECK(script.got.back().first == 'B' && script.got.back().second[0] == "2");
    CHECK(link.progress().running && link.progress().total == 2);
    CHECK(link.nextSource() == kNoSource);       // nothing queued until the template is saved

    link.received('N', "", 1.1);
    CHECK(script.got.back().first == 'T' && script.got.back().second[0] == "DT 3");
    CHECK(link.nextSource() == 3);
    CHECK(!link.claim(3, before));               // an old instance never claims
    const uint32_t first = link.newSerial();
    CHECK(link.claim(3, first));
    CHECK(!link.claim(3, link.newSerial()));     // taken
    link.tick(1.2);
    CHECK(script.got.back().first == 'T');       // nothing yet: not applied
    link.applied(3);
    link.tick(1.3);
    CHECK(script.got.back().first == 'T' && script.got.back().second[0] == "DT 5");
    CHECK(link.progress().made == 1);

    // The instance that claimed 5 goes before applying it: 5 is queued again for the next one.
    const uint32_t second = link.newSerial();
    CHECK(link.claim(5, second));
    link.unclaim(5);
    CHECK(link.nextSource() == 5);
    CHECK(link.claim(5, link.newSerial()));
    link.applied(5);
    link.tick(1.5);
    CHECK(script.got.back().first == 'D' && script.got.back().second[0] == "2" && script.got.back().second[1].empty());
    CHECK(!link.building() && link.progress().result == Link::kDone && link.progress().made == 2);

    // A build that gets no instance times out and says so.
    CHECK(link.startBuild({9}, dtb::kDigitone2, 10.0, "DNA"));
    link.received('N', "", 10.1);
    CHECK(script.got.back().second[0] == "DNA 9");
    link.tick(19.0);
    CHECK(!link.building() && link.progress().result == Link::kFailed);
    CHECK(script.got.back().first == 'D' && !script.got.back().second[1].empty());
    CHECK(link.nextSource() == kNoSource);

    // The script fails: the build ends with its error.
    CHECK(link.startBuild({2}, dtb::kDigitakt2, 20.0));
    link.received('F', escape("track limit"), 20.1);
    CHECK(!link.building() && script.got.back().first == 'D' && script.got.back().second[1] == "track limit");

    // The script was switched off after its hello: B gets no answer, the build ends as "no script" and the
    // next one is refused at once, until the script says hello again.
    CHECK(link.startBuild({4}, dtb::kDigitakt2, 30.0));
    link.tick(38.5);
    CHECK(!link.building() && link.progress().result == Link::kNoScript && !link.scriptPresent());
    CHECK(!link.startBuild({4}, dtb::kDigitakt2, 40.0) && link.progress().result == Link::kNoScript);
    link.received('h', "1|1.0", 41.0);
    CHECK(link.scriptPresent());

    // Takes and messages.
    link.addTakes({{"/media/X/DT Track Recordings/2026-12-18 10-00-00/T01.wav", "DT 10-00-00 T01"}});
    CHECK(script.got.back().first == 'A' && script.got.back().second.size() == 2);
    link.message("DT Track", "Connected: Digitakt II");
    CHECK(script.got.back().first == 'M' && script.got.back().second[1] == "Connected: Digitakt II");
}

int main()
{
    testCodec();
    testBuild();
    if (g_failed) { std::printf("%d failed\n", g_failed); return 1; }
    std::printf("all passed\n");
    return 0;
}
