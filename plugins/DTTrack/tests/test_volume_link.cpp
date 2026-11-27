// test_volume_link.cpp - GLOBAL's rules (volume_link.h): who publishes, who adopts, the group's lifetime.
#include "volume_link.h"

#include <cstdio>

namespace {
int g_failures = 0;
void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

using dtb::link::Group;
using dtb::link::VolumeLink;

// Run one instance's step and apply its action the way DTTrack does (budget always there).
VolumeLink::Action run(VolumeLink& l, bool linked, float& own)
{
    const VolumeLink::Action a = l.step(linked, own, dtb::link::read());
    if (a.publish) dtb::link::publish(a.value);
    if (a.adopt)
    {
        own = a.value;
        l.adopted(own);
    }
    return a;
}
} // namespace

int main()
{
    using namespace dtb::link;

    // The group word.
    {
        g_group.store(0);
        check(read().serial == 0, "empty: serial 0 means no group value");
        publish(-3.5f);
        const Group g = read();
        check(g.serial == 1 && g.value == -3.5f, "publish: value and serial 1");
        publish(2.0f);
        check(read().serial == 2 && read().value == 2.0f, "publish: serial counts up");
        g_group.store(pack(1.0f, 0xffffffffu));
        publish(4.0f);
        check(read().serial == 1, "publish: serial wraps past 0");
    }

    // Lifetime: the last instance out clears the group.
    {
        g_group.store(0);
        g_members.store(0);
        join();
        join();
        publish(-6.0f);
        leave();
        check(read().serial != 0, "leave: the group survives while an instance remains");
        leave();
        check(read().serial == 0, "leave: the last one out clears the group");
    }

    // Two instances.
    {
        g_group.store(0);
        VolumeLink a, b;
        float va = 0.0f, vb = 0.0f;
        a.baseline(va);
        b.baseline(vb);
        check(run(a, true, va).publish && read().value == 0.0f, "first_publishes: no group value yet -> publish");
        VolumeLink::Action r = run(b, true, vb);
        check(!r.publish && !r.adopt, "equal: same value as the group -> nothing");

        va = -4.0f;   // the knob on A
        check(run(a, true, va).publish && read().value == -4.0f, "moved: a turned knob publishes");
        r = run(b, true, vb);
        check(r.adopt && vb == -4.0f, "adopt: the other linked instance takes the value");
        r = run(b, true, vb);
        check(!r.publish && !r.adopt, "no_echo: after adopting, nothing is published back");
        r = run(a, true, va);
        check(!r.publish && !r.adopt, "settled: the publisher stays quiet");

        vb = -4.0f + 0.03f;   // a host write-back of the normalised value
        r = run(b, true, vb);
        check(!r.publish && !r.adopt, "tolerance: a write-back within 0.05 dB changes nothing");
    }

    // Unlinked instances keep their own value; switching on adopts.
    {
        g_group.store(0);
        VolumeLink a, c;
        float va = -2.0f, vc = 3.0f;
        a.baseline(va);
        c.baseline(vc);
        run(a, true, va);
        VolumeLink::Action r = run(c, false, vc);
        check(!r.publish && !r.adopt && vc == 3.0f, "unlinked: ignores the group");
        vc = 5.0f;
        r = run(c, false, vc);
        check(!r.publish && read().value == -2.0f, "unlinked: its knob publishes nothing");
        r = run(c, true, vc);
        check(r.adopt && vc == -2.0f, "switch_on: Global on jumps to the group value");
    }

    // A new instance adopts; a loaded instance publishes; a program change adopts.
    {
        g_group.store(0);
        VolumeLink a;
        float va = -7.0f;
        a.baseline(va);
        run(a, true, va);

        VolumeLink fresh;
        float vf = 0.0f;   // its default
        fresh.baseline(vf);
        check(run(fresh, true, vf).adopt && vf == -7.0f, "new_instance: adopts the group value");

        VolumeLink loaded;
        float vl = 1.5f;   // its saved value
        loaded.baseline(vl);
        loaded.markLoaded();
        check(run(loaded, true, vl).publish && read().value == 1.5f, "loaded: a saved value wins over the group");
        check(run(a, true, va).adopt && va == 1.5f, "loaded: the others follow it");

        float vp = 0.0f;   // a program change: reset() re-baselines to the program's 0 dB
        a.baseline(vp);
        check(run(a, true, vp).adopt && vp == 1.5f, "program_change: the linked instance takes the group value back");

        VolumeLink off;
        float vo = -10.0f;
        off.baseline(vo);
        off.markLoaded();
        run(off, false, vo);   // loaded with Global off ...
        check(run(off, true, vo).adopt && vo == 1.5f, "loaded_unlinked: switched on later, it adopts");
    }

    // Without the host notification budget the caller does not call adopted(): asked again next block.
    {
        g_group.store(0);
        publish(-1.0f);
        VolumeLink b;
        float vb = 0.0f;
        b.baseline(vb);
        VolumeLink::Action r = b.step(true, vb, read());
        check(r.adopt, "budget: adopt asked");
        r = b.step(true, vb, read());   // (not applied)
        check(r.adopt && !r.publish, "budget: asked again, not mistaken for a turned knob");
    }

    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
