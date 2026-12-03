// wav.h - writes the recorder's files: RIFF WAV, 48000 Hz, stereo, 24-bit PCM.
//
// The header is written at open() with zero sizes and rewritten by updateHeader() (the recorder calls
// it every few seconds) and close(), so a file cut short by a crash still opens with what it had.
// Disk thread only: plain stdio, no allocation after open().
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>

namespace dtb {

class WavWriter
{
public:
    static constexpr int kRate = 48000;
    static constexpr int kChannels = 2;
    static constexpr int kBytes = 3;                        // per sample
    static constexpr int kFrameBytes = kChannels * kBytes;

    ~WavWriter() { close(); }

    bool open(const char* path)
    {
        close();
        frames_ = 0;
        f_ = std::fopen(path, "wb");
        return f_ && writeHeader();
    }

    // Interleaved L/R floats; clipped to +-1.
    bool write(const float* lr, int frames)
    {
        if (!f_) return false;
        while (frames > 0)
        {
            const int n = frames < kChunk ? frames : kChunk;
            unsigned char* p = buf_;
            for (int i = 0; i < n * kChannels; ++i)
            {
                float v = lr[i];
                v = v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : v;
                const int32_t s = (int32_t) std::lround(v * 8388607.0f);
                *p++ = (unsigned char) (s & 0xff);
                *p++ = (unsigned char) ((s >> 8) & 0xff);
                *p++ = (unsigned char) ((s >> 16) & 0xff);
            }
            if (std::fwrite(buf_, kFrameBytes, (size_t) n, f_) != (size_t) n) return false;
            frames_ += (uint64_t) n;
            lr += n * kChannels;
            frames -= n;
        }
        return true;
    }

    // Rewrite the header with the frames written so far and flush.
    bool updateHeader()
    {
        if (!f_) return false;
        const long end = std::ftell(f_);
        if (std::fseek(f_, 0, SEEK_SET) != 0) return false;
        const bool ok = writeHeader();
        return std::fseek(f_, end, SEEK_SET) == 0 && ok && std::fflush(f_) == 0;
    }

    bool close()
    {
        if (!f_) return true;
        const bool ok = updateHeader();
        const bool closed = std::fclose(f_) == 0;
        f_ = nullptr;
        return ok && closed;
    }

    uint64_t frames() const { return frames_; }

private:
    static constexpr int kChunk = 4096;   // frames per conversion

    bool writeHeader()
    {
        const uint32_t data = (uint32_t) (frames_ * kFrameBytes);
        unsigned char h[44];
        auto put32 = [&](int o, uint32_t v) { for (int i = 0; i < 4; ++i) h[o + i] = (unsigned char) (v >> (8 * i)); };
        auto put16 = [&](int o, uint32_t v) { h[o] = (unsigned char) v; h[o + 1] = (unsigned char) (v >> 8); };
        const char* tags = "RIFF....WAVEfmt ";
        for (int i = 0; i < 16; ++i) h[i] = (unsigned char) tags[i];
        put32(4, 36 + data);
        put32(16, 16);
        put16(20, 1);
        put16(22, kChannels);
        put32(24, kRate);
        put32(28, kRate * kFrameBytes);
        put16(32, kFrameBytes);
        put16(34, kBytes * 8);
        h[36] = 'd'; h[37] = 'a'; h[38] = 't'; h[39] = 'a';
        put32(40, data);
        return std::fwrite(h, 1, 44, f_) == 44;
    }

    FILE* f_ = nullptr;
    uint64_t frames_ = 0;
    unsigned char buf_[kChunk * kFrameBytes];
};

} // namespace dtb
