// usb_scan.h - the Elektron devices in Overbridge mode on USB, read from /sys/bus/usb/devices.
//
// The bridge looks once a second, also while other units stream, so this only reads small files the
// kernel keeps: no USB traffic, no libusb context. A folder per device ("3-1.2": bus 3, port 1, port 2
// of the hub there); its interfaces ("3-1.2:1.0") have no idVendor. In another USB mode a device has
// another product id, so it does not show up here.
//
// Not for the audio thread (reads files, allocates).
#pragma once

#include "units.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <string>
#include <vector>

namespace dtb {

struct UsbUnit
{
    Device device = kNoDevice;
    int pid = 0;
    int bus = 0, address = 0;
    std::string serial, path;   // path: the folder's name ("3-1.2")
    std::string port = "";      // portOf(): the same after every boot (empty: the path)
};

// Product ids in Overbridge mode (Overwitch's devices.json; the *_desc.h files have the same).
inline Device deviceForPid(int pid)
{
    switch (pid)
    {
        case 0x0b2b: return kDigitakt2;
        case 0x0b2c: return kDigitakt1;
        case 0x0b34: return kDigitone2;
        case 0x0b48: return kRytm2;
        case 0x0b36: return kDigitone1;
        case 0x0b2a: return kTonverk;
        default: return kNoDevice;
    }
}

inline std::string readSysLine(const std::string& path)
{
    std::string s;
    if (FILE* f = std::fopen(path.c_str(), "r"))
    {
        char buf[128];
        if (std::fgets(buf, sizeof buf, f)) s = buf;
        std::fclose(f);
    }
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    return s;
}

// The port a unit is in, the same after every boot. Not its folder's name: the 3 in "3-1.2" is the bus number, which
// the kernel counts up as controllers start (the MPC's one port was 3-1.1 one day and 5-1.1 another). So: the USB
// controller's address and the way through the hubs, "fc400000.usb 1.2". realPath: where the folder's link leads,
// ".../fc400000.usb/xhci-hcd.1.auto/usb5/5-1/5-1.2" (the xhci-hcd number is a count too). The name if it has no
// controller in it.
inline std::string portOf(const std::string& realPath, const std::string& name)
{
    const size_t dash = name.find('-'), bus = realPath.find("/usb");
    if (dash == std::string::npos || bus == std::string::npos) return name;
    std::string above = realPath.substr(0, bus);
    size_t slash = above.rfind('/');
    if (slash != std::string::npos && above.compare(slash + 1, 8, "xhci-hcd") == 0)
    {
        above.resize(slash);
        slash = above.rfind('/');
    }
    const std::string controller = slash == std::string::npos ? above : above.substr(slash + 1);
    return controller.empty() ? name : controller + " " + name.substr(dash + 1);
}

// By port path, so the order does not depend on the folder's.
inline std::vector<UsbUnit> scanUsb(const std::string& root = "/sys/bus/usb/devices")
{
    std::vector<UsbUnit> units;
    DIR* dir = opendir(root.c_str());
    if (!dir) return units;
    while (const dirent* e = readdir(dir))
    {
        const std::string name = e->d_name;
        if (name.empty() || name[0] == '.' || name.find(':') != std::string::npos) continue;
        const std::string d = root + "/" + name + "/";
        if (readSysLine(d + "idVendor") != "1935") continue;
        UsbUnit u;
        u.pid = (int) std::strtol(readSysLine(d + "idProduct").c_str(), nullptr, 16);
        u.device = deviceForPid(u.pid);
        u.bus = std::atoi(readSysLine(d + "busnum").c_str());
        u.address = std::atoi(readSysLine(d + "devnum").c_str());
        if (u.device == kNoDevice || u.bus <= 0 || u.address <= 0) continue;   // (gone while we read)
        u.serial = readSysLine(d + "serial");
        u.path = name;
        if (char* real = realpath((root + "/" + name).c_str(), nullptr))
        {
            u.port = portOf(real, name);
            std::free(real);
        }
        units.push_back(u);
    }
    closedir(dir);
    std::sort(units.begin(), units.end(), [](const UsbUnit& a, const UsbUnit& b) { return a.path < b.path; });
    return units;
}

// Is this a serial number of the unit's own? Not when it is empty, or zeros with at most a 1 at the end: the first
// Digitakt says "000000000001".
inline bool ownSerial(const std::string& serial)
{
    const size_t digit = serial.find_first_not_of('0');
    return digit != std::string::npos && serial.substr(digit) != "1";
}

// The identity of a unit that has no serial of its own, or shares it: its model and port.
inline Ident portIdent(const UsbUnit& u) { return makeIdent(u.device, "port " + (u.port.empty() ? u.path : u.port)); }

// Each unit's identity (units.h): its serial, or its port when that is not its own or another unit of the same model
// has it too.
inline std::vector<Ident> identify(const std::vector<UsbUnit>& units)
{
    std::vector<Ident> ids;
    for (const UsbUnit& u : units)
    {
        int same = 0;
        for (const UsbUnit& v : units) same += v.device == u.device && v.serial == u.serial;
        ids.push_back(!ownSerial(u.serial) || same > 1 ? portIdent(u) : makeIdent(u.device, u.serial));
    }
    return ids;
}

} // namespace dtb
