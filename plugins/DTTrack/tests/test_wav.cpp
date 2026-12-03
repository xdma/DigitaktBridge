// test_wav.cpp - the recorder's WAV writer: header, 24-bit samples, clipping, header updates.
// Run: plugins/DTTrack/tests/run.sh
#include "wav.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

static std::vector<unsigned char> slurp(const std::string& p)
{
    std::vector<unsigned char> b;
    FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) return b;
    int c;
    while ((c = std::fgetc(f)) != EOF) b.push_back((unsigned char) c);
    std::fclose(f);
    return b;
}
static uint32_t u32(const std::vector<unsigned char>& b, size_t o) { return b[o] | b[o + 1] << 8 | b[o + 2] << 16 | (uint32_t) b[o + 3] << 24; }
static uint16_t u16(const std::vector<unsigned char>& b, size_t o) { return (uint16_t) (b[o] | b[o + 1] << 8); }
static int32_t s24(const std::vector<unsigned char>& b, size_t o)
{
    int32_t v = b[o] | b[o + 1] << 8 | b[o + 2] << 16;
    return v & 0x800000 ? v - 0x1000000 : v;
}

int main()
{
    const std::string path = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp") + "/dtt_test_wav.wav";
    {
        dtb::WavWriter w;
        CHECK(w.open(path.c_str()));
        std::vector<float> lr(2000);
        for (int i = 0; i < 1000; ++i) { lr[2 * i] = i / 1000.0f; lr[2 * i + 1] = -i / 1000.0f; }
        CHECK(w.write(lr.data(), 10));
        CHECK(w.updateHeader());
        {
            const auto b = slurp(path);
            CHECK(b.size() == 44 + 60);
            CHECK(u32(b, 40) == 60);   // the header already counts 10 frames
        }
        CHECK(w.write(lr.data() + 20, 990));
        const float clip[2] = {2.0f, -2.0f};
        CHECK(w.write(clip, 1));
        CHECK(w.frames() == 1001);
        CHECK(w.close());
    }
    const auto b = slurp(path);
    CHECK(b.size() == 44 + 1001 * 6);
    CHECK(std::memcmp(b.data(), "RIFF", 4) == 0);
    CHECK(u32(b, 4) == 36 + 1001 * 6);
    CHECK(std::memcmp(b.data() + 8, "WAVEfmt ", 8) == 0);
    CHECK(u32(b, 16) == 16);
    CHECK(u16(b, 20) == 1);
    CHECK(u16(b, 22) == 2);
    CHECK(u32(b, 24) == 48000);
    CHECK(u32(b, 28) == 288000);
    CHECK(u16(b, 32) == 6);
    CHECK(u16(b, 34) == 24);
    CHECK(std::memcmp(b.data() + 36, "data", 4) == 0);
    CHECK(u32(b, 40) == 1001 * 6);
    CHECK(s24(b, 44 + 500 * 6) == (int32_t) std::lround(0.5 * 8388607));
    CHECK(s24(b, 44 + 500 * 6 + 3) == -(int32_t) std::lround(0.5 * 8388607));
    CHECK(s24(b, 44 + 1000 * 6) == 8388607);
    CHECK(s24(b, 44 + 1000 * 6 + 3) == -8388607);
    std::remove(path.c_str());
    std::printf(g_fail ? "%d FAILED\n" : "ok\n", g_fail);
    return g_fail ? 1 : 0;
}
