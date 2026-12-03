// test_drives.cpp - which drives the recorder can write to, from the MPC's own /proc/mounts.
// Run: plugins/DTTrack/tests/run.sh
#include "drives.h"

#include <cstdio>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

using namespace dtb::rec;

// Measured on the MPC Live III, 2026-12-03 (the SSD is /dev/sda1).
static const char* kMpc =
    "/dev/dm-0 / ext4 ro,relatime 0 0\n"
    "rootfs /run/initramfs rootfs rw,size=4039924k,nr_inodes=1009981 0 0\n"
    "/dev/mmcblk0p11 /data ext4 rw,relatime 0 0\n"
    "/dev/nvme0n1p2 /nvme exfat rw,relatime,fmask=0022,dmask=0022,iocharset=utf8,errors=remount-ro 0 0\n"
    "/dev/nvme0n1p1 /synths exfat ro,relatime,fmask=0022,dmask=0022,iocharset=utf8,errors=remount-ro 0 0\n"
    "/dev/sda1 /media/B6BF-BDE0 exfat rw,nosuid,nodev,noexec,relatime,nosymfollow,fmask=0022 0 0\n";

int main()
{
    std::vector<Drive> d = parseMounts(kMpc);
    CHECK(d.size() == 2);
    if (d.size() == 2)
    {
        CHECK(d[0].path == "/nvme" && d[0].name == "Internal" && !d[0].external);
        CHECK(d[1].path == "/media/B6BF-BDE0" && d[1].name == "B6BF-BDE0" && d[1].external);
        CHECK(pick(d, false) == 1);
        CHECK(pick(d, true) == 0);
    }

    // Two externals: the one with more free space.
    std::vector<Drive> two = parseMounts(std::string(kMpc) + "/dev/sdb1 /media/SD exfat rw,noexec 0 0\n");
    CHECK(two.size() == 3);
    if (two.size() == 3)
    {
        two[1].freeBytes = 10000000000ull;
        two[2].freeBytes = 20000000000ull;
        CHECK(pick(two, false) == 2);
        two[1].freeBytes = 30000000000ull;
        CHECK(pick(two, false) == 1);
    }

    // No externals: internal. Nothing: -1.
    std::vector<Drive> internalOnly = parseMounts("/dev/nvme0n1p2 /nvme exfat rw 0 0\n");
    CHECK(internalOnly.size() == 1 && pick(internalOnly, false) == 0);
    CHECK(pick({}, false) == -1);
    CHECK(pick({}, true) == -1);
    std::vector<Drive> extOnly = parseMounts("/dev/sda1 /media/X exfat rw 0 0\n");
    CHECK(pick(extOnly, true) == -1);

    // Escaped spaces; read-only externals are skipped.
    std::vector<Drive> sp = parseMounts("/dev/sda1 /media/My\\040SSD exfat rw 0 0\n/dev/sdb1 /media/RO exfat ro 0 0\n");
    CHECK(sp.size() == 1 && sp[0].path == "/media/My SSD" && sp[0].name == "My SSD");

    Drive ssd{"/media/B6BF-BDE0", "B6BF-BDE0", true, 898700000000ull};
    CHECK(driveLine(ssd) == "-> B6BF-BDE0 898 GB free");

    // Review #5: an external drive that cannot be measured or is full is not offered (internal is).
    {
        std::vector<Drive> u = parseMounts(kMpc);
        u[0].freeBytes = 5000000000ull;
        u[1].freeBytes = 0;
        u = usable(u);
        CHECK(u.size() == 1 && !u[0].external && pick(u, false) == 0);
    }

    // The desktop scan always finds one internal drive.
    std::vector<Drive> s = scanDrives();
    CHECK(!s.empty() && !s[0].external);

    std::printf(g_fail ? "%d FAILED\n" : "ok\n", g_fail);
    return g_fail ? 1 : 0;
}
