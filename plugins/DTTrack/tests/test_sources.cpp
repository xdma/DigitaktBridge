// test_sources.cpp - the source set's rules (source_set.h): Main exclusive, sanitising, the MIDI track.
#include "source_set.h"

#include <cstdio>

namespace {
int g_failures = 0;
void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
} // namespace

int main()
{
    using namespace dtb::sources;
    check(turnOn(0b110, 0) == 1u, "turn_on_main: Main on turns the others off");
    check(turnOn(1u, 5) == 1u << 5, "turn_on_track: a Track on turns Main off");
    check(turnOn(0b10, 3) == 0b1010u, "turn_on_adds: a Track on joins the set");
    check(turnOff(0b1010, 1) == 0b1000u, "turn_off: removes only that source");
    check(sanitize(0b11) == 0b10u, "sanitize: Main and others -> others");
    check(sanitize(1u) == 1u && sanitize(0b110) == 0b110u, "sanitize: a valid set stays");
    check(midiTrack(1u << 5, 0) == 4, "midi_auto_one: Auto with Track 5 -> channel 4");
    check(midiTrack((1u << 5) | (1u << 17), 0) == 4, "midi_auto_returns: returns do not count");
    check(midiTrack((1u << 5) | (1u << 6), 0) == -1, "midi_auto_two: two Tracks -> no MIDI");
    check(midiTrack(1u << 5, 1) == -1, "midi_off: Off -> no MIDI");
    check(midiTrack(0, 2 + 9) == 9, "midi_explicit: Track 10 whatever is on");
    check(midiTrack(1u, 0) == -1, "midi_auto_main: Main alone -> no MIDI");
    check(kAll == 0x1fffffu && kTracks == 0x1fffeu && kMain == 1u, "masks: 21 sources, Tracks are bits 1-16");
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
