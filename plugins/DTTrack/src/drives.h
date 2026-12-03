// drives.h - where the recorder can write: the MPC's internal drive and its external drives.
//
// Measured on the MPC Live III (2026-12-03): the internal drive "MPC User" is /nvme (exFAT, rw);
// external drives (USB SSD, SD card) are mounted at /media/<volume id> (exFAT, rw, noexec: writing is
// fine); /synths ("MPC Content") is read-only. Only these are offered.
//
// Recorder thread only (allocates, reads files).
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>
#include <sys/statvfs.h>

namespace dtb::rec {

struct Drive
{
    std::string path;
    std::string name;      // shown on the REC line
    bool external = false;
    uint64_t freeBytes = 0;
};

// /proc/mounts escapes space, tab, newline and backslash as \ooo.
inline std::string unescapeMount(const std::string& s)
{
    std::string out;
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '\\' && i + 3 < s.size())
        {
            const std::string oct = s.substr(i + 1, 3);
            if (oct.size() == 3 && oct.find_first_not_of("01234567") == std::string::npos)
            {
                out += (char) std::strtol(oct.c_str(), nullptr, 8);
                i += 3;
                continue;
            }
        }
        out += s[i];
    }
    return out;
}

// The writable drives in a /proc/mounts text: /nvme first (if mounted rw), then /media/* in file order.
inline std::vector<Drive> parseMounts(const std::string& procMounts)
{
    std::vector<Drive> internal, external;
    std::istringstream in(procMounts);
    std::string line;
    while (std::getline(in, line))
    {
        std::istringstream f(line);
        std::string dev, mp, type, opts;
        if (!(f >> dev >> mp >> type >> opts)) continue;
        const bool rw = opts == "rw" || opts.rfind("rw,", 0) == 0;
        if (!rw) continue;
        mp = unescapeMount(mp);
        if (mp == "/nvme") internal.push_back({mp, "Internal", false, 0});
        else if (mp.rfind("/media/", 0) == 0 && mp.size() > 7 && mp.find('/', 7) == std::string::npos)
            external.push_back({mp, mp.substr(7), true, 0});
    }
    internal.insert(internal.end(), external.begin(), external.end());
    return internal;
}

// The drive to record to: internalOnly -> the internal one; else the external with the most free
// space, else the internal one. -1: none.
inline int pick(const std::vector<Drive>& d, bool internalOnly)
{
    int internal = -1, best = -1;
    for (int i = 0; i < (int) d.size(); ++i)
    {
        if (!d[i].external) { if (internal < 0) internal = i; }
        else if (best < 0 || d[i].freeBytes > d[best].freeBytes) best = i;
    }
    if (internalOnly) return internal;
    return best >= 0 ? best : internal;
}

// Drop external drives that cannot be measured (pulled, still listed for a moment) or are full: Auto then
// falls back to the internal drive. The internal drive is always kept (its failure is reported).
inline std::vector<Drive> usable(const std::vector<Drive>& d)
{
    std::vector<Drive> out;
    for (const Drive& x : d)
        if (!x.external || x.freeBytes > 0) out.push_back(x);
    return out;
}

inline uint64_t freeBytesAt(const std::string& path)
{
    struct statvfs s;
    if (statvfs(path.c_str(), &s) != 0) return 0;
    return (uint64_t) s.f_bavail * (uint64_t) s.f_frsize;
}

// The drives now, with their free space. Desktop builds (tests, host simulator): one internal drive at
// $DTTRACK_REC_DIR, or /tmp.
inline std::vector<Drive> scanDrives()
{
#if defined(__linux__)
    std::string text;
    if (FILE* f = std::fopen("/proc/mounts", "r"))
    {
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
        std::fclose(f);
    }
    std::vector<Drive> d = parseMounts(text);
#else
    const char* dir = std::getenv("DTTRACK_REC_DIR");
    std::vector<Drive> d = {{dir && *dir ? dir : "/tmp", "Internal", false, 0}};
#endif
    for (Drive& x : d) x.freeBytes = freeBytesAt(x.path);
    return usable(d);
}

// "-> B6BF-BDE0 898 GB free" (the name cut so the line stays within 31 characters).
inline std::string driveLine(const Drive& d)
{
    char buf[64];
    const std::string name = d.name.substr(0, 12);
    std::snprintf(buf, sizeof buf, "-> %s %llu GB free", name.c_str(), (unsigned long long) (d.freeBytes / 1000000000ull));
    return buf;
}

} // namespace dtb::rec
