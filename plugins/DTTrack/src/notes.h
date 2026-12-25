// notes.h - turns the MPC track's MIDI into notes for the Digitakt track DT Track plays.
//
// Notes (pads, keyboard, the MPC sequencer) go to the Digitakt on the track's own channel,
// shifted by Transpose (note 60 plays the sample at its own pitch). Only notes: CCs, pitch
// bend and aftertouch from the MPC track are ignored, so nothing can loop back.
// Every note sent is remembered, and all of them get a note-off when the target changes
// (Source, so the channel; Transpose), when the transport stops, on All Notes Off from the
// MPC, and when the instance goes away: no stuck notes on the Digitakt.
// On a Rytm every note is the track's one trigger note (device.h, triggerNote()): Transpose does nothing, and
// the note-off goes out when the last pad held is released.
//
// Audio thread only. Sink: bool on(ch, note, vel), bool off(ch, note).
#pragma once

#include <cstdint>

namespace dtb {

class NoteRouter
{
public:
    // Before the block's events: where notes go now (channel 0..15, or -1: nowhere) and
    // whether the transport plays. trigger: the only note to send, or -1. Changes release what is held.
    template <class Sink>
    void update(int channel, int transpose, bool playing, Sink& sink, int trigger = -1)
    {
        if (channel != channel_ || transpose != transpose_ || trigger != trigger_ || (playing_ && !playing)) allOff(sink);
        channel_ = channel;
        transpose_ = transpose;
        trigger_ = trigger;
        playing_ = playing;
    }

    // One MIDI event from the MPC track (status, data1, data2).
    template <class Sink>
    void event(uint8_t status, uint8_t d1, uint8_t d2, Sink& sink)
    {
        const uint8_t kind = status & 0xF0;
        if (kind == 0xB0 && (d1 == 123 || d1 == 120)) { allOff(sink); return; }   // All Notes / Sound Off
        if (channel_ < 0 || (kind != 0x90 && kind != 0x80)) return;
        const int n = trigger_ >= 0 ? trigger_ : d1 + transpose_;
        if (n < 0 || n > 127) return;
        if (kind == 0x90 && d2 > 0)
        {
            if (sink.on(channel_, n, d2) && held_[n] < 255) ++held_[n];
        }
        else if (held_[n] > 0)
        {
            --held_[n];
            if (trigger_ < 0 || held_[n] == 0) sink.off(channel_, n);
        }
    }

    // Note-offs for everything still held on the current channel.
    template <class Sink>
    void allOff(Sink& sink)
    {
        for (int n = 0; n < 128; ++n)
            if (held_[n])
            {
                if (channel_ >= 0) sink.off(channel_, n);
                held_[n] = 0;
            }
    }

    int heldCount() const
    {
        int c = 0;
        for (uint8_t h : held_) c += h ? 1 : 0;
        return c;
    }

private:
    int channel_ = -1;
    int transpose_ = 0;
    int trigger_ = -1;
    bool playing_ = false;
    uint8_t held_[128] = {};
};

} // namespace dtb
