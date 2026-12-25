// test_notes.cpp - NoteRouter: notes out on the track's channel, nothing stuck.
#include "notes.h"

#include <cstdio>
#include <vector>

namespace {

int g_failures = 0;
void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

struct Msg { bool on; int ch, note, vel; };
struct Sink
{
    std::vector<Msg> got;
    bool full = false;
    bool on(int ch, int n, int v) { if (full) return false; got.push_back({true, ch, n, v}); return true; }
    bool off(int ch, int n) { got.push_back({false, ch, n, 0}); return true; }
};

} // namespace

int main()
{
    dtb::NoteRouter r;
    Sink s;
    r.update(0, 0, true, s);
    r.event(0x90, 60, 100, s);
    r.event(0x80, 60, 0, s);
    check(s.got.size() == 2 && s.got[0].on && s.got[0].ch == 0 && s.got[0].note == 60 && s.got[0].vel == 100 && !s.got[1].on,
          "note on/off goes to the track's channel");

    s.got.clear();
    r.update(0, 12, true, s);
    r.event(0x90, 60, 90, s);
    r.event(0x90, 64, 0, s);   // note-on with velocity 0 = off (64 never held: nothing)
    check(s.got.size() == 1 && s.got[0].note == 72, "Transpose shifts notes; vel-0 note-on of an unheld note sends nothing");

    s.got.clear();
    r.update(3, 12, true, s);   // Source changed: channel 4
    check(s.got.size() == 1 && !s.got[0].on && s.got[0].ch == 0 && s.got[0].note == 72, "Source change releases held notes on the old channel");
    s.got.clear();
    r.event(0x80, 60, 0, s);
    check(s.got.empty(), "the late note-off after a change sends nothing more");

    r.event(0x90, 40, 80, s);
    r.event(0x90, 41, 80, s);
    s.got.clear();
    r.update(3, 0, true, s);    // Transpose changed
    check(s.got.size() == 2 && r.heldCount() == 0, "Transpose change releases held notes");

    r.update(3, 0, true, s);
    r.event(0x90, 50, 80, s);
    s.got.clear();
    r.update(3, 0, false, s);   // transport stops
    check(s.got.size() == 1 && s.got[0].note == 50 && !s.got[0].on, "transport stop releases held notes");

    r.update(3, 0, false, s);
    r.event(0x90, 51, 80, s);
    s.got.clear();
    r.update(3, 0, false, s);   // stays stopped: live pad held, not released
    check(s.got.empty() && r.heldCount() == 1, "a pad held while stopped is not cut");
    r.event(0xB0, 123, 0, s);
    check(r.heldCount() == 0 && s.got.size() == 1, "All Notes Off from the MPC releases held notes");

    s.got.clear();
    r.update(-1, 0, true, s);   // Source = Main: no channel
    r.event(0x90, 60, 100, s);
    check(s.got.empty(), "no channel (Main, FX, Input): nothing sent");

    r.update(5, 0, true, s);
    r.event(0x90, 60, 100, s);
    r.event(0x90, 60, 100, s);   // the same note twice (two pads)
    s.got.clear();
    r.event(0x80, 60, 0, s);
    r.event(0x80, 60, 0, s);
    check(s.got.size() == 2 && r.heldCount() == 0, "the same note twice needs two note-offs");

    r.event(0xB0, 74, 10, s);
    r.event(0xE0, 0, 64, s);
    r.event(0xD0, 10, 0, s);
    check(s.got.size() == 2, "CCs, pitch bend, aftertouch from the MPC are ignored");

    s.full = true;
    r.event(0x90, 70, 100, s);
    s.full = false;
    s.got.clear();
    r.allOff(s);
    check(s.got.empty(), "a note the ring dropped is not counted as held");

    {
        // Analog Rytm: every note is the track's trigger.
        dtb::NoteRouter t;
        Sink k;
        t.update(3, 5, true, k, 3);
        t.event(0x90, 60, 100, k);
        t.event(0x90, 37, 90, k);
        check(k.got.size() == 2 && k.got[0].ch == 3 && k.got[0].note == 3 && k.got[1].note == 3 && k.got[1].vel == 90,
              "trigger: any note, whatever Transpose, is the track's trigger note");
        t.event(0x80, 60, 0, k);
        check(k.got.size() == 2, "trigger: the first pad released does not cut the second");
        t.event(0x80, 37, 0, k);
        check(k.got.size() == 3 && !k.got[2].on && k.got[2].note == 3, "trigger: the last one sends the note-off");
        t.event(0x90, 60, 100, k);
        k.got.clear();
        t.update(3, 5, true, k);   // a Digitakt now, same channel
        check(k.got.size() == 1 && !k.got[0].on && k.got[0].note == 3 && t.heldCount() == 0, "trigger: another device releases it");
    }

    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
