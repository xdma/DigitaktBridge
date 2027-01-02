// test_units.cpp - which devices are on USB (usb_scan.h, on a fake sysfs tree) and which instance plays
// which (units.h). Run: plugins/DTTrack/tests/run.sh
#include "units.h"
#include "usb_scan.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

using namespace dtb;

namespace {

std::string g_root;

void put(const std::string& dir, const char* file, const std::string& text)
{
    if (FILE* f = std::fopen((dir + "/" + file).c_str(), "w"))
    {
        std::fputs(text.c_str(), f);
        std::fclose(f);
    }
}

// One device folder as the MPC's /sys/bus/usb/devices has it.
void plug(const char* path, const char* vendor, const char* product, int bus, int address, const char* serial)
{
    const std::string d = g_root + "/" + path;
    mkdir(d.c_str(), 0755);
    put(d, "idVendor", std::string(vendor) + "\n");
    put(d, "idProduct", std::string(product) + "\n");
    put(d, "busnum", std::to_string(bus) + "\n");
    put(d, "devnum", std::to_string(address) + "\n");
    if (serial) put(d, "serial", std::string(serial) + "\n");
}

void unplug(const char* path)
{
    const std::string d = g_root + "/" + path;
    for (const char* f : {"idVendor", "idProduct", "busnum", "devnum", "serial"}) unlink((d + "/" + f).c_str());
    rmdir(d.c_str());
}

UnitList list(const std::vector<Ident>& ids)
{
    UnitList l;
    for (size_t i = 0; i < ids.size(); ++i) l.ident[i] = ids[i];
    return l;
}

std::vector<int> solve(const std::vector<Ident>& wants, const UnitList& units)
{
    std::vector<int> out(wants.size(), -7);
    resolve(wants.data(), (int) wants.size(), units, out.data());
    return out;
}

using V = std::vector<int>;

} // namespace

int main()
{
    char tmpl[] = "/tmp/dttrack-units-XXXXXX";
    g_root = mkdtemp(tmpl);

    // --- the scan ---
    CHECK(scanUsb(g_root + "/missing").empty());
    CHECK(scanUsb(g_root).empty());
    plug("usb3", "1d6b", "0002", 3, 1, "fc400000.usb");
    plug("3-1", "2109", "2817", 3, 2, "000000000");
    mkdir((g_root + "/3-1.2:1.0").c_str(), 0755);   // an interface: no idVendor there
    CHECK(scanUsb(g_root).empty());
    plug("3-1.2", "1935", "0b48", 3, 9, "RYTM77");
    plug("3-1.1", "1935", "0b2b", 3, 5, "DT0001");
    plug("3-1.3", "1935", "102b", 3, 6, "DT0002");   // a Digitakt II in USB audio mode: not ours
    std::vector<UsbUnit> u = scanUsb(g_root);
    CHECK(u.size() == 2);
    if (u.size() == 2)   // (by port path, whatever order the folder lists them in)
    {
        CHECK(u[0].device == kDigitakt2 && u[0].pid == 0x0b2b && u[0].bus == 3 && u[0].address == 5);
        CHECK(u[0].serial == "DT0001" && u[0].path == "3-1.1");
        CHECK(u[1].device == kRytm2 && u[1].address == 9 && u[1].serial == "RYTM77");
    }
    plug("3-1.4", "1935", "0b2c", 3, 10, nullptr);
    plug("4-1", "1935", "0b34", 4, 2, "DN");
    u = scanUsb(g_root);
    CHECK(u.size() == 4);
    if (u.size() == 4) CHECK(u[2].device == kDigitakt1 && u[2].serial.empty() && u[3].device == kDigitone2);

    // --- identities ---
    const std::vector<Ident> ids = identify(u);
    CHECK(ids.size() == 4);
    for (size_t i = 0; i < ids.size(); ++i)
    {
        CHECK(ids[i] != 0 && identDevice(ids[i]) == u[i].device);
        for (size_t j = 0; j < i; ++j) CHECK(ids[i] != ids[j]);
    }
    CHECK(identDevice(0) == kNoDevice);
    CHECK(deviceForPid(0x0b36) == kDigitone1 && identDevice(makeIdent(kDigitone1, "x")) == kDigitone1);
    CHECK(deviceForPid(0x0b2a) == kTonverk && identDevice(makeIdent(kTonverk, "x")) == kTonverk);
    CHECK(deviceForPid(0x102a) == kNoDevice);   // (a Tonverk in USB AUDIO/MIDI mode)
    CHECK(identDevice((Ident) (kLastDevice + 1) << 56) == kNoDevice);   // (saved by a later version)
    CHECK((int) kDigitakt1 == 1 && (int) kDigitakt2 == 2 && (int) kDigitone2 == 3 && (int) kRytm2 == 4 && (int) kDigitone1 == 5 && (int) kTonverk == 6);   // (projects hold them)
    // The serial is the identity: the same unit on another port, after a replug.
    unplug("3-1.1");
    plug("3-1.5", "1935", "0b2b", 3, 12, "DT0001");
    {
        const std::vector<UsbUnit> v = scanUsb(g_root);
        const std::vector<Ident> w = identify(v);
        bool found = false;
        for (size_t i = 0; i < v.size(); ++i) found = found || (v[i].path == "3-1.5" && w[i] == ids[0]);
        CHECK(found);
    }
    // Two units with one serial (or none): the port tells them apart, and does so again next time.
    {
        const UsbUnit a{kDigitakt2, 0x0b2b, 3, 5, "000000000", "3-1.1"}, b{kDigitakt2, 0x0b2b, 3, 6, "000000000", "3-1.2"};
        const UsbUnit c{kDigitakt2, 0x0b2b, 3, 7, "", "3-1.3"}, r{kRytm2, 0x0b48, 3, 8, "000000000", "3-1.4"};
        const std::vector<Ident> two = identify({a, b, c, r});
        CHECK(two[0] != two[1] && two[1] != two[2] && two[0] != two[2]);
        CHECK(identify({a, b, c, r}) == two);
        CHECK(two[3] == identify({r})[0]);   // (the serial repeats on another model only: still its own)
    }
    // A first Digitakt's serial is "000000000001" (seen on the MPC): a placeholder, the same on every unit for all we
    // know. The port is the identity then, also while the unit is alone: which one came first must not matter later.
    {
        const UsbUnit a{kDigitakt1, 0x0b2c, 3, 4, "000000000001", "3-1.1"}, b{kDigitakt1, 0x0b2c, 3, 5, "000000000001", "3-1.2"};
        const std::vector<Ident> both = identify({a, b});
        CHECK(both[0] != both[1] && identify({a})[0] == both[0] && identify({b})[0] == both[1]);
        CHECK(!ownSerial("") && !ownSerial("000000000000") && !ownSerial("000000000001") && !ownSerial("1"));
        CHECK(ownSerial("000000000010") && ownSerial("000000000012") && ownSerial("DT0001") && ownSerial("10"));
    }

    // The bus number is the kernel's count at boot (the MPC's port was bus 3 one day, bus 5 another): the port is the USB
    // controller's address and the way through the hubs, without it.
    {
        const std::string dir = "/sys/devices/platform/";
        CHECK(portOf(dir + "fc400000.usb/xhci-hcd.1.auto/usb5/5-1/5-1.1", "5-1.1") == "fc400000.usb 1.1");
        CHECK(portOf(dir + "fc400000.usb/xhci-hcd.0.auto/usb3/3-1/3-1.1", "3-1.1") == "fc400000.usb 1.1");
        CHECK(portOf(dir + "fc800000.usb/usb3/3-1", "3-1") == "fc800000.usb 1");
        CHECK(portOf(g_root + "/3-1.1", "3-1.1") == "3-1.1");   // (no controller in the path: the name as it is)
        CHECK(portOf("", "3-1.1") == "3-1.1");
        auto at = [](const char* path, const char* port) {
            return UsbUnit{kDigitakt2, 0x0b2b, 5, 5, "000000000001", path, port};
        };
        const Ident a = identify({at("5-1.1", "fc400000.usb 1.1")})[0];
        CHECK(identify({at("3-1.1", "fc400000.usb 1.1")})[0] == a);
        CHECK(identify({at("5-1.2", "fc400000.usb 1.2")})[0] != a && identify({at("5-1.1", "fc800000.usb 1.1")})[0] != a);
        CHECK(portIdent(at("3-1.1", "fc400000.usb 1.1")) == a);   // (what the bridge uses when a serial is taken)
        // The scan fills it in, through the folder's link.
        const std::string real = g_root + "/fc400000.usb/xhci-hcd.1.auto/usb5/5-9";
        for (const char* d : {"/fc400000.usb", "/fc400000.usb/xhci-hcd.1.auto", "/fc400000.usb/xhci-hcd.1.auto/usb5"}) mkdir((g_root + d).c_str(), 0755);
        plug("fc400000.usb/xhci-hcd.1.auto/usb5/5-9", "1935", "0b2b", 5, 9, "000000000001");
        CHECK(symlink(real.c_str(), (g_root + "/5-9").c_str()) == 0);
        std::string port;
        for (const UsbUnit& v : scanUsb(g_root))
            if (v.path == "5-9") port = v.port;
        CHECK(port == "fc400000.usb 9");
        unlink((g_root + "/5-9").c_str());
        unplug("fc400000.usb/xhci-hcd.1.auto/usb5/5-9");
        for (const char* d : {"/fc400000.usb/xhci-hcd.1.auto/usb5", "/fc400000.usb/xhci-hcd.1.auto", "/fc400000.usb"}) rmdir((g_root + d).c_str());
    }

    // --- who plays what ---
    const Ident dtA = makeIdent(kDigitakt2, "A"), dtB = makeIdent(kDigitakt2, "B"), dtC = makeIdent(kDigitakt2, "C");
    const Ident ar = makeIdent(kRytm2, "R"), dt1 = makeIdent(kDigitakt1, "1");
    CHECK(solve({0, dtA}, list({})) == (V{-1, -1}));
    CHECK(solve({0, 0}, list({dtA, ar})) == (V{0, 0}));            // no choice yet: the first
    CHECK(solve({0}, list({0, ar})) == (V{1}));                     // (place 0 is empty)
    CHECK(solve({ar, dtA, ar}, list({dtA, ar})) == (V{1, 0, 1}));   // exactly those
    CHECK(solve({ar}, list({dtA, dt1})) == (V{-1}));                // the wanted model is not there: none
    CHECK(solve({dt1}, list({dtA})) == (V{-1}));                    // another Digitakt model is another device
    CHECK(solve({dtB}, list({ar, dtA})) == (V{1}));                 // the same model, another unit: taken ...
    CHECK(solve({dtB, dtA}, list({ar, dtA})) == (V{-1, 1}));        // ... unless someone wants exactly that one
    CHECK(solve({dtA, dtB}, list({ar, dtA})) == (V{1, -1}));        // (whatever the order)
    CHECK(solve({dtC, dtA}, list({dtA, dtB})) == (V{1, 0}));        // the free one of two
    CHECK(solve({dtB}, list({dtA, dtB})) == (V{1}));                // it came back: exact again

    // --- the DEVICE button ---
    CHECK(nextUnit(list({dtA}), 0) == 0);
    CHECK(nextUnit(list({dtA, ar}), 0) == 1);
    CHECK(nextUnit(list({dtA, ar}), 1) == 0);
    CHECK(nextUnit(list({dtA, 0, ar}), 0) == 2);
    CHECK(nextUnit(list({0, ar}), -1) == 1);
    CHECK(nextUnit(list({}), -1) == -1);
    CHECK(!canSwitch(list({}), -1));
    CHECK(!canSwitch(list({dtA}), 0));      // one device, and it is the one: no button
    CHECK(canSwitch(list({dtA}), -1));      // the wanted one is missing, another is there
    CHECK(canSwitch(list({dtA, ar}), 0));

    // --- names ---
    CHECK(unitName(list({dtA}), 0) == "Digitakt II");
    CHECK(unitName(list({dtA, ar}), 1) == "Rytm MKII");
    const std::string first = unitName(list({dtA, dtB}), 0), second = unitName(list({dtA, dtB}), 1);
    CHECK((first == "Digitakt II A" && second == "Digitakt II B") || (first == "Digitakt II B" && second == "Digitakt II A"));
    CHECK(unitName(list({dtB, dtA}), 0) == second);   // (the letter goes with the unit, not with the place)
    CHECK(unitName(list({dtA}), 3) == "");
    CHECK(unitPlace(list({dtA}), 0) == "");
    CHECK(unitPlace(list({dtA, 0, ar}), 2) == "2/2");
    CHECK(unitPlace(list({dtA, ar}), 0) == "1/2");

    // Short names for files and tracks: the model's own; a letter with two of a model.
    CHECK(unitTag(list({dtA, ar}), 0) == "DT2");
    CHECK(unitTag(list({dt1, ar}), 0) == "DT1");
    CHECK(unitTag(list({dt1, ar}), 1) == "AR");
    CHECK(unitTag(list({makeIdent(kDigitone2, "x")}), 0) == "DN2");
    CHECK(unitTag(list({makeIdent(kTonverk, "x")}), 0) == "TV" && trackPrefix(kTonverk) == "TV");
    CHECK(unitTag(list({makeIdent(kDigitone1, "x"), dtA}), 0) == "DN1");
    CHECK(unitTag(list({dtA, dtB}), 0) == "DT2" + first.substr(first.size() - 1));

    for (const char* p : {"usb3", "3-1", "3-1.2", "3-1.3", "3-1.4", "3-1.5", "4-1"}) unplug(p);
    rmdir((g_root + "/3-1.2:1.0").c_str());
    rmdir(g_root.c_str());
    std::printf(g_fail ? "%d FAILED\n" : "units: all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
