// test_shared_switch.cpp - ALL and INT: one value shared by every instance (shared_switch.h).
// Run: plugins/DTTrack/tests/run.sh
#include "shared_switch.h"

#include <cstdio>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

using namespace dtb::link;

// One instance's step applied the way DTTrack does.
static SwitchLink::Action run(SwitchLink& l, int& own, SharedWord& g)
{
    const SwitchLink::Action a = l.step(own, g);
    if (a.publish) g.publish(a.value);
    if (a.adopt) { own = a.value; l.adopted(own); }
    return a;
}

int main()
{
    SharedWord g;
    g.join();
    g.join();
    SwitchLink a, b;
    int va = 0, vb = 0;
    a.baseline(va);
    b.baseline(vb);

    CHECK(run(a, va, g).publish);              // no group value yet: the first one publishes its own
    CHECK(g.read().value == 0 && g.read().serial != 0);
    CHECK(!run(b, vb, g).publish && vb == 0);  // same value: nothing to do

    va = 1;                                    // A turned on
    CHECK(run(a, va, g).publish && g.read().value == 1);
    CHECK(run(b, vb, g).adopt && vb == 1);     // B follows
    CHECK(!run(b, vb, g).adopt);               // ... once

    vb = 0;                                    // B turned off
    CHECK(run(b, vb, g).publish);
    CHECK(run(a, va, g).adopt && va == 0);

    // A loaded instance publishes its saved value even though it did not move.
    SwitchLink c;
    int vc = 1;
    c.baseline(vc);
    c.markLoaded();
    g.join();
    CHECK(run(c, vc, g).publish && g.read().value == 1);
    CHECK(run(a, va, g).adopt && va == 1);

    // The last one to leave clears the group.
    g.leave();
    g.leave();
    CHECK(g.read().serial != 0);
    g.leave();
    CHECK(g.read().serial == 0);

    std::printf(g_fail ? "%d FAILED\n" : "ok\n", g_fail);
    return g_fail ? 1 : 0;
}
