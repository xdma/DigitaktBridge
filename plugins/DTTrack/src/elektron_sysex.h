// elektron_sysex.h - the Elektron SysEx protocol as Elektroid documents it (dagargo/elektroid,
// src/connectors/elektron.c), the read-only subset DT Track needs: ping, OS version, the
// per-track sample slots (RAM read) and a sample's path by hash and size.
// Ported from Digitakt AI Performer's ElektronSysex.kt (verified on a Digitakt II, OS 1.17).
//
// Frame: F0 00 20 3C 10 00 + payload in 7-bit packing + F7.
// Message before packing: [0..1] sequence u16 BE, [2..3] 0, [4] opcode, then arguments.
// Reply: [2..3] the request's sequence, [4] opcode | 0x80, then data (most replies: [5] status, non-zero = ok).
//
// No allocation: callers pass buffers. Pure functions, any thread.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dtb::sysex {

constexpr uint8_t kHeader[6] = {0xF0, 0x00, 0x20, 0x3C, 0x10, 0x00};
constexpr int kPing = 0x01, kVersion = 0x02, kRamRead = 0x17, kPathByHash = 0x23;
constexpr int kDigitakt2Id = 42;   // what the ping reply's device id is on a Digitakt II
constexpr int kMaxTracks = 16;

// 7-bit packing: each group of up to 7 bytes becomes one byte of their top bits (bit 6 = the
// first byte's) followed by the 7 low-bit bytes. Returns the packed length.
inline size_t encode(const uint8_t* src, size_t n, uint8_t* out)
{
    size_t o = 0;
    for (size_t j = 0; j < n; j += 7)
    {
        const size_t hi = o++;
        uint8_t acc = 0;
        for (size_t k = 0; k < 7; ++k)
        {
            acc = (uint8_t) (acc << 1);
            if (j + k < n)
            {
                if (src[j + k] & 0x80) acc |= 1;
                out[o++] = src[j + k] & 0x7F;
            }
        }
        out[hi] = acc;
    }
    return o;
}

inline size_t decode(const uint8_t* src, size_t n, uint8_t* out)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i += 8)
    {
        uint8_t shift = 0x40;
        for (size_t k = 0; k < 7 && i + k + 1 < n; ++k)
        {
            out[o++] = (uint8_t) ((src[i + k + 1] & 0x7F) | ((src[i] & shift) ? 0x80 : 0));
            shift >>= 1;
        }
    }
    return o;
}

// A request frame into out (at least 6 + (5 + nargs) * 8 / 7 + 2 bytes). Returns its length.
inline size_t frame(uint16_t seq, uint8_t opcode, const uint8_t* args, size_t nargs, uint8_t* out)
{
    uint8_t msg[64];
    if (nargs > sizeof msg - 5) return 0;
    msg[0] = (uint8_t) (seq >> 8);
    msg[1] = (uint8_t) seq;
    msg[2] = msg[3] = 0;
    msg[4] = opcode;
    if (nargs) std::memcpy(msg + 5, args, nargs);
    std::memcpy(out, kHeader, sizeof kHeader);
    size_t n = sizeof kHeader + encode(msg, 5 + nargs, out + sizeof kHeader);
    out[n++] = 0xF7;
    return n;
}

inline size_t ramRead(uint16_t seq, uint8_t* out)
{
    const uint8_t all[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    return frame(seq, kRamRead, all, 4, out);
}

inline void putU32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t) (v >> 24); p[1] = (uint8_t) (v >> 16); p[2] = (uint8_t) (v >> 8); p[3] = (uint8_t) v;
}
inline uint32_t u32(const uint8_t* p) { return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3]; }
inline uint16_t u16(const uint8_t* p) { return (uint16_t) (p[0] << 8 | p[1]); }

inline size_t pathByHash(uint16_t seq, uint32_t hash, uint32_t size, uint8_t* out)
{
    uint8_t args[8];
    putU32(args, hash);
    putU32(args + 4, size);
    return frame(seq, kPathByHash, args, 8, out);
}

struct Reply
{
    uint16_t seq = 0;
    uint8_t opcode = 0;    // without the 0x80 bit
    bool ok = false;       // status byte non-zero (meaningless for RAM read, which has none)
    const uint8_t* msg = nullptr;   // the decoded message (inside the caller's buffer)
    size_t len = 0;
};

// A raw SysEx (F0 ... F7) into a Reply, decoding into buf (at least raw length). False: not ours.
inline bool unframe(const uint8_t* raw, size_t n, uint8_t* buf, Reply& r)
{
    if (n < 12 || raw[n - 1] != 0xF7 || std::memcmp(raw, kHeader, sizeof kHeader) != 0) return false;
    const size_t len = decode(raw + sizeof kHeader, n - sizeof kHeader - 1, buf);
    if (len < 6) return false;
    r.seq = u16(buf + 2);
    r.opcode = buf[4] & 0x7F;
    r.ok = buf[5] != 0;
    r.msg = buf;
    r.len = len;
    return true;
}

// The ping reply's device id ([5]; 42 on a Digitakt II). -1: too short.
inline int pingDeviceId(const Reply& r) { return r.len > 5 ? r.msg[5] : -1; }

// The version reply's OS string (from [10], e.g. "1.17") into out. False: none.
inline bool parseVersion(const Reply& r, char* out, size_t cap)
{
    if (r.len <= 10 || cap == 0) return false;
    size_t n = 0;
    while (10 + n < r.len && r.msg[10 + n] && n + 1 < cap) { out[n] = (char) r.msg[10 + n]; ++n; }
    out[n] = 0;
    return n > 0;
}

struct TrackSample
{
    uint16_t slot = 0;     // 0: no sample
    uint32_t hash = 0, size = 0;
};

// The RAM read reply (no status byte; data from [5]): pool slots, then tracks. False: malformed.
inline bool parseRam(const Reply& r, TrackSample* tracks, int& trackCount)
{
    size_t pos = 5;
    if (pos + 4 > r.len) return false;
    const uint32_t slots = u32(r.msg + pos);
    pos += 4;
    if (slots > 4096 || pos + (size_t) slots * 11 + 4 > r.len) return false;
    pos += (size_t) slots * 11;
    const uint32_t n = u32(r.msg + pos);
    pos += 4;
    if (n > 64 || pos + (size_t) n * 10 > r.len) return false;
    trackCount = (int) (n < (uint32_t) kMaxTracks ? n : kMaxTracks);
    for (int i = 0; i < trackCount; ++i, pos += 10)
    {
        tracks[i].hash = u32(r.msg + pos);
        tracks[i].size = u32(r.msg + pos + 4);
        tracks[i].slot = u16(r.msg + pos + 8);
    }
    return true;
}

// The path reply: status, 8 bytes, then the full +Drive path as a C string. Copies the part after
// the last '/' (the sample's name) into name (cap bytes incl. NUL). False: no path.
inline bool parseSampleName(const Reply& r, char* name, size_t cap)
{
    if (!r.ok || r.len <= 14 || cap == 0) return false;
    const uint8_t* p = r.msg + 14;
    size_t n = 0;
    while (14 + n < r.len && p[n]) ++n;
    if (n == 0) return false;
    size_t start = n;
    while (start > 0 && p[start - 1] != '/') --start;
    size_t len = n - start;
    if (len >= cap) len = cap - 1;
    std::memcpy(name, p + start, len);
    name[len] = 0;
    return len > 0;
}

// Reassembles SysEx that arrives in pieces (ALSA splits long messages): bytes in, one
// complete F0..F7 message out at a time. Messages longer than the buffer are dropped whole.
template <size_t Cap>
struct Assembler
{
    uint8_t buf[Cap];
    size_t len = 0;
    bool on = false, over = false;

    // Feeds bytes; calls done(msg, len) for each complete message.
    template <class Fn>
    void feed(const uint8_t* bytes, size_t n, Fn done)
    {
        for (size_t i = 0; i < n; ++i)
        {
            const uint8_t b = bytes[i];
            if (b == 0xF0) { on = true; over = false; len = 0; }
            if (!on) continue;
            if (len < Cap) buf[len++] = b; else over = true;
            if (b == 0xF7)
            {
                on = false;
                if (!over) done(buf, len);
            }
        }
    }
};

} // namespace dtb::sysex
