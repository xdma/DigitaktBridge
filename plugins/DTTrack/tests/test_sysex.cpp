// test_sysex.cpp - the Elektron SysEx codec against the golden vectors of Digitakt AI
// Performer's ElektronSysexTest.kt (which match Elektroid and a real Digitakt II).
#include "elektron_sysex.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace dtb::sysex;

namespace {

int g_failures = 0;
void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

bool equals(const uint8_t* a, size_t n, std::vector<uint8_t> b) { return n == b.size() && std::memcmp(a, b.data(), n) == 0; }

// A reply as the Digitakt would send it: [0..1] 0, [2..3] seq, [4] opcode | 0x80, body.
std::vector<uint8_t> reply(uint16_t seq, uint8_t opcode, const std::vector<uint8_t>& body)
{
    std::vector<uint8_t> msg = {0, 0, (uint8_t) (seq >> 8), (uint8_t) seq, (uint8_t) (opcode | 0x80)};
    msg.insert(msg.end(), body.begin(), body.end());
    std::vector<uint8_t> out(kHeader, kHeader + 6);
    std::vector<uint8_t> packed(msg.size() * 2 + 8);
    packed.resize(encode(msg.data(), msg.size(), packed.data()));
    out.insert(out.end(), packed.begin(), packed.end());
    out.push_back(0xF7);
    return out;
}

void u32(std::vector<uint8_t>& b, uint32_t v) { for (int k = 0; k < 4; ++k) b.push_back((uint8_t) (v >> (24 - 8 * k))); }
void u16(std::vector<uint8_t>& b, uint16_t v) { b.push_back((uint8_t) (v >> 8)); b.push_back((uint8_t) v); }

} // namespace

int main()
{
    uint8_t f[128];
    size_t n = frame(0, kPing, nullptr, 0, f);
    check(equals(f, n, {0xF0, 0x00, 0x20, 0x3C, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0xF7}), "ping frame matches Elektroid");

    n = ramRead(1, f);
    check(equals(f, n, {0xF0, 0x00, 0x20, 0x3C, 0x10, 0x00, 0x03, 0x00, 0x01, 0x00, 0x00, 0x17, 0x7F, 0x7F, 0x60, 0x7F, 0x7F, 0xF7}),
          "RAM read frame packs the high bits");

    bool inverse = true;
    uint8_t src[300], packed[400], back[300];
    for (int i = 0; i < 300; ++i) src[i] = (uint8_t) (i * 37);
    for (size_t len : {0, 1, 6, 7, 8, 14, 300})
    {
        const size_t p = encode(src, len, packed);
        const size_t d = decode(packed, p, back);
        if (d != len || std::memcmp(src, back, len) != 0) inverse = false;
    }
    check(inverse, "decode inverts encode");

    const uint8_t foreign[] = {0xF0, 0x7E, 0x00, 0x06, 0x02, 0x00, 0x20, 0x3C, 0x0C, 0x00, 0x00, 0x00, 0xF7};
    uint8_t buf[16384];
    Reply r;
    check(!unframe(foreign, sizeof foreign, buf, r), "foreign SysEx is ignored");

    // RAM read reply: 2 pool slots, then 16 tracks (track 1: slot 131 > 127, track 2: none).
    std::vector<uint8_t> ram;
    u32(ram, 2);
    for (int s = 1; s <= 2; ++s) { u32(ram, 0); u32(ram, 0); u16(ram, (uint16_t) s); ram.push_back(0); }
    u32(ram, 16);
    for (int t = 0; t < 16; ++t)
    {
        u32(ram, t == 0 ? 0xAABBCCDD : 0);
        u32(ram, t == 0 ? 1000 : 0);
        u16(ram, t == 0 ? 131 : 0);
    }
    std::vector<uint8_t> raw = reply(7, kRamRead, ram);
    TrackSample tracks[kMaxTracks];
    int count = 0;
    const bool parsed = unframe(raw.data(), raw.size(), buf, r) && r.seq == 7 && r.opcode == kRamRead && parseRam(r, tracks, count);
    check(parsed && count == 16, "RAM read: 16 tracks");
    check(parsed && tracks[0].slot == 131 && tracks[0].hash == 0xAABBCCDD && tracks[0].size == 1000, "RAM read: track 1 slot 131 (u16), hash, size");
    check(parsed && tracks[1].slot == 0, "RAM read: track 2 has no sample");

    // Path reply: status 1, 8 bytes, path.
    std::vector<uint8_t> body = {1, 0, 0, 0, 0, 0, 0, 0, 0};
    const std::string path = "/factory/Drums/Electronic/Booming/BD Booming";
    body.insert(body.end(), path.begin(), path.end());
    body.push_back(0);
    raw = reply(8, kPathByHash, body);
    char name[32] = "";
    check(unframe(raw.data(), raw.size(), buf, r) && parseSampleName(r, name, sizeof name) && std::string(name) == "BD Booming",
          "path reply: sample name is the last path part");

    // Pieces: ALSA may split a long SysEx into several events.
    Assembler<4096> as;
    int complete = 0;
    size_t got = 0;
    for (size_t i = 0; i < raw.size(); i += 5)
        as.feed(raw.data() + i, raw.size() - i < 5 ? raw.size() - i : 5, [&](const uint8_t*, size_t len) { ++complete; got = len; });
    check(complete == 1 && got == raw.size(), "assembler joins a split SysEx");

    Assembler<16> small;
    complete = 0;
    small.feed(raw.data(), raw.size(), [&](const uint8_t*, size_t) { ++complete; });
    check(complete == 0, "assembler drops a SysEx longer than its buffer");

    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
