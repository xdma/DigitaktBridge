// mpc_link.cpp - see mpc_link.h. Licence: GPL-3.0-or-later.
#include "mpc_link.h"

#include "alsa_dl.h"
#include "bridge.h"
#include "companion.h"
#include "device.h"
#include "elektron_sysex.h"
#include "source_set.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

#if defined(__APPLE__) || defined(__linux__)
#include <pthread.h>
#endif

#ifndef DTTRACK_VERSION
#define DTTRACK_VERSION "1.5.0-beta.1"
#endif

namespace dtb::mpclink {

std::atomic<bool> g_pool{false};

namespace {
std::atomic<uint64_t> g_buildRequest{0};   // bit 63: asked; bits 40-47: the place + 1; 32-39: the device; low bits: the sources
}

void requestBuild(uint32_t sources, Device device, int unit)
{
    g_buildRequest.store((1ull << 63) | ((uint64_t) (unit + 1) << 40) | ((uint64_t) device << 32) | sources, std::memory_order_release);
}

// ---- codec ----

std::string escape(const std::string& field)
{
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(field.size());
    for (unsigned char c : field)
    {
        if (c >= 0x20 && c <= 0x7E && c != '%' && c != '|') out.push_back((char) c);
        else { out.push_back('%'); out.push_back(hex[c >> 4]); out.push_back(hex[c & 15]); }
    }
    return out;
}

static int hexValue(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

std::string unescape(const std::string& text)
{
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] == '%' && i + 2 < text.size() + 0 && hexValue(text[i + 1]) >= 0 && hexValue(text[i + 2]) >= 0)
        {
            out.push_back((char) (hexValue(text[i + 1]) * 16 + hexValue(text[i + 2])));
            i += 2;
        }
        else out.push_back(text[i]);
    }
    return out;
}

std::string join(const std::vector<std::string>& fields)
{
    std::string out;
    for (size_t i = 0; i < fields.size(); ++i)
    {
        if (i) out.push_back('|');
        out += escape(fields[i]);
    }
    return out;
}

std::vector<std::string> split(const std::string& text)
{
    std::vector<std::string> out;
    size_t at = 0;
    for (;;)
    {
        const size_t bar = text.find('|', at);
        out.push_back(unescape(text.substr(at, bar == std::string::npos ? std::string::npos : bar - at)));
        if (bar == std::string::npos) return out;
        at = bar + 1;
    }
}

std::vector<std::string> frames(char kind, const std::string& text, size_t maxText)
{
    std::vector<std::string> out;
    size_t at = 0;
    do
    {
        const size_t n = std::min(maxText, text.size() - at);
        const bool more = at + n < text.size();
        std::string f;
        f.push_back((char) 0xF0); f.push_back(0x7D); f.push_back(0x44); f.push_back(0x54);
        f.push_back(kind);
        f.push_back(more ? '1' : '0');
        for (size_t i = 0; i < n; ++i) f.push_back((char) (text[at + i] & 0x7F));
        f.push_back((char) 0xF7);
        out.push_back(f);
        at += n;
    } while (at < text.size());
    return out;
}

bool Reassembler::feed(const uint8_t* m, size_t n, char& kind, std::string& text)
{
    if (n < 7 || m[0] != 0xF0 || m[1] != 0x7D || m[2] != 0x44 || m[3] != 0x54 || m[n - 1] != 0xF7) return false;
    const char k = (char) m[4];
    const bool more = m[5] == '1';
    if (k != pendingKind_) pending_.clear();
    pendingKind_ = k;
    pending_.append((const char*) m + 6, n - 7);
    if (more) return false;
    kind = k;
    text.swap(pending_);
    pending_.clear();
    pendingKind_ = 0;
    return true;
}

std::string trackName(int source, Device device, const std::string& tag)
{
    const std::string prefix = (tag.empty() ? trackPrefix(device) : tag) + " ";
    if (device == kRytm2 && source >= 1 && source <= 8) return prefix + ar2::kPadNames[source - 1];
    if (const char* name = device == kTonverk ? tv::pairName(source) : nullptr) return prefix + name;
    if (source >= 1 && source <= 16) return prefix + std::to_string(source);
    static const char* names[] = {"Main", "Delay", "Reverb", "Chorus", "Input"};
    if (source == 0) return prefix + names[0];
    if (source >= 17 && source <= 20) return prefix + names[source - 16];
    return prefix + "?";
}

uint32_t trackColour(int source)
{
    // DT Track's page accents (tools/dt_art.py): tracks in two warm groups, the rest in the cool ones.
    if (source >= 1 && source <= 8) return 0xFFE0703Fu;
    if (source >= 9 && source <= 16) return 0xFFF2C230u;
    if (source == 0) return 0xFFD8452Eu;
    return 0xFF3F9A9Fu;
}

std::vector<std::string> Announcer::step(const UnitList& units, const bool (&streaming)[kMaxUnits])
{
    std::vector<std::string> lines;
    for (int u = 0; u < kMaxUnits; ++u)
    {
        const Ident now = streaming[u] ? units.ident[u] : 0;
        if (playing_[u] && now != playing_[u])
        {
            bool others = false;
            for (int v = 0; v < kMaxUnits; ++v) others = others || (v != u && playing_[v]);
            lines.push_back((others ? name_[u] + ": " : "") + "USB connection lost");
        }
        const bool came = now && now != playing_[u];
        playing_[u] = now;
        if (now) name_[u] = unitName(units, u);   // (its letter changes when a second one of its model comes)
        if (came) lines.push_back("Connected: " + name_[u]);
    }
    return lines;
}

// ---- protocol ----

void Link::sendMessage(char kind, const std::vector<std::string>& fields)
{
    for (const std::string& f : frames(kind, join(fields))) send_(f);
}

void Link::opened(const std::string& version, const std::string& device)
{
    std::lock_guard<std::mutex> lock(mutex_);
    version_ = version;
    device_ = device;
    sendMessage('H', {std::to_string(kProtocol), version, device});
}

void Link::received(char kind, const std::string& text, double now)
{
    std::lock_guard<std::mutex> lock(mutex_);
    const std::vector<std::string> f = split(text);
    switch (kind)
    {
        case 'h':   // the script loaded (or answers): tell it who we are; it never answers an H
            scriptPresent_.store(true, std::memory_order_release);
            sendMessage('H', {std::to_string(kProtocol), version_, device_});
            break;
        case 'N':
            if (building_.load() && waitingTemplate_)
            {
                waitingTemplate_ = false;
                nextTrack(now);
            }
            break;
        case 'F':
            if (building_.load()) finish(kFailed, f.empty() ? "" : f[0], now);
            break;
        default:
            break;
    }
}

void Link::tick(double now)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!building_.load()) return;
    if (current_ != kNoSource && applied_.load(std::memory_order_acquire) == current_)
    {
        applied_.store(kNoSource, std::memory_order_release);
        Progress p = progress_;
        ++p.made;
        store(p);
        current_ = kNoSource;
        nextTrack(now);
        return;
    }
    if (now < deadline_) return;
    if (waitingTemplate_)
    {
        // No answer to B: the script was switched off (or removed) since it said hello. Say so, and
        // until it says hello again, CREATE says so at once.
        scriptPresent_.store(false, std::memory_order_release);
        finish(kNoScript, "the script did not answer", now);
    }
    else
        finish(kFailed, "no new DT Track appeared", now);
}

bool Link::startBuild(const std::vector<int>& sources, Device device, double now, const std::string& prefix)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (building_.load() || sources.empty()) return false;
    if (!scriptPresent())
    {
        Progress p = progress_;
        p.result = kNoScript;
        p.resultAt = now;
        store(p);
        return false;
    }
    building_.store(true, std::memory_order_release);
    floor_.store(serial_.load(std::memory_order_acquire), std::memory_order_release);
    queue_.assign(sources.begin(), sources.end());
    buildDevice_ = device;
    buildPrefix_ = prefix;
    current_ = kNoSource;
    applied_.store(kNoSource);
    next_.store(kNoSource);
    Progress p;
    p.total = (int) sources.size();
    p.running = true;
    store(p);
    waitingTemplate_ = true;
    deadline_ = now + 8.0;
    sendMessage('B', {std::to_string(sources.size()), companion::templatePath()});
    return true;
}

void Link::nextTrack(double now)
{
    if (queue_.empty()) { finish(kDone, "", now); return; }
    current_ = queue_.front();
    queue_.pop_front();
    applied_.store(kNoSource, std::memory_order_release);
    next_.store(current_, std::memory_order_release);
    deadline_ = now + 8.0;
    char colour[16];
    std::snprintf(colour, sizeof colour, "%u", (unsigned) trackColour(current_));
    sendMessage('T', {trackName(current_, buildDevice_, buildPrefix_), colour});
}

void Link::finish(int result, const std::string& error, double now)
{
    building_.store(false, std::memory_order_release);
    next_.store(kNoSource, std::memory_order_release);
    queue_.clear();
    current_ = kNoSource;
    Progress p = progress_;
    p.running = false;
    p.result = (Result) result;
    p.resultAt = now;
    store(p);
    sendMessage('D', {std::to_string(p.made), error});
}

bool Link::claim(int source, uint32_t instanceSerial)
{
    if (source == kNoSource || instanceSerial <= floor_.load(std::memory_order_acquire)) return false;
    int expected = source;
    return next_.compare_exchange_strong(expected, kNoSource, std::memory_order_acq_rel);
}

void Link::unclaim(int source)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (building_.load() && current_ == source) next_.store(source, std::memory_order_release);
}

void Link::store(const Progress& p)
{
    progress_ = p;
    resultAt_.store(p.resultAt, std::memory_order_relaxed);
    progressWord_.store((p.running ? 1u : 0u) | ((uint32_t) p.result << 1) | ((uint32_t) (p.made & 255) << 4)
                            | ((uint32_t) (p.total & 255) << 12),
                        std::memory_order_release);
}

Link::Progress Link::progress() const
{
    const uint32_t w = progressWord_.load(std::memory_order_acquire);
    Progress p;
    p.running = (w & 1u) != 0;
    p.result = (Result) ((w >> 1) & 7u);
    p.made = (int) ((w >> 4) & 255u);
    p.total = (int) ((w >> 12) & 255u);
    p.resultAt = resultAt_.load(std::memory_order_relaxed);
    return p;
}

void Link::noScriptPressed(double now)
{
    std::lock_guard<std::mutex> lock(mutex_);
    Progress p = progress_;
    p.result = kNoScript;
    p.resultAt = now;
    store(p);
}

void Link::addTakes(const std::vector<std::pair<std::string, std::string>>& pathsAndNames)
{
    if (pathsAndNames.empty() || !scriptPresent()) return;
    std::vector<std::string> f;
    for (const auto& [path, name] : pathsAndNames) { f.push_back(path); f.push_back(name); }
    std::lock_guard<std::mutex> lock(mutex_);
    sendMessage('A', f);
}

void Link::message(const std::string& primary, const std::string& secondary)
{
    if (!scriptPresent()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    sendMessage('M', {primary, secondary});
}

// ---- the process-wide link ----

namespace {

double nowSec() { return nowSeconds(); }   // (bridge.h: the clock the instances read too)

void nameThread()
{
#if defined(__APPLE__)
    pthread_setname_np("DTTrack link");
#elif defined(__linux__)
    pthread_setname_np(pthread_self(), "DTTrack link");
#endif
}

std::mutex g_outMutex;
std::deque<std::string> g_out;   // frames for the link thread to send (it alone touches ALSA)

void enqueue(const std::string& frame)
{
    std::lock_guard<std::mutex> lock(g_outMutex);
    if (g_out.size() < 4096) g_out.push_back(frame);
}

Link g_link(enqueue);
std::mutex g_lifeMutex;
int g_members = 0;
std::atomic<bool> g_quit{false};
std::thread g_thread;

// Every device there, for the hello: "Digitakt II, Rytm MKII".
std::string deviceNames()
{
    const UnitList list = units();
    std::string all;
    for (int u = 0; u < kMaxUnits; ++u)
        if (list.ident[u]) all += (all.empty() ? "" : ", ") + unitName(list, u);
    return all;
}

void run()
{
    nameThread();
    companion::install();

    alsa::SeqApi api = alsa::loadAlsa();
    void* h = nullptr;
    int port = -1;
    if (api.ok && api.open(&h, "default", alsa::kSeqOpenDuplex, 0) >= 0 && h)
    {
        api.setName(h, "DT Track");
        api.nonblock(h, 1);
        port = api.createPort(h, "Link",
                              alsa::kSeqCapRead | alsa::kSeqCapWrite | alsa::kSeqCapSubsRead | alsa::kSeqCapSubsWrite,
                              alsa::kSeqTypeMidiGeneric | alsa::kSeqTypeApplication);
        if (port < 0) { api.close(h); h = nullptr; }
    }
    if (h) g_link.opened(DTTRACK_VERSION, deviceNames());

    sysex::Assembler<65536> assembler;
    Reassembler reassembler;
    Announcer announcer;
    while (!g_quit.load(std::memory_order_acquire))
    {
        const double now = nowSec();
        if (h)
        {
            for (int n = 0; n < 256; ++n)
            {
                void* p = nullptr;
                if (api.input(h, &p) < 0 || !p) break;
                alsa::SeqEvent ev;
                std::memcpy(&ev, p, sizeof ev);
                if (ev.type != alsa::kSeqEvSysex || (ev.flags & alsa::kSeqLengthMask) != alsa::kSeqLengthVariable || !ev.data.ext.ptr)
                    continue;
                assembler.feed((const uint8_t*) ev.data.ext.ptr, ev.data.ext.len, [&](const uint8_t* m, size_t len) {
                    char kind = 0;
                    std::string text;
                    if (reassembler.feed(m, len, kind, text)) g_link.received(kind, text, now);
                });
            }
        }
        if (const uint64_t r = g_buildRequest.exchange(0, std::memory_order_acq_rel))
        {
            std::vector<int> list;
            for (int src = 1; src <= 16; ++src)   // tracks first, in order, then Main and the returns
                if ((r >> src) & 1u) list.push_back(src);
            for (int src : {0, 17, 18, 19, 20})
                if ((r >> src) & 1u) list.push_back(src);
            g_link.startBuild(list, (Device) ((r >> 32) & 0xffu), now, trackPrefix(units(), (int) ((r >> 40) & 0xffu) - 1));
        }
        g_link.tick(now);

        // The devices came or went: say so on the MPC's screen.
        bool streaming[kMaxUnits];
        for (int u = 0; u < kMaxUnits; ++u) streaming[u] = state(u) == kStreaming;
        for (const std::string& line : announcer.step(units(), streaming)) g_link.message("DT Track", line);

        std::deque<std::string> out;
        {
            std::lock_guard<std::mutex> lock(g_outMutex);
            out.swap(g_out);
        }
        for (const std::string& f : out)
        {
            if (!h) continue;
            alsa::SeqEvent ev;
            alsa::sysexEvent(ev, port, (const uint8_t*) f.data(), (unsigned) f.size());
            api.outputDirect(h, &ev);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (h) api.close(h);
}

} // namespace

Link& link() { return g_link; }

void join()
{
    std::lock_guard<std::mutex> lock(g_lifeMutex);
    if (g_members++ > 0) return;
    g_quit.store(false, std::memory_order_release);
    try { g_thread = std::thread(run); }
    catch (...) { }
}

void leave()
{
    std::thread t;
    {
        std::lock_guard<std::mutex> lock(g_lifeMutex);
        if (--g_members > 0) return;
        g_quit.store(true, std::memory_order_release);
        t.swap(g_thread);
    }
    if (t.joinable()) t.join();
}

} // namespace dtb::mpclink
