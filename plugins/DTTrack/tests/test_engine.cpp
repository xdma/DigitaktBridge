// test_engine.cpp - the generated Overbridge engine (ow_engine.cpp) against a fake libusb.
//
// Version 3 (Tonverk) cannot be tried on a device here, so its framing, its clock reflection and its stop are checked
// with packets built by Overwitch's description of them. Version 2: one decoded transfer, as the same file changed.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "libusb.h"
#include "ow_engine.h"
#include "dn2_desc.h"
#include "tv_desc.h"

namespace {

int g_failures = 0;
void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// ---- the fake device ----

struct Fake
{
    int address = 1;
    std::function<void(libusb_transfer*, int)> fillIn;   // (transfer, its number)
    std::function<bool()> unplugged = [] { return false; };
    bool neverCancels = false;

    std::mutex m;
    std::vector<libusb_transfer*> queue;
    std::set<libusb_transfer*> cancelled;
    std::vector<int> outFrames;      // version 3: frames in each OUT transfer
    std::vector<int> outCounterErrors;
    uint16_t counter = 0;
    int ins = 0;
    std::atomic<int> freedQueued{0};
    std::atomic<bool> closed{false};
    std::atomic<int> claimed{0}, configured{0}, detached{0};
    int configuration = 1;
};
std::vector<Fake*> g_fakes;
Fake* g_opening = nullptr;   // the fake that the next libusb_init belongs to
std::mutex g_ownerMutex;
std::vector<std::pair<libusb_transfer*, Fake*>> g_owners;
thread_local Fake* t_fake = nullptr;

Fake* of(const void* p) { return (Fake*) p; }

void handle(Fake* f)
{
    std::this_thread::sleep_for(std::chrono::microseconds(200));
    std::vector<libusb_transfer*> done;
    {
        std::lock_guard<std::mutex> lock(f->m);
        const bool gone = f->unplugged();
        for (auto it = f->queue.begin(); it != f->queue.end();)
        {
            if (f->cancelled.count(*it))
            {
                if (f->neverCancels) { ++it; continue; }
                (*it)->status = LIBUSB_TRANSFER_CANCELLED;
            }
            else if (gone) (*it)->status = LIBUSB_TRANSFER_NO_DEVICE;
            else { ++it; continue; }
            f->cancelled.erase(*it);
            done.push_back(*it);
            it = f->queue.erase(it);
        }
        // Otherwise the oldest transfer of each direction completes.
        if (done.empty())
            for (int in = 1; in >= 0; --in)
                for (auto it = f->queue.begin(); it != f->queue.end(); ++it)
                    if (((*it)->endpoint >> 7) == in && !f->cancelled.count(*it))
                    {
                        (*it)->status = LIBUSB_TRANSFER_COMPLETED;
                        done.push_back(*it);
                        f->queue.erase(it);
                        break;
                    }
    }
    for (libusb_transfer* t : done)
    {
        if (t->status == LIBUSB_TRANSFER_COMPLETED)
        {
            if (t->endpoint & 0x80) f->fillIn(t, f->ins++);
            else if (!t->num_iso_packets) t->actual_length = t->length;
            else
            {
                int frames = 0;
                for (int p = 0; p < t->num_iso_packets; ++p)
                {
                    const uint8_t* b = t->buffer + p * 396;
                    frames += b[0];
                    f->counter = (uint16_t) (f->counter + b[0]);
                    if (b[1] != 0xff || (b[2] | b[3] << 8) != f->counter) f->outCounterErrors.push_back(p);
                }
                f->outFrames.push_back(frames);
            }
        }
        t->callback(t);
    }
}

} // namespace

extern "C" {
int libusb_init(libusb_context** c) { *c = (libusb_context*) g_opening; return 0; }
void libusb_exit(libusb_context*) {}
ssize_t libusb_get_device_list(libusb_context*, libusb_device*** l)
{
    *l = (libusb_device**) calloc(g_fakes.size() + 1, sizeof(void*));
    for (size_t i = 0; i < g_fakes.size(); ++i) (*l)[i] = (libusb_device*) g_fakes[i];
    return (ssize_t) g_fakes.size();
}
void libusb_free_device_list(libusb_device** l, int) { free(l); }
int libusb_get_device_descriptor(libusb_device*, libusb_device_descriptor* d) { memset(d, 0, sizeof *d); return 0; }
uint8_t libusb_get_bus_number(libusb_device*) { return 1; }
uint8_t libusb_get_device_address(libusb_device* d) { return (uint8_t) of(d)->address; }
int libusb_open(libusb_device* d, libusb_device_handle** h) { *h = (libusb_device_handle*) d; return 0; }
void libusb_close(libusb_device_handle* h) { of(h)->closed = true; }
libusb_device* libusb_ref_device(libusb_device* d) { return d; }
void libusb_unref_device(libusb_device*) {}
int libusb_get_configuration(libusb_device_handle* h, int* c) { *c = of(h)->configuration; return 0; }
int libusb_set_configuration(libusb_device_handle* h, int) { ++of(h)->configured; return 0; }
int libusb_kernel_driver_active(libusb_device_handle*, int) { return 0; }
int libusb_detach_kernel_driver(libusb_device_handle* h, int) { ++of(h)->detached; return LIBUSB_ERROR_NOT_FOUND; }
int libusb_attach_kernel_driver(libusb_device_handle*, int) { return 0; }
int libusb_claim_interface(libusb_device_handle* h, int i) { of(h)->claimed |= 1 << i; return 0; }
int libusb_release_interface(libusb_device_handle*, int) { return 0; }
int libusb_set_interface_alt_setting(libusb_device_handle*, int, int) { return 0; }
int libusb_clear_halt(libusb_device_handle*, unsigned char) { return 0; }
int libusb_get_max_alt_packet_size(libusb_device*, int, int, unsigned char) { return 0; }
int libusb_get_active_config_descriptor(libusb_device*, libusb_config_descriptor**) { return LIBUSB_ERROR_NOT_FOUND; }
void libusb_free_config_descriptor(libusb_config_descriptor*) {}
int libusb_control_transfer(libusb_device_handle*, uint8_t, uint8_t, uint16_t, uint16_t, unsigned char* d, uint16_t n, unsigned int)
{
    memset(d, 0, n);
    strncpy((char*) d, "fake", n);
    return n;
}
const char* libusb_error_name(int) { return "fake error"; }
const char* libusb_strerror(int) { return "fake error"; }

libusb_transfer* libusb_alloc_transfer(int iso)
{
    return (libusb_transfer*) calloc(1, sizeof(libusb_transfer) + (size_t) iso * sizeof(libusb_iso_packet_descriptor));
}
void libusb_free_transfer(libusb_transfer* t)
{
    if (!t) return;
    if (Fake* f = of(t->dev_handle))
    {
        std::lock_guard<std::mutex> lock(f->m);
        for (size_t i = 0; i < f->queue.size(); ++i)
            if (f->queue[i] == t)
            {
                if (!f->closed) ++f->freedQueued;
                f->queue.erase(f->queue.begin() + (long) i);
                break;
            }
    }
    free(t);
}
int libusb_submit_transfer(libusb_transfer* t)
{
    Fake* f = of(t->dev_handle);
    std::lock_guard<std::mutex> lock(f->m);
    if (f->unplugged()) return LIBUSB_ERROR_NO_DEVICE;
    f->queue.push_back(t);
    return 0;
}
int libusb_cancel_transfer(libusb_transfer* t)
{
    Fake* f = of(t->dev_handle);
    std::lock_guard<std::mutex> lock(f->m);
    for (libusb_transfer* q : f->queue)
        if (q == t) { f->cancelled.insert(t); return 0; }
    return LIBUSB_ERROR_NOT_FOUND;
}
int libusb_handle_events_completed(libusb_context* c, int*) { handle(of(c)); return 0; }
int libusb_handle_events_timeout_completed(libusb_context* c, timeval*, int*) { handle(of(c)); return 0; }
}

// ---- what the engine takes from the rest of Overwitch (bridge.cpp) ----

int debug_level = 0;
void ow_set_thread_rt_priority(pthread_t, int) {}
size_t ow_get_frame_size_from_desc_tracks(unsigned int tracks, const struct ow_device_track* track)
{
    size_t s = 0;
    for (unsigned int i = 0; i < tracks; i++) s += track[i].size;
    return s;
}
int src_simple(SRC_DATA*, int, int) { return 1; }
const char* src_strerror(int) { return ""; }
int pthread_setname_np(pthread_t, const char*) { return 0; }

namespace {

// ---- a running engine and what it delivered ----

struct Run
{
    Fake fake;
    ow_engine* engine = nullptr;
    ow_context ctx{};
    std::mutex m;
    std::vector<float> got;
    std::vector<size_t> writes;
    ow_err_t err = OW_OK;

    static size_t space(void*) { return (size_t) 1 << 30; }
    static size_t none(void*) { return 0; }
    static size_t write(void* self, const char* buf, size_t size)
    {
        Run& r = *(Run*) self;
        std::lock_guard<std::mutex> lock(r.m);
        r.writes.push_back(size);
        r.got.insert(r.got.end(), (const float*) buf, (const float*) (buf + size));
        return size;
    }
    size_t delivered()
    {
        std::lock_guard<std::mutex> lock(m);
        return writes.size();
    }
    bool open(const ow_device_desc& desc, int address, int blocks = 24)
    {
        fake.address = address;
        g_fakes.push_back(&fake);
        g_opening = &fake;
        ow_device* dev = (ow_device*) calloc(1, sizeof(ow_device));
        dev->desc = desc;
        dev->vid = 0x1935;
        dev->pid = desc.pid;
        dev->bus = 1;
        dev->address = (uint8_t) address;
        err = ow_engine_init_from_device(&engine, dev, (unsigned) blocks, OW_DEFAULT_XFR_TIMEOUT);
        if (err) { free(dev); engine = nullptr; return false; }
        ctx.write_space = space;
        ctx.read_space = none;
        ctx.write = write;
        ctx.o2h_audio = this;
        ctx.options = OW_ENGINE_OPTION_O2H_AUDIO;
        ctx.set_rt_priority = ow_set_thread_rt_priority;
        return ow_engine_start(engine, &ctx) == OW_OK;
    }
    bool waitWrites(size_t n)
    {
        for (int i = 0; i < 5000 && delivered() < n; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return delivered() >= n;
    }
    void close()
    {
        if (!engine) return;
        ow_engine_stop(engine);
        ow_engine_wait(engine);
        ow_engine_destroy(engine);
        engine = nullptr;
    }
    ~Run()
    {
        close();
        for (size_t i = 0; i < g_fakes.size(); ++i)
            if (g_fakes[i] == &fake) g_fakes.erase(g_fakes.begin() + (long) i--);
    }
};

// A Tonverk transfer: `frames` spread over its 24 packets; channel c of every frame is (c + 1) / 64, frame-stamped in channel 0.
constexpr int kPacket = 1012;
struct Tonverk
{
    bool counter = true;    // OS 1.5.0 and newer: a running counter in the header's upper half
    int frames = 144;
    int badPacket = -1;     // this packet of every transfer arrives broken
    uint16_t clock = 1000;
    int stamp = 0;

    void operator()(libusb_transfer* t, int)
    {
        int left = frames;
        for (int p = 0; p < t->num_iso_packets; ++p)
        {
            const int n = (left + t->num_iso_packets - p - 1) / (t->num_iso_packets - p);
            left -= n;
            uint8_t* b = t->buffer + p * kPacket;
            clock = (uint16_t) (clock + n);
            b[0] = (uint8_t) n;
            b[1] = 0;
            b[2] = counter ? (uint8_t) clock : 0;
            b[3] = counter ? (uint8_t) (clock >> 8) : 0;
            for (int f = 0; f < n; ++f)
                for (int c = 0; c < 36; ++c)
                {
                    const int32_t v = c == 0 ? (stamp % 1000) * 1000000 : (c + 1) * (1 << 25);
                    memcpy(b + 4 + (f * 36 + c) * 4, &v, 4);
                    if (c == 35) ++stamp;
                }
            t->iso_packet_desc[p].status = p == badPacket ? LIBUSB_TRANSFER_ERROR : LIBUSB_TRANSFER_COMPLETED;
            t->iso_packet_desc[p].actual_length = (unsigned) (4 + n * 36 * 4);
        }
    }
};

bool near(float a, double b) { return a > b - 1e-4 && a < b + 1e-4; }

void testTonverk(bool counter)
{
    const std::string name = counter ? "tonverk (OS 1.5 header): " : "tonverk (OS 1.4 header): ";
    Run r;
    Tonverk tv;
    tv.counter = counter;
    r.fake.fillIn = std::ref(tv);
    check(r.open(TV_DESC, 5), (name + "starts").c_str());
    check(r.waitWrites(50), (name + "audio arrives").c_str());
    r.close();
    bool levels = !r.got.empty(), steady = true;
    const size_t frames = r.got.size() / 36;
    for (size_t f = 0; f < frames; ++f)
    {
        for (int c = 1; c < 36; ++c) levels &= near(r.got[f * 36 + c], (c + 1) / 64.0);
        if (f) steady &= near(r.got[f * 36], ((std::lround(r.got[f * 36 - 36] * 2147.483647) + 1) % 1000) / 2147.483647);
    }
    check(levels, (name + "36 channels at their places and levels").c_str());
    check(steady, (name + "no frame lost or repeated").c_str());
    check(r.fake.claimed == (1 << 3 | 1 << 4), (name + "claims interfaces 3 and 4 only").c_str());
    check(r.fake.configured == 0, (name + "an active configuration is not set again (the MIDI driver stays)").c_str());
    check(r.fake.outCounterErrors.empty() && !r.fake.outFrames.empty(), (name + "well-formed packets go back").c_str());
    check(r.fake.freedQueued == 0 && r.fake.queue.empty(), (name + "stop: nothing freed while in flight").c_str());
}

bool follows(const std::vector<int>& out, int frames)
{
    if (out.size() < 30) return false;
    for (size_t i = out.size() - 15; i < out.size(); ++i)
        if (out[i] != frames) return false;
    return true;
}

} // namespace

int main()
{
    testTonverk(true);
    testTonverk(false);

    {
        Run r;
        Tonverk tv;
        tv.badPacket = 7;
        r.fake.fillIn = [&](libusb_transfer* t, int n) { tv.badPacket = n < 10 ? -1 : 7; tv(t, n); };
        r.open(TV_DESC, 5);
        check(r.waitWrites(40), "a broken packet: the stream goes on");
        r.close();
        check(r.writes.back() == 138 * 36 * sizeof(float), "a broken packet: its 6 frames are left out");
    }
    {
        Run a, b;
        Tonverk slow, fast;
        slow.frames = 143;
        fast.frames = 145;
        a.fake.fillIn = std::ref(slow);
        b.fake.fillIn = std::ref(fast);
        check(a.open(TV_DESC, 5) && b.open(TV_DESC, 6), "two Tonverks start");
        a.waitWrites(80);
        b.waitWrites(80);
        a.close();
        b.close();
        check(follows(a.fake.outFrames, 143) && follows(b.fake.outFrames, 145), "two Tonverks: each gets its own clock back");
    }
    {
        Run r;
        Tonverk tv;
        std::atomic<bool> gone{false};
        r.fake.fillIn = std::ref(tv);
        r.fake.unplugged = [&] { return gone.load(); };
        r.open(TV_DESC, 5);
        r.waitWrites(20);
        gone = true;
        for (int i = 0; i < 2000 && ow_engine_get_status(r.engine) > OW_ENGINE_STATUS_STOP; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        check(ow_engine_get_status(r.engine) == OW_ENGINE_STATUS_ERROR, "unplugged: the engine reports an error");
        r.close();
        check(r.fake.freedQueued == 0, "unplugged: nothing freed while in flight");
    }
    {
        Run r;
        Tonverk tv;
        r.fake.fillIn = std::ref(tv);
        r.fake.neverCancels = true;
        r.open(TV_DESC, 5);
        r.waitWrites(20);
        r.close();
        check(r.fake.freedQueued == 0, "transfers that do not cancel: freed only after the device is closed");
    }
    {
        Run r;
        r.fake.fillIn = [](libusb_transfer* t, int) {
            for (int p = 0; p < t->num_iso_packets; ++p) t->iso_packet_desc[p].actual_length = 0;
        };
        r.open(TV_DESC, 5);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        check(r.delivered() == 0 && ow_engine_get_status(r.engine) == OW_ENGINE_STATUS_RUN, "empty packets: no audio, and no error from the engine (bridge.cpp gives up)");
        r.close();
    }
    {
        // Version 2.1 (Digitone II): big-endian samples, 4 bytes for the first 14 channels and 3 for the rest.
        Run r;
        r.fake.fillIn = [](libusb_transfer* t, int) {
            uint8_t* s = t->buffer;
            for (int b = 0; b < 24; ++b)
            {
                s += 32;
                for (int f = 0; f < 7; ++f)
                    for (unsigned c = 0; c < DN2_DESC.outputs; ++c)
                    {
                        const int32_t v = (int32_t) (c + 1) * (1 << 17) * (c % 2 ? -1 : 1);   // 24 bits
                        const int size = DN2_DESC.output_tracks[c].size;
                        if (size == 4) *s++ = 0;
                        *s++ = (uint8_t) (v >> 16);
                        *s++ = (uint8_t) (v >> 8);
                        *s++ = (uint8_t) v;
                    }
            }
            t->actual_length = (int) (s - t->buffer);
        };
        check(r.open(DN2_DESC, 7) && r.waitWrites(10), "digitone II: audio arrives");
        r.close();
        bool levels = !r.got.empty() && r.writes[0] == 168 * 42 * sizeof(float);
        for (size_t i = 0; i < r.got.size() && levels; ++i)
        {
            const int c = (int) (i % 42);
            levels &= near(r.got[i], (c + 1) / 64.0 * (c % 2 ? -1 : 1));
        }
        check(levels, "digitone II: 42 channels at their places and levels");
    }

    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
