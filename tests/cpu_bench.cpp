// cpu_bench.cpp - how much CPU Claw Chain takes, with Meters On and Off. Loads the plugin once and runs a linked
// pair like on the MPC: a Source (kick bursts) and a Target (a busy bass-and-hats signal), 128-frame blocks at
// 44.1 kHz. Reports each instance's time as a share of real time on this computer, and how many parameter
// updates per second the plugin sends the host (the meters, the spectrum and the cat).
//
//   build:  zig c++ -std=c++17 -O2 -I<sdk>/framework tests/cpu_bench.cpp -o build/cpu_bench(.exe)
//   run:    build/cpu_bench build/native/claw-chain.(dll|so|dylib)
//
// SPDX-License-Identifier: MIT

#include "mpc_vst2_abi.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
static void* openLib(const char* p) { return (void*)LoadLibraryA(p); }
static void* sym(void* h, const char* n) { return (void*)GetProcAddress((HMODULE)h, n); }
#else
#include <dlfcn.h>
static void* openLib(const char* p) { return dlopen(p, RTLD_NOW); }
static void* sym(void* h, const char* n) { return dlsym(h, n); }
#endif

static long g_updates = 0;
static VstIntPtr host(AEffect*, VstInt32 op, VstInt32, VstIntPtr, void*, float)
{
    if (op == 0 /* audioMasterAutomate: a parameter changed */) ++g_updates;
    if (op == 1 /* audioMasterVersion */) return 2400;
    return 0;
}

typedef AEffect* (*EntryProc)(audioMasterCallback);
enum { kLow = 4, kHigh = 5, kMode = 9, kMeters = 11 };
static const double kSr = 44100.0, kPi = 3.14159265358979;
static const int kBlock = 128;

struct Inst
{
    AEffect* e = nullptr;
    std::vector<float> l, r;
    double seconds = 0;
    void open(EntryProc entry)
    {
        e = entry(host);
        e->dispatcher(e, effOpen, 0, 0, nullptr, 0);
        e->dispatcher(e, effSetSampleRate, 0, 0, nullptr, (float)kSr);
        e->dispatcher(e, effSetBlockSize, 0, kBlock, nullptr, 0);
        e->dispatcher(e, effMainsChanged, 0, 1, nullptr, 0);
        e->dispatcher(e, effStartProcess, 0, 0, nullptr, 0);
        l.assign(kBlock, 0.0f); r.assign(kBlock, 0.0f);
    }
    void run()
    {
        float* io[2] = { l.data(), r.data() };
        const auto t0 = std::chrono::steady_clock::now();
        e->processReplacing(e, io, io, kBlock);
        seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    }
    void close() { e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0); e->dispatcher(e, effClose, 0, 0, nullptr, 0); }
};

struct Measure { double src, tgt, updatesPerSec; };

static Measure run(EntryProc entry, float meters, float low, float high, double audioSeconds, float fx = 0.0f, float edge = 0.0f,
                   bool silent = false)
{
    Inst src, tgt;
    src.open(entry); tgt.open(entry);
    src.e->setParameter(src.e, kMode, 1.0f);
    for (Inst* i : { &src, &tgt }) i->e->setParameter(i->e, kMeters, meters);
    tgt.e->setParameter(tgt.e, kLow, low);
    tgt.e->setParameter(tgt.e, kHigh, high);
    tgt.e->setParameter(tgt.e, 112, fx);     // Edge FX type (0 Off .. 1 Crush)
    tgt.e->setParameter(tgt.e, 113, edge);   // Edge FX edge (0 Top .. 1 Zone)
    uint32_t noise = 1;
    const long total = (long)(audioSeconds * kSr);
    long frame = 0;
    // warm up 1 s, then measure
    for (int pass = 0; pass < 2; ++pass)
    {
        const long end = frame + (pass == 0 ? (long)kSr : total);
        if (pass == 1) { src.seconds = tgt.seconds = 0; g_updates = 0; }
        for (; frame < end; frame += kBlock)
        {
            for (int i = 0; i < kBlock; ++i)
            {
                const double t = (frame + i) / kSr, tb = std::fmod(t, 0.5);
                const double kick = std::sin(2 * kPi * (50.0 * tb + 100.0 * (1 - std::exp(-tb * 25.0)) / 25.0)) * std::exp(-tb * 8.0);
                noise = noise * 1664525u + 1013904223u;
                const double hat = ((double)(noise >> 8) / 8388608.0 - 1.0) * std::exp(-std::fmod(t, 0.125) * 60.0);
                src.l[i] = src.r[i] = (float)(0.8 * kick);
                const double bass = 0.4 * std::sin(2 * kPi * 55.0 * t) + 0.2 * std::sin(2 * kPi * 110.0 * t);
                tgt.l[i] = (float)(bass + 0.15 * hat);
                tgt.r[i] = (float)(bass - 0.15 * hat);
                if (silent) src.l[i] = src.r[i] = tgt.l[i] = tgt.r[i] = 0.0f;   // transport stopped: both tracks silent
            }
            src.run(); tgt.run();
        }
    }
    const Measure m{ 100.0 * src.seconds / audioSeconds, 100.0 * tgt.seconds / audioSeconds, g_updates / audioSeconds };
    src.close(); tgt.close();
    return m;
}

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("usage: cpu_bench <plugin library>\n"); return 1; }
    void* lib = openLib(argv[1]);
    if (!lib) { std::printf("cannot load %s\n", argv[1]); return 1; }
    EntryProc entry = (EntryProc)sym(lib, "VSTPluginMain");
    if (!entry) { std::printf("no VSTPluginMain\n"); return 1; }

    const float lowDef = std::log(20.0f / 20.0f) / std::log(1000.0f), highDef = std::log(630.0f / 20.0f) / std::log(1000.0f);
    struct Case { const char* name; float low, high; } cases[] = { { "Kick vs Bass (20-630 Hz)", lowDef, highDef },
                                                                   { "Full range (20 Hz-20 kHz)", 0.0f, 1.0f } };
    std::printf("%-27s %-7s %10s %10s %14s\n", "band", "Meters", "Source %", "Target %", "updates/s");
    for (const Case& c : cases)
        for (float meters : { 1.0f, 0.0f })
        {
            Measure best{ 1e9, 1e9, 0 };
            for (int rep = 0; rep < 5; ++rep)   // best of 5: the least disturbed by the rest of the computer
            {
                const Measure m = run(entry, meters, c.low, c.high, 10.0);
                if (m.src + m.tgt < best.src + best.tgt) best = m;
            }
            std::printf("%-27s %-7s %9.3f%% %9.3f%% %14.0f\n", c.name, meters > 0.5f ? "On" : "Off", best.src, best.tgt,
                        best.updatesPerSec);
        }
    // Edge FX on the full range, Meters on: each effect on the inner edge, and Drive over the whole zone (the most work).
    struct FxCase { const char* name; float fx, edge; } fxCases[] = { { "+ FX Drive, Top", 0.25f, 0.0f },
        { "+ FX Bloom (zone)", 0.5f, 0.0f }, { "+ FX Ring, Top", 0.75f, 0.0f }, { "+ FX Crush, Top", 1.0f, 0.0f },
        { "+ FX Drive, Zone", 0.25f, 1.0f } };
    for (const FxCase& f : fxCases)
    {
        Measure best{ 1e9, 1e9, 0 };
        for (int rep = 0; rep < 5; ++rep)
        {
            const Measure m = run(entry, 1.0f, 0.0f, 1.0f, 10.0, f.fx, f.edge);
            if (m.src + m.tgt < best.src + best.tgt) best = m;
        }
        std::printf("%-27s %-7s %9.3f%% %9.3f%% %14.0f\n", f.name, "On", best.src, best.tgt, best.updatesPerSec);
    }
    // Silence (transport stopped), Kick vs Bass range, Meters on, with and without an Edge FX.
    for (float fx : { 0.0f, 0.75f })
    {
        Measure best{ 1e9, 1e9, 0 };
        for (int rep = 0; rep < 5; ++rep)
        {
            const Measure m = run(entry, 1.0f, lowDef, highDef, 10.0, fx, 0.0f, true);
            if (m.src + m.tgt < best.src + best.tgt) best = m;
        }
        std::printf("%-27s %-7s %9.3f%% %9.3f%% %14.0f\n", fx > 0 ? "Silence, FX Ring" : "Silence", "On", best.src, best.tgt,
                    best.updatesPerSec);
    }
    std::printf("\n%% = time spent in the plugin per second of audio, on one core of this computer.\n");
    return 0;
}
