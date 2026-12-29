// alsa_dl.h - the ALSA sequencer, dlopen()ed (the SDK's toolchains have no ALSA headers, and
// the Mac / host simulator has no libasound: there loadAlsa() returns ok = false).
//
// Taken from Third Planet's link_alsa.h (same author), relicensed GPL-3.0-or-later here.
// The MPC's MIDI plumbing is the ALSA sequencer, and a plugin's own client can connect straight
// to a kernel client such as the Digitakt II's USB MIDI port
// (~/develop/akai-plugins/docs/harmony-link-device-facts.md).
//
// Not for the audio thread: loading reads files and allocates.
#pragma once

#include <cstddef>
#include <cstdint>

namespace dtb::alsa {

// snd_seq_event_t, 28 bytes on 32-bit and 64-bit ARM alike.
struct SeqAddr { unsigned char client, port; };
struct SeqExt
{
    unsigned int len;
    void* ptr;
} __attribute__((packed));
struct SeqEvent
{
    unsigned char type, flags, tag, queue;
    unsigned int time[2];
    SeqAddr source, dest;
    union
    {
        SeqExt ext;
        unsigned char raw8[12];
        unsigned int raw32[3];
    } data;
};
static_assert(sizeof(SeqExt) == 4 + sizeof(void*) && sizeof(SeqExt) <= 12, "snd_seq_ev_ext_t layout");
static_assert(sizeof(SeqEvent) == 28, "snd_seq_event_t layout");
static_assert(offsetof(SeqEvent, source) == 12 && offsetof(SeqEvent, data) == 16, "snd_seq_event_t layout");

enum : int
{
    kSeqOpenDuplex = 3,
    kSeqCapRead = 1 << 0, kSeqCapWrite = 1 << 1, kSeqCapSubsRead = 1 << 5, kSeqCapSubsWrite = 1 << 6,
    kSeqTypeMidiGeneric = 1 << 1, kSeqTypeApplication = 1 << 20,
    // Event types (alsa/seq_event.h). Note: data.raw8 = {channel, note, velocity}.
    // Controller: raw8[0] = channel, raw32[1] = param, raw32[2] = value (signed).
    kSeqEvNoteOn = 6, kSeqEvNoteOff = 7, kSeqEvController = 10, kSeqEvControl14 = 11,
    kSeqEvSysex = 130,
    kSeqLengthVariable = 1 << 2, kSeqLengthMask = 3 << 2,
    kSeqQueueDirect = 253, kSeqAddrSubscribers = 254, kSeqAddrUnknown = 253,
    kSeqEAgain = 11,   // Linux's EAGAIN: -11 is "not now", not an error
};

// The libasound subset, as plain function pointers so tests can stand in for it.
struct SeqApi
{
    bool ok = false;   // false: no libasound here; nothing below may be called
    int (*open)(void**, const char*, int, int) = nullptr;
    int (*close)(void*) = nullptr;
    int (*setName)(void*, const char*) = nullptr;
    int (*createPort)(void*, const char*, unsigned, unsigned) = nullptr;
    int (*outputDirect)(void*, void* ev) = nullptr;
    int (*connectTo)(void*, int, int, int) = nullptr;
    int (*connectFrom)(void*, int, int, int) = nullptr;
    int (*nonblock)(void*, int) = nullptr;
    int (*input)(void*, void** ev) = nullptr;
    // The first client whose name contains `part` (from /proc/asound/seq/clients); -1: none.
    int (*findClient)(const char* part) = nullptr;
    // The client of the sound card at this USB address (clientForUsb); -1: none.
    int (*clientOnUsb)(int bus, int address) = nullptr;
};

// The kernel's sequencer client of the USB sound card at bus/address: <procRoot>/cardN/usbbus says "bus/address",
// and card N's first MIDI device is client 16 + 4 N. -1: no such card, or no client (yet).
int clientForUsb(const char* procRoot, int bus, int address);

// dlopen("libasound.so.2"), once per process. ok = false if it or a function is missing.
SeqApi loadAlsa();

// Event builders (direct, to the port's subscribers).
inline void initEvent(SeqEvent& ev, int port, unsigned char type)
{
    unsigned char* p = reinterpret_cast<unsigned char*>(&ev);
    for (size_t i = 0; i < sizeof ev; ++i) p[i] = 0;
    ev.type = type;
    ev.queue = kSeqQueueDirect;
    ev.source.port = (unsigned char) port;
    ev.dest.client = kSeqAddrSubscribers;
    ev.dest.port = kSeqAddrUnknown;
}
inline void noteEvent(SeqEvent& ev, int port, bool on, int channel, int note, int velocity)
{
    initEvent(ev, port, on ? kSeqEvNoteOn : kSeqEvNoteOff);
    ev.data.raw8[0] = (unsigned char) channel;
    ev.data.raw8[1] = (unsigned char) note;
    ev.data.raw8[2] = (unsigned char) velocity;
}
inline void ccEvent(SeqEvent& ev, int port, int channel, int cc, int value)
{
    initEvent(ev, port, kSeqEvController);
    ev.data.raw8[0] = (unsigned char) channel;
    ev.data.raw32[1] = (unsigned int) cc;
    ev.data.raw32[2] = (unsigned int) value;
}
inline void sysexEvent(SeqEvent& ev, int port, const uint8_t* msg, unsigned len)
{
    initEvent(ev, port, kSeqEvSysex);
    ev.flags = kSeqLengthVariable;
    ev.data.ext.len = len;
    ev.data.ext.ptr = const_cast<uint8_t*>(msg);
}

} // namespace dtb::alsa
