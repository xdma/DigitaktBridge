// dthost: runs DT Track instances on the MPC *outside* the MPC app, in real time,
// to test the plugin's Linux path (USB engine, ring, resampler) before loading it
// into the MPC process.
//
// Usage: dthost <plugin.so> <seconds> <sources> [block] [out.wav]
//   sources: comma-separated Source indices (0 = Main, 1..16 = Track 1..16), one instance each; a "+" in front
//            presses DEVICE once a second after the start (the next device: "1,2,+0" = tracks 1 and 2 of the first,
//            Main of the second)
//   block:   frames per process call at 44.1 kHz (default 256)
//
// Writes a 44.1 kHz float WAV with all output channels of every instance and prints process() timing.

#include <dlfcn.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <string>
#include <vector>

#include "mpc_vst2_abi.h"

static VstIntPtr hostCallback(AEffect*, VstInt32 opcode, VstInt32, VstIntPtr, void*, float)
{
    if (opcode == audioMasterVersion) return 2400;
    return 0;
}

static double nowS()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static void put32(FILE* f, uint32_t v) { fwrite(&v, 4, 1, f); }
static void put16(FILE* f, uint16_t v) { fwrite(&v, 2, 1, f); }

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 4)
    {
        fprintf(stderr, "usage: dthost <plugin.so> <seconds> <sources> [block] [out.wav]\n");
        return 1;
    }
    const char* path = argv[1];
    const double seconds = atof(argv[2]);
    std::vector<int> sources;
    std::vector<bool> press;
    for (char* s = strtok(argv[3], ","); s; s = strtok(nullptr, ","))
    {
        sources.push_back(atoi(s));   // (atoi takes the "+")
        press.push_back(s[0] == '+');
    }
    const int block = argc > 4 ? atoi(argv[4]) : 256;
    const char* out = argc > 5 ? argv[5] : "dthost.wav";
    const double sr = 44100.0;

    void* lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!lib) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }
    typedef AEffect* (*Main)(audioMasterCallback);
    Main entry = (Main) dlsym(lib, "VSTPluginMain");
    if (!entry) { fprintf(stderr, "no VSTPluginMain\n"); return 1; }

    const int n = (int) sources.size();
    std::vector<AEffect*> fx;
    for (int i = 0; i < n; ++i)
    {
        AEffect* e = entry(hostCallback);
        e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, (float) sr);
        e->dispatcher(e, effSetBlockSize, 0, block, nullptr, 0);
        e->dispatcher(e, effOpen, 0, 0, nullptr, 0);
        // Source is parameter 1, a choice of 21 values: normalised = index / 20.
        e->setParameter(e, 1, sources[i] / 20.0f);
        e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0);
        fx.push_back(e);
    }

    const size_t total = (size_t) (seconds * sr);
    int ch = 0;
    std::vector<int> firstCh;
    for (AEffect* e : fx) { firstCh.push_back(ch); ch += e->numOutputs; }
    std::vector<float> rec(total * ch, 0.0f);
    std::vector<std::vector<float>> bufs(ch, std::vector<float>(block));
    std::vector<float*> outs(ch);
    for (int c = 0; c < ch; ++c) outs[c] = bufs[c].data();

    sched_param sp{};
    sp.sched_priority = 19;   // below the MPC's audio threads (20)
    pthread_setschedparam(pthread_self(), SCHED_RR, &sp);

    const double period = block / sr;
    double next = nowS();
    double worst = 0, sum = 0;
    size_t cycles = 0, late = 0;
    for (size_t done = 0; done < total; done += block)
    {
        next += period;
        timespec ts;
        ts.tv_sec = (time_t) next;
        ts.tv_nsec = (long) ((next - (double) ts.tv_sec) * 1e9);
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr);
        const int frames = (int) ((total - done) < (size_t) block ? total - done : block);
        if (done / (size_t) sr < (done + block) / (size_t) sr && (done + block) / (size_t) sr == 1)
            for (int i = 0; i < n; ++i)
                if (press[i]) fx[i]->setParameter(fx[i], 95, 1.0f);   // DEVICE (DTTrack.cpp, kDevice)
        const double t0 = nowS();
        if (t0 > next + period) late++;
        for (int i = 0; i < n; ++i)
        {
            const int c0 = firstCh[i], nc = fx[i]->numOutputs;
            for (int c = 0; c < nc; ++c) memset(outs[c0 + c], 0, sizeof(float) * block);
            fx[i]->processReplacing(fx[i], nullptr, &outs[c0], frames);
            for (int c = 0; c < nc; ++c)
                for (int k = 0; k < frames; ++k) rec[(done + k) * ch + c0 + c] = outs[c0 + c][k];
        }
        const double dt = nowS() - t0;
        sum += dt;
        if (dt > worst) worst = dt;
        cycles++;
    }

    printf("%zu cycles of %d frames, %d instance(s): process avg %.3f ms, worst %.3f ms (period %.3f ms), late wakeups %zu\n",
           cycles, block, n, 1e3 * sum / cycles, 1e3 * worst, 1e3 * period, late);

    const char* statusPath = getenv("DTHOST_STATUS") ? getenv("DTHOST_STATUS") : "/tmp/dttrack-status.txt";
    FILE* st = fopen(statusPath, "r");
    if (st)
    {
        char line[512];
        while (fgets(line, sizeof line, st)) printf("  status: %s", line);
        fclose(st);
    }

    for (AEffect* e : fx)
    {
        e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0);
        e->dispatcher(e, effClose, 0, 0, nullptr, 0);
    }

    FILE* f = fopen(out, "wb");
    if (!f) { fprintf(stderr, "cannot write %s\n", out); return 1; }
    const uint32_t data = (uint32_t) (rec.size() * 4);
    fwrite("RIFF", 1, 4, f); put32(f, 36 + data); fwrite("WAVEfmt ", 1, 8, f);
    put32(f, 16); put16(f, 3); put16(f, (uint16_t) ch); put32(f, 44100); put32(f, 44100 * ch * 4);
    put16(f, (uint16_t) (ch * 4)); put16(f, 32); fwrite("data", 1, 4, f); put32(f, data);
    fwrite(rec.data(), 4, rec.size(), f);
    fclose(f);
    printf("wrote %s\n", out);
    return 0;
}
