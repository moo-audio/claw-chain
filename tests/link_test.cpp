// link_test.cpp - loads the built plugin library ONCE and runs two instances of it, the way the MPC does when the
// plugin sits on two tracks: one in Mode Source (the key), one in Mode Target (ducked). Checks that:
//   1. a Target with no Source is transparent,
//   2. the key ducks the target INSIDE the Low..High band,
//   3. the target is left alone OUTSIDE the band (inside it, deepest where the key sounds),
//   4. it works whichever instance the host processes first,
//   5. a different Link number does not duck.
//
//   build:  zig c++ -std=c++17 -O2 -I<sdk>/framework tests/link_test.cpp -o build/link_test(.exe)
//   run:    build/link_test build/native/claw-chain.(dll|so|dylib)
//
// SPDX-License-Identifier: MIT

#include "mpc_vst2_abi.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <cstdio>
#include <cstdlib>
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

static VstIntPtr host(AEffect*, VstInt32 op, VstInt32, VstIntPtr, void*, float)
{
    if (op == 1 /* audioMasterVersion */) return 2400;
    return 0;
}

typedef AEffect* (*EntryProc)(audioMasterCallback);

enum { kAmount = 1, kThreshold = 3, kLow = 4, kHigh = 5, kAttack = 6, kRelease = 7, kMode = 9, kLink = 10, kOutput = 0, kKeyFollow = 115 };
static const double kSr = 44100.0, kPi = 3.14159265358979;
static const int kBlock = 128;

static float logNorm(float v, float lo, float hi) { return std::log(v / lo) / std::log(hi / lo); }

struct Inst
{
    AEffect* e = nullptr;
    std::vector<float> l, r;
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
    void run()   // in place, like the MPC
    {
        float* io[2] = { l.data(), r.data() };
        e->processReplacing(e, io, io, kBlock);
    }
    void close() { e->dispatcher(e, effMainsChanged, 0, 0, nullptr, 0); e->dispatcher(e, effClose, 0, 0, nullptr, 0); }
};

// Key: 60 Hz "kick" bursts, 0.15 s on / 0.35 s off. Returns whether the key is sounding at time t.
static bool keyOn(double t) { return std::fmod(t, 0.5) < 0.15; }

struct Result { double rmsKeyOn, rmsKeyOff; };

// Runs source+target for `seconds`; the target hears a sine at targetHz. Measures target output RMS while the
// key sounds (skipping the first 30 ms of each burst for the attack) and while it is silent (skipping 200 ms of release).
static Result runPair(Inst& src, Inst& tgt, double targetHz, bool targetFirst, double seconds = 3.0, double keyHz = 100.0,
                      double keyAmp = 0.8)
{
    double sOn = 0, sOff = 0; long nOn = 0, nOff = 0;
    long frame = 0;
    const long total = (long)(seconds * kSr);
    while (frame < total)
    {
        for (int i = 0; i < kBlock; ++i)
        {
            const double t = (frame + i) / kSr;
            const float k = keyOn(t) ? (float)(keyAmp * std::sin(2 * kPi * keyHz * t)) : 0.0f;
            src.l[i] = src.r[i] = k;
            tgt.l[i] = tgt.r[i] = (float)(0.5 * std::sin(2 * kPi * targetHz * t));
        }
        if (targetFirst) { tgt.run(); src.run(); } else { src.run(); tgt.run(); }
        for (int i = 0; i < kBlock; ++i)
        {
            const double t = (frame + i) / kSr;
            if (t < 0.5) continue;   // settle
            const double ph = std::fmod(t, 0.5);
            const double y = tgt.l[i];
            if (ph > 0.03 && ph < 0.15) { sOn += y * y; ++nOn; }
            else if (ph > 0.40) { sOff += y * y; ++nOff; }
        }
        frame += kBlock;
    }
    return { std::sqrt(sOn / (nOn ? nOn : 1)), std::sqrt(sOff / (nOff ? nOff : 1)) };
}

static double db(double x) { return 20.0 * std::log10(x > 1e-9 ? x : 1e-9); }

int main(int argc, char** argv)
{
    if (argc < 2) { std::fprintf(stderr, "usage: link_test <plugin library>\n"); return 2; }
    void* lib = openLib(argv[1]);
    if (!lib) { std::fprintf(stderr, "cannot load %s\n", argv[1]); return 2; }
    EntryProc entry = (EntryProc)sym(lib, "VSTPluginMain");
    if (!entry) { std::fprintf(stderr, "no VSTPluginMain\n"); return 2; }

    int fails = 0;
    auto check = [&](bool ok, const char* what, double a, double b)
    {
        std::printf("%s  %-58s on %7.2f dB  off %7.2f dB\n", ok ? "PASS" : "FAIL", what, a, b);
        if (!ok) ++fails;
    };

    Inst src, tgt;
    src.open(entry); tgt.open(entry);
    // Source on link 1. Target on link 1, band 30..200 Hz, strong settings.
    src.e->setParameter(src.e, kMode, 1.0f);
    src.e->setParameter(src.e, kLink, 0.0f);
    tgt.e->setParameter(tgt.e, kMode, 0.0f);
    tgt.e->setParameter(tgt.e, kLink, 0.0f);
    tgt.e->setParameter(tgt.e, kAmount, 0.6f);           // 60 %: ~16 dB deep
    tgt.e->setParameter(tgt.e, kThreshold, 0.5f);        // -30 dB
    tgt.e->setParameter(tgt.e, kLow, logNorm(30.0f, 20.0f, 20000.0f));
    tgt.e->setParameter(tgt.e, kHigh, logNorm(200.0f, 20.0f, 20000.0f));
    tgt.e->setParameter(tgt.e, kAttack, logNorm(1.0f, 0.5f, 100.0f));
    tgt.e->setParameter(tgt.e, kRelease, logNorm(60.0f, 10.0f, 1000.0f));

    const double ref = db(0.5 / std::sqrt(2.0));

    // 1. no source: change the source to link 8 so link 1 has no writer
    src.e->setParameter(src.e, kLink, 1.0f);
    Result r = runPair(src, tgt, 100.0, false);
    check(std::fabs(db(r.rmsKeyOn) - ref) < 0.5 && std::fabs(db(r.rmsKeyOff) - ref) < 0.5,
          "different link: target untouched (100 Hz)", db(r.rmsKeyOn), db(r.rmsKeyOff));
    src.e->setParameter(src.e, kLink, 0.0f);

    // 2. in band
    r = runPair(src, tgt, 100.0, false);
    check(db(r.rmsKeyOff) - db(r.rmsKeyOn) > 9.0 && std::fabs(db(r.rmsKeyOff) - ref) < 1.0,
          "in band (100 Hz): ducked >9 dB while key sounds, back after", db(r.rmsKeyOn), db(r.rmsKeyOff));

    // 2c. timing: the key plays for 1 s, then stops. The KEY meter must be empty within 120 ms (23 ms FFT window,
    //     the band filter ringing out, one or two 40 ms updates). The key spectrum glides down but must not leave a
    //     false tail: it falls over Release clamped to 250..500 ms, then is gone.
    {
        long frame = 0, stopFrame = (long)(1.0 * kSr), clearFrame = -1, specClearFrame = -1;
        int keyAtStop = -1, keyAt200 = -1;
        while (frame < (long)(2.0 * kSr))
        {
            for (int i = 0; i < kBlock; ++i)
            {
                const double t = (frame + i) / kSr;
                src.l[i] = src.r[i] = (frame + i) < stopFrame ? (float)(0.8 * std::sin(2 * kPi * 100.0 * t)) : 0.0f;
                tgt.l[i] = tgt.r[i] = (float)(0.5 * std::sin(2 * kPi * 100.0 * t));
            }
            src.run(); tgt.run();
            frame += kBlock;
            if (frame + kBlock >= stopFrame && frame < stopFrame)
            {
                // 2b. while the key plays, the live spectrum (32 bands, indices: Key 15.., In 47.., Out 79..):
                //   Target: the key's marks, the same as the Source's own spectrum (band 8 lit); band 8 (92-114 Hz, the 100 Hz target,
                //           inside Low..High 30-200 Hz) shows a
                //           lit bar (Out >= 32) BELOW the level before ducking (In): the red cut zone is visible.
                //   Source: its own key (100 Hz) lights band 8 (92-114 Hz), not band 24.
                auto lv = [&](AEffect* e, int idx, float range) { return (int)std::lround(e->getParameter(e, idx) * range); };
                int keySum = 0;   // the Target's key marks against the Source's own picture of the same sound: same steps
                for (int b = 0; b < 32; ++b) keySum += std::abs(lv(tgt.e, 15 + b, 31) - lv(src.e, 15 + b, 31)) > 1;
                const int key8 = lv(tgt.e, 15 + 7, 31);
                const int in8 = lv(tgt.e, 47 + 7, 31), out8 = lv(tgt.e, 79 + 7, 63);
                const int src8 = lv(src.e, 15 + 7, 31), src24 = lv(src.e, 15 + 23, 31);
                const bool ok = keySum == 0 && key8 > 0 && out8 >= 32 && in8 > 0 && out8 - 32 < in8 - 2 && src8 > src24 + 6;
                std::printf("%s  %-58s tgt key8 %d differ %d in8 %d out8 %d | src key8 %d key24 %d\n", ok ? "PASS" : "FAIL",
                            "spectrum: cut zone in band, key marks = the Source's", key8, keySum, in8, out8, src8, src24);
                if (!ok) ++fails;
            }
            const int key8 = (int)std::lround(src.e->getParameter(src.e, 15 + 7) * 31);
            if (frame < stopFrame) keyAtStop = key8;
            if (frame >= stopFrame + (long)(0.2 * kSr) && keyAt200 < 0) keyAt200 = key8;
            if (frame > stopFrame && clearFrame < 0 && tgt.e->getParameter(tgt.e, 12) == 0.0f) clearFrame = frame;
            if (frame > stopFrame && specClearFrame < 0)
            {
                bool clear = true;
                for (int b = 0; b < 32; ++b) clear = clear && src.e->getParameter(src.e, 15 + b) == 0.0f;   // Source's key spectrum
                if (clear) specClearFrame = frame;
            }
        }
        const double ms = clearFrame < 0 ? 9999.0 : (clearFrame - stopFrame) * 1000.0 / kSr;
        const bool ok = ms < 120.0;
        std::printf("%s  %-58s %.0f ms\n", ok ? "PASS" : "FAIL", "timing: KEY meter empty after the key stops", ms);
        if (!ok) ++fails;
        const double sms = specClearFrame < 0 ? 9999.0 : (specClearFrame - stopFrame) * 1000.0 / kSr;
        const bool ok2 = sms > 150.0 && sms < 420.0;   // Release 110 ms -> 250 ms fall, then gone: no tail
        std::printf("%s  %-58s band 8: %d at stop, %d at +200 ms, empty at %.0f ms\n", ok2 ? "PASS" : "FAIL",
                    "spectrum: no false tail after the key stops", keyAtStop, keyAt200, sms);
        if (!ok2) ++fails;
    }

    // 2d. no blinking: white noise into the Source for 2 s. Each 23 ms window alone jumps a few steps up and down;
    //     with the ballistics a column changes direction only now and then. Count direction changes per column per
    //     second, over all 32 key columns, after the first 0.5 s.
    {
        uint32_t rng = 12345u;
        int last[32], dir[32] = {}, turns = 0;
        for (int b = 0; b < 32; ++b) last[b] = -1;
        long frame = 0;
        while (frame < (long)(2.5 * kSr))
        {
            for (int i = 0; i < kBlock; ++i)
            {
                rng = rng * 1664525u + 1013904223u;
                src.l[i] = src.r[i] = 0.3f * ((float)(rng >> 8) / 8388608.0f - 1.0f);
                tgt.l[i] = tgt.r[i] = 0.0f;
            }
            src.run(); tgt.run();
            frame += kBlock;
            if (frame < (long)(0.5 * kSr)) continue;
            for (int b = 0; b < 32; ++b)
            {
                const int v = (int)std::lround(src.e->getParameter(src.e, 15 + b) * 31);
                if (last[b] >= 0 && v != last[b])
                {
                    const int d = v > last[b] ? 1 : -1;
                    if (dir[b] != 0 && d != dir[b]) ++turns;
                    dir[b] = d;
                }
                last[b] = v;
            }
        }
        const double perSec = turns / 32.0 / 2.0;
        const bool ok = perSec < 3.0;
        std::printf("%s  %-58s %.1f per column per second\n", ok ? "PASS" : "FAIL", "no blinking: key spectrum on noise", perSec);
        if (!ok) ++fails;
    }

    // 3. out of band
    r = runPair(src, tgt, 3000.0, false);
    check(std::fabs(db(r.rmsKeyOn) - db(r.rmsKeyOff)) < 1.0, "out of band (3 kHz): within 1 dB", db(r.rmsKeyOn), db(r.rmsKeyOff));
    {   // ...and on screen band 24 (2.6-3.3 kHz) is a grey bar as it is (Out 1..31), with no cut zone (In 0)
        const int in24 = (int)std::lround(tgt.e->getParameter(tgt.e, 47 + 23) * 31);
        const int out24 = (int)std::lround(tgt.e->getParameter(tgt.e, 79 + 23) * 63);
        const bool ok = in24 == 0 && out24 > 0 && out24 < 32;
        std::printf("%s  %-58s in24 %d out24 %d\n", ok ? "PASS" : "FAIL", "spectrum: outside the band drawn as it is", in24, out24);
        if (!ok) ++fails;
    }

    // 3a. balance: Amount is the share of Max Cut a key over Threshold takes, about the same for a loud key and one
    //     18 dB quieter (Amount alone sets the depth: 20% ~4 dB, 50% ~12 dB, 100% gone), Low..High 20..630 Hz, 100 Hz key and target. The cut is measured against the
    //     untouched target (0.5 sine = -9.03 dB rms), not against the release tail.
    {
        Inst sb, tb; sb.open(entry); tb.open(entry);
        sb.e->setParameter(sb.e, kMode, 1.0f);
        sb.e->setParameter(sb.e, kLink, 6.0f / 7.0f); tb.e->setParameter(tb.e, kLink, 6.0f / 7.0f);   // link 7
        auto cutAt = [&](double amount, double keyAmp) {
            tb.e->setParameter(tb.e, kAmount, (float)(amount / 100.0));
            const Result r = runPair(sb, tb, 100.0, false, 3.0, 100.0, keyAmp);
            return db(0.5 / std::sqrt(2.0)) - db(r.rmsKeyOn);
        };
        const double loud100 = cutAt(100, 0.8), quiet100 = cutAt(100, 0.1), loud50 = cutAt(50, 0.8), loud20 = cutAt(20, 0.8);
        // The drawn cut zone matches the real cut: band 8 (92-114 Hz) of the spectrum, In minus Out in 2 dB steps,
        // at its deepest during the hits, is at least 70% of the measured cut (it used to show a quarter of it).
        {
            tb.e->setParameter(tb.e, kAmount, 1.0f);
            int deepest = 0;
            for (long frame = 0; frame < (long)(3 * kSr); frame += kBlock)
            {
                for (int i = 0; i < kBlock; ++i)
                {
                    const double t = (frame + i) / kSr;
                    sb.l[i] = sb.r[i] = keyOn(t) ? (float)(0.8 * std::sin(2 * kPi * 100.0 * t)) : 0.0f;
                    tb.l[i] = tb.r[i] = (float)(0.5 * std::sin(2 * kPi * 100.0 * t));
                }
                sb.run(); tb.run();
                const int in8 = (int)std::lround(tb.e->getParameter(tb.e, 47 + 7) * 31);
                const int out8 = (int)std::lround(tb.e->getParameter(tb.e, 79 + 7) * 63);
                if (in8 > 0 && out8 >= 32) deepest = std::max(deepest, in8 - (out8 - 32));
                else if (in8 > 0 && out8 == 0) deepest = std::max(deepest, in8);
            }
            const bool ok = deepest * 2.0 >= 0.7 * std::fmin(loud100, 46.0);   // the picture ends 62 dB down
            std::printf("%s  %-58s drawn %d dB, real %.1f dB\n", ok ? "PASS" : "FAIL", "spectrum: the drawn cut zone is as deep as the cut", deepest * 2, loud100);
            if (!ok) ++fails;
        }

        const bool ok = loud100 > 40.0 && quiet100 > 30.0 && loud50 > 8.0 && loud50 < 16.0 && loud20 > 2.0 && loud20 < 7.0;
        std::printf("%s  %-58s 100%%: loud %.1f quiet %.1f | 50%% %.1f | 20%% %.1f dB\n", ok ? "PASS" : "FAIL",
                    "balance: Amount 20% a touch, 50% clear, 100% gone", loud100, quiet100, loud50, loud20);
        if (!ok) ++fails;
        sb.close(); tb.close();
    }

    // 3b. spectral emphasis: the band is the whole range (20 Hz..20 kHz), so all of it makes room, but most where the
    //     key sounds: a 50 Hz key cuts a 60 Hz target deeper than a 3 kHz one, and a 3 kHz key the other way round;
    //     the far one still gets at least 60% of the near one at Key Follow 30% (floor 70%). At Amount 60%.
    tgt.e->setParameter(tgt.e, kLow, 0.0f);
    tgt.e->setParameter(tgt.e, kHigh, 1.0f);
    {
        const float amountWas = tgt.e->getParameter(tgt.e, kAmount);
        tgt.e->setParameter(tgt.e, kAmount, 0.6f);
        tgt.e->setParameter(tgt.e, kKeyFollow, 0.3f);
        auto cut = [&](double targetHz, double keyHz) {
            const Result rr = runPair(src, tgt, targetHz, false, 3.0, keyHz);
            return db(0.5 / std::sqrt(2.0)) - db(rr.rmsKeyOn);
        };
        const double lowNear = cut(60.0, 50.0), lowFar = cut(3000.0, 50.0);
        const double highNear = cut(3000.0, 3000.0), highFar = cut(60.0, 3000.0);
        check(lowNear > 6.0 && lowFar < lowNear - 1.0 && lowFar > 0.6 * lowNear,
              "spectral: 50 Hz key cuts 60 Hz deepest, 3 kHz less (dB)", lowNear, lowFar);
        check(highNear > 6.0 && highFar < highNear - 1.0 && highFar > 0.6 * highNear,
              "spectral: 3 kHz key cuts 3 kHz deepest, 60 Hz less (dB)", highNear, highFar);
        // Key Follow 100%: only where the key plays. A 3 kHz key (a kick with its lows filtered off) leaves 60 Hz alone.
        tgt.e->setParameter(tgt.e, kKeyFollow, 1.0f);
        const double fNear = cut(3000.0, 3000.0), fFar = cut(60.0, 3000.0);
        check(fNear > 6.0 && fFar < 1.5, "Key Follow 100%: 3 kHz key cuts 3 kHz, leaves 60 Hz (dB)", fNear, fFar);
        // Key Follow 0%: the whole range alike, like a plain ducker.
        tgt.e->setParameter(tgt.e, kKeyFollow, 0.0f);
        const double eNear = cut(3000.0, 3000.0), eFar = cut(60.0, 3000.0);
        check(eNear > 6.0 && std::fabs(eNear - eFar) < 1.5, "Key Follow 0%: 3 kHz key cuts 3 kHz and 60 Hz alike (dB)", eNear, eFar);
        tgt.e->setParameter(tgt.e, kKeyFollow, 0.5f);
        tgt.e->setParameter(tgt.e, kAmount, amountWas);
    }
    tgt.e->setParameter(tgt.e, kLow, logNorm(30.0f, 20.0f, 20000.0f));
    tgt.e->setParameter(tgt.e, kHigh, logNorm(200.0f, 20.0f, 20000.0f));

    // 4. host processes the target first
    r = runPair(src, tgt, 100.0, true);
    check(db(r.rmsKeyOff) - db(r.rmsKeyOn) > 9.0, "in band, target processed before source", db(r.rmsKeyOn), db(r.rmsKeyOff));

    // 5. source removed: target recovers to unity
    src.close();
    Inst idle; idle.open(entry);    // keeps the library busy like other tracks would
    r = runPair(idle, tgt, 100.0, false, 1.5);
    check(std::fabs(db(r.rmsKeyOn) - ref) < 0.5, "source removed: target back to unity", db(r.rmsKeyOn), db(r.rmsKeyOff));
    idle.close();
    tgt.close();

    // 8. the cat: strong hits take the three punch pictures in turn (frames 8..15, 16..23, 24..31)
    {
        Inst s8, t8; s8.open(entry); t8.open(entry);
        s8.e->setParameter(s8.e, kMode, 1.0f);
        s8.e->setParameter(s8.e, kLink, 3.0f / 7.0f); t8.e->setParameter(t8.e, kLink, 3.0f / 7.0f);   // link 4
        int lastKind = -1, hits = 0, turns = 0, prev = 0, lowest = 0;
        for (long frame = 0; frame < (long)(4.0 * kSr); frame += kBlock)
        {
            for (int i = 0; i < kBlock; ++i)
            {
                const double t = (frame + i) / kSr;
                s8.l[i] = s8.r[i] = keyOn(t) ? (float)(0.8 * std::sin(2 * kPi * 100.0 * t)) : 0.0f;
                t8.l[i] = t8.r[i] = (float)(0.5 * std::sin(2 * kPi * 100.0 * t));
            }
            s8.run(); t8.run();
            const int f = (int)std::lround(t8.e->getParameter(t8.e, 111) * 31);
            // a new punch: the picture goes up into 8..31 after the cut fell well below half of Max Cut (frame <= 6)
            if (f >= 8 && prev < 8 && lowest <= 6)
            {
                const int kind = (f - 8) / 8;
                ++hits;
                if (lastKind >= 0 && kind == (lastKind + 1) % 3) ++turns;
                lastKind = kind;
                lowest = 99;
            }
            if (f < 8) lowest = std::min(lowest, f);
            prev = f;
        }
        const bool ok = hits >= 6 && turns == hits - 1;
        std::printf("%s  %-58s %d hits, %d changes of picture\n", ok ? "PASS" : "FAIL", "cat: hits take attack / max / rage in turn", hits, turns);
        if (!ok) ++fails;
        s8.close(); t8.close();
    }

    // 9. Level on a Key does nothing: its track passes as it is and the key goes into the Link at its own level, so
    //    Level -24 dB on the Key cuts the Target exactly as much as Level 0 dB (Threshold on the Target sets that).
    {
        Inst s9, t9; s9.open(entry); t9.open(entry);
        s9.e->setParameter(s9.e, kMode, 1.0f);
        s9.e->setParameter(s9.e, kLink, 4.0f / 7.0f); t9.e->setParameter(t9.e, kLink, 4.0f / 7.0f);   // link 5
        // the Source passes its track unchanged
        double maxErr = 0.0;
        for (int blk = 0; blk < 40; ++blk)
        {
            float in[kBlock];
            for (int i = 0; i < kBlock; ++i) in[i] = s9.l[i] = s9.r[i] = (float)(0.5 * std::sin(2 * kPi * 440.0 * (blk * kBlock + i) / kSr));
            s9.run();
            for (int i = 0; i < kBlock; ++i) maxErr = std::fmax(maxErr, std::fabs(s9.l[i] - in[i]));
        }
        const bool passOk = maxErr < 1e-6;
        std::printf("%s  %-58s max diff %.2g\n", passOk ? "PASS" : "FAIL", "Source track unchanged", maxErr);
        if (!passOk) ++fails;
        const Result full = runPair(s9, t9, 100.0, false);
        s9.e->setParameter(s9.e, kOutput, 0.0f);
        for (int blk = 0; blk < 40; ++blk)
        {
            float in[kBlock];
            for (int i = 0; i < kBlock; ++i) in[i] = s9.l[i] = s9.r[i] = (float)(0.5 * std::sin(2 * kPi * 440.0 * (blk * kBlock + i) / kSr));
            s9.run();
            for (int i = 0; i < kBlock; ++i) maxErr = std::fmax(maxErr, std::fabs(s9.l[i] - in[i]));
        }
        std::printf("%s  %-58s max diff %.2g\n", maxErr < 1e-6 ? "PASS" : "FAIL", "Source track unchanged at Level -24 dB", maxErr);
        if (maxErr >= 1e-6) ++fails;
        const Result low = runPair(s9, t9, 100.0, false);
        const double cutFull = db(full.rmsKeyOff) - db(full.rmsKeyOn), cutLow = db(low.rmsKeyOff) - db(low.rmsKeyOn);
        check(cutFull > 6.0 && std::fabs(cutLow - cutFull) < 0.1, "Key Level -24 dB changes nothing (cut, dB)", cutFull, cutLow);
        s9.close(); t9.close();
    }

    // 7. Low and High stop at each other (High >= 1.26 x Low): the knob that was turned is held back
    {
        Inst k; k.open(entry);
        auto hz = [&](int idx) { return 20.0 * std::pow(1000.0, (double)k.e->getParameter(k.e, idx)); };
        auto step = [&]() { for (int i = 0; i < kBlock; ++i) k.l[i] = k.r[i] = 0.0f; k.run(); };
        k.e->setParameter(k.e, kLow, logNorm(1000.0f, 20.0f, 20000.0f)); step();
        k.e->setParameter(k.e, kHigh, logNorm(2000.0f, 20.0f, 20000.0f)); step();
        k.e->setParameter(k.e, kHigh, logNorm(300.0f, 20.0f, 20000.0f)); step();     // High turned below Low
        const double lo1 = hz(kLow), hi1 = hz(kHigh);
        k.e->setParameter(k.e, kLow, logNorm(8000.0f, 20.0f, 20000.0f)); step();     // Low turned above High
        const double lo2 = hz(kLow), hi2 = hz(kHigh);
        const bool ok = std::fabs(lo1 - 1000) < 5 && std::fabs(hi1 - 1260) < 8 && std::fabs(hi2 - 1260) < 8 && std::fabs(lo2 - 1000) < 5;
        std::printf("%s  %-58s High->%.0f (Low %.0f), Low->%.0f (High %.0f)\n", ok ? "PASS" : "FAIL",
                    "Low and High stop at each other", hi1, lo1, lo2, hi2);
        if (!ok) ++fails;
        k.close();
    }

    // 6. no Source at all: a kick on the Target itself must not show any cut zone. The red zone is drawn against
    //    the level before ducking; it must be measured on the same filter path as the output, or the filters'
    //    delay on transients looks like a cut.
    {
        Inst lone; lone.open(entry);
        lone.e->setParameter(lone.e, kLink, 1.0f);   // link 8: nobody sends there
        lone.e->setParameter(lone.e, kLow, 0.0f);
        lone.e->setParameter(lone.e, kHigh, 1.0f);
        int worst = 0, worstBand = -1, shown = 0;
        uint32_t noise = 12345;
        for (long frame = 0; frame < (long)(3.0 * kSr); frame += kBlock)
        {
            for (int i = 0; i < kBlock; ++i)
            {
                const double t = std::fmod((frame + i) / kSr, 0.25);   // kick: falling pitch, fast decay, a click
                const double ph = 2 * kPi * (45.0 * t + 120.0 * (1 - std::exp(-t * 30.0)) / 30.0);
                noise = noise * 1664525u + 1013904223u;
                const double click = t < 0.004 ? ((double)(noise >> 8) / 8388608.0 - 1.0) : 0.0;
                lone.l[i] = lone.r[i] = (float)(0.8 * std::sin(ph) * std::exp(-t * 12.0) + 0.5 * click);
            }
            lone.run();
            for (int b = 0; b < 32; ++b)
            {
                const int in = (int)std::lround(lone.e->getParameter(lone.e, 47 + b) * 31);
                const int raw = (int)std::lround(lone.e->getParameter(lone.e, 79 + b) * 63);
                if (in == 0) continue;
                ++shown;
                const int out = raw >= 32 ? raw - 32 : 0;
                if (in - out > worst) { worst = in - out; worstBand = b; }
            }
        }
        const bool ok = worst == 0 && shown > 0;
        std::printf("%s  %-58s worst %d steps (band %d), %d bars seen\n", ok ? "PASS" : "FAIL",
                    "no Source: kick on the Target shows no cut zone", worst, worstBand + 1, shown);
        if (!ok) ++fails;
        lone.close();
    }

    // 6b. MONITOR layers: a Target shows the key's level marks across the spectrum (inside and outside Low..High),
    //     and each layer hidden
    //     on the legend (Show Outside / Cut / Key = Hidden) stops being published; the bars after the cut stay.
    {
        Inst ks, kt; ks.open(entry); kt.open(entry);
        ks.e->setParameter(ks.e, kMode, 1.0f);
        ks.e->setParameter(ks.e, kLink, 6.0f / 7.0f); kt.e->setParameter(kt.e, kLink, 6.0f / 7.0f);   // link 7
        kt.e->setParameter(kt.e, kLow, logNorm(100.0f, 20.0f, 20000.0f));
        kt.e->setParameter(kt.e, kHigh, logNorm(2000.0f, 20.0f, 20000.0f));
        enum { kShowOutside = 119, kShowCut = 120, kShowKey = 121 };
        uint32_t nz = 777;
        auto noise = [&]() { nz = nz * 1664525u + 1013904223u; return (float)((double)(nz >> 8) / 8388608.0 - 1.0); };
        auto centre = [](int b) { return 20.0 * std::pow(1000.0, (b + 0.5) / 32.0); };
        struct Seen { int keyIn = 0, keyOut = 0, cutIn = 0, outOutside = 0, barsIn = 0; };
        auto play = [&](double seconds, bool measure) {
            Seen sn;
            for (long frame = 0; frame < (long)(seconds * kSr); frame += kBlock)
            {
                for (int i = 0; i < kBlock; ++i) { ks.l[i] = ks.r[i] = 0.5f * noise(); kt.l[i] = kt.r[i] = 0.3f * noise(); }
                ks.run(); kt.run();
                if (!measure || frame < (long)(0.5 * kSr)) continue;
                for (int b = 0; b < 32; ++b)
                {
                    const double fc = centre(b);
                    const bool in = fc > 150.0 && fc < 1500.0, out = fc < 60.0 || fc > 4000.0;
                    const int key = (int)std::lround(kt.e->getParameter(kt.e, 15 + b) * 31);
                    const int cut = (int)std::lround(kt.e->getParameter(kt.e, 47 + b) * 31);
                    const int bar = (int)std::lround(kt.e->getParameter(kt.e, 79 + b) * 63);
                    if (in) { sn.keyIn = std::max(sn.keyIn, key); sn.cutIn = std::max(sn.cutIn, cut); sn.barsIn = std::max(sn.barsIn, bar); }
                    if (out) { sn.keyOut = std::max(sn.keyOut, key); sn.outOutside = std::max(sn.outOutside, bar); }
                }
            }
            return sn;
        };
        const Seen a = play(1.5, true);
        kt.e->setParameter(kt.e, kShowOutside, 1.0f); kt.e->setParameter(kt.e, kShowCut, 1.0f); kt.e->setParameter(kt.e, kShowKey, 1.0f);
        play(0.3, false);
        const Seen h = play(1.0, true);
        const bool ok = a.keyIn > 0 && a.keyOut > 0 && a.cutIn > 0 && a.outOutside > 0 &&
                        h.keyIn == 0 && h.keyOut == 0 && h.cutIn == 0 && h.outOutside == 0 && h.barsIn > 32;
        std::printf("%s  %-58s key in %d out %d, cut %d, outside %d | hidden: key %d cut %d outside %d bars %d\n",
                    ok ? "PASS" : "FAIL", "MONITOR: key marks everywhere, legend hides layers",
                    a.keyIn, a.keyOut, a.cutIn, a.outOutside, h.keyIn, h.cutIn, h.outOutside, h.barsIn);
        if (!ok) ++fails;
        ks.close(); kt.close();
    }

    // 10. Edge FX (page FX). Two Targets on one link hear the same bass (55 Hz, harmonics 1..12) with Low..High
    //     20..630 Hz, Amount 60%: one with the effect, one without. Their difference is what the effect adds.
    //     a) no key: nothing is added (the effect only ever plays while the key cuts, or Tail after it);
    //     b) kick hits: the effect works during the hits, much less between them; Drive / Ring / Crush replace the
    //        ducked edge, so the track's level on the hits stays within 3 dB of no effect (the duck is kept);
    //     c) Tail holds it after the hit; d) never anything wild (no NaN, peaks stay sane).
    {
        enum { kFx = 112, kFxEdge = 113, kFxDrive = 114, kFxTail = 149, kFxMix = 116, kFxGlow = 117, kFxTiming = 118, kFxWidth = 122 };
        const char* names[5] = { "Off", "Drive", "Bloom", "Ring", "Crush" };
        auto runFx = [&](int type, float tail, bool key, double& onDb, double& offDb, double& glow, double& peak,
                         bool swell = false, double* afterDb = nullptr, double* keepDb = nullptr,
                         float width = 0.0f)
        {
            Inst ks, plain, fx;
            ks.open(entry); plain.open(entry); fx.open(entry);
            ks.e->setParameter(ks.e, kMode, 1.0f);
            for (Inst* t : { &ks, &plain, &fx }) t->e->setParameter(t->e, kLink, 5.0f / 7.0f);   // link 6
            for (Inst* t : { &plain, &fx })
            {
                t->e->setParameter(t->e, kAmount, 0.6f);
                t->e->setParameter(t->e, kLow, 0.0f);
                t->e->setParameter(t->e, kHigh, logNorm(630.0f, 20.0f, 20000.0f));
            }
            fx.e->setParameter(fx.e, kFx, type / 4.0f);
            fx.e->setParameter(fx.e, kFxTiming, swell ? 1.0f : 0.0f);
            fx.e->setParameter(fx.e, kFxWidth, width);
            fx.e->setParameter(fx.e, kFxDrive, 0.8f);
            fx.e->setParameter(fx.e, kFxTail, tail);   // normalized: 1 = 2 s
            fx.e->setParameter(fx.e, kFxMix, 1.0f);
            double sOn = 0, sOff = 0, sAfter = 0, pOn = 0, fOn = 0; long nOn = 0, nOff = 0, nAfter = 0;
            glow = 0; peak = 0;
            for (long frame = 0; frame < (long)(3 * kSr); frame += kBlock)
            {
                for (int i = 0; i < kBlock; ++i)
                {
                    const double t = (frame + i) / kSr, ph = std::fmod(t, 0.5);
                    ks.l[i] = ks.r[i] = key && ph < 0.12 ? (float)(0.8 * std::exp(-ph * 10) * std::sin(2 * kPi * 60 * t)) : 0.0f;
                    double v = 0; for (int h = 1; h <= 12; ++h) v += std::sin(2 * kPi * 55 * h * t) / h;
                    plain.l[i] = plain.r[i] = fx.l[i] = fx.r[i] = (float)(0.25 * v);
                }
                ks.run(); plain.run(); fx.run();
                glow = std::max(glow, (double)fx.e->getParameter(fx.e, kFxGlow));
                for (int i = 0; i < kBlock; ++i)
                {
                    const double t = (frame + i) / kSr; if (t < 0.5) continue;
                    const double ph = std::fmod(t, 0.5), d = fx.l[i] - plain.l[i];
                    if (!std::isfinite(fx.l[i])) peak = 1e9;
                    peak = std::max(peak, (double)std::fabs(fx.l[i]));
                    if (ph > 0.01 && ph < 0.12) { sOn += d * d; ++nOn; pOn += plain.l[i] * plain.l[i]; fOn += fx.l[i] * fx.l[i]; }
                    else if (ph > 0.40) { sOff += d * d; ++nOff; }
                    if (ph > 0.15 && ph < 0.35) { sAfter += d * d; ++nAfter; }
                }
            }
            onDb = db(std::sqrt(sOn / nOn)); offDb = db(std::sqrt(sOff / nOff));
            if (afterDb) *afterDb = db(std::sqrt(sAfter / nAfter));
            if (keepDb) *keepDb = db(std::sqrt(fOn / nOn)) - db(std::sqrt(pOn / nOn));   // track level on hits, FX vs none
            ks.close(); plain.close(); fx.close();
        };
        for (int type = 1; type <= 4; ++type)
        {
            double on, off, glow, peak;
            runFx(type, 0.0f, false, on, off, glow, peak);
            char what[80];
            std::snprintf(what, sizeof(what), "FX %s, no key: adds nothing", names[type]);
            check(on < -80.0 && off < -80.0, what, on, off);
            double keep = 0;
            runFx(type, 0.0f, true, on, off, glow, peak, false, nullptr, &keep);
            if (type == 2)   // Bloom adds overtones
            {
                std::snprintf(what, sizeof(what), "FX %s: added on hits, not between them", names[type]);
                check(on > -30.0 && on > off + 12.0 && glow > 0.3 && peak < 3.0, what, on, off);
            }
            else             // Drive, Ring, Crush replace the ducked edge: they change it on hits and keep the duck
            {
                std::snprintf(what, sizeof(what), "FX %s: changes the edge on hits, not between", names[type]);
                check(on > -55.0 && on > off + 6.0 && std::fabs(keep) < 3.0 && peak < 3.0, what, on, off);
            }
            std::printf("      glow %.2f  peak %.2f  track level on hits vs no FX %+.2f dB\n", glow, peak, keep);
        }
        // c) Tail: with no key, even Tail 2 s adds nothing; on hits, Tail 1 s keeps the effect going after the hit
        //    (0.40..0.50 s, where Tail 0 has let go) well above Tail 0
        {
            double on, off, glow, peak, off0, off1;
            runFx(1, 1.0f, false, on, off, glow, peak);
            check(on < -80.0 && off < -80.0, "FX Drive, Tail 2 s, no key: adds nothing", on, off);
            runFx(1, 0.0f, true, on, off0, glow, peak);
            runFx(1, 0.5f, true, on, off1, glow, peak);
            check(off1 > off0 + 8.0 && peak < 3.0, "FX Drive: Tail 1 s plays on between hits (dB)", off1, off0);
        }
        // f) Width: Drive on the top edge reaches further into the range at Width 100% than at 0%
        {
            double on0, on1, off, glow, peak;
            runFx(1, 0.0f, true, on0, off, glow, peak);
            runFx(1, 0.0f, true, on1, off, glow, peak, false, nullptr, nullptr, 1.0f);
            check(on1 > on0 + 3.0, "FX Drive: Width 100% works on more than Width 0% (dB)", on1, on0);
        }
        // f2) Width is continuous: the effect's level grows step by step in small moves, never one band's jump at once.
        //     11 settings 0..100%: every step adds something, and no step is more than 45% of the whole range.
        {
            double lv[11], off, glow, peak;
            for (int k = 0; k <= 10; ++k) runFx(1, 0.0f, true, lv[k], off, glow, peak, false, nullptr, nullptr, k / 10.0f);
            double maxStep = 0, minStep = 1e9;
            for (int k = 1; k <= 10; ++k) { maxStep = std::max(maxStep, lv[k] - lv[k - 1]); minStep = std::min(minStep, lv[k] - lv[k - 1]); }
            const double whole = lv[10] - lv[0];
            check(minStep > 0.0 && maxStep < 0.45 * whole, "FX Drive: Width moves smoothly (largest / whole step, dB)", maxStep, whole);
        }
        // i) programs: Kick vs Bass is Amount 70 with no effect; Ring Pump brings its Ring setting; going back to
        //    Kick vs Bass switches the effect off again; Mode and Link stay; parameter 2 is cleared after each
        {
            Inst t; t.open(entry);
            t.e->setParameter(t.e, kMode, 1.0f);
            t.e->setParameter(t.e, kLink, 5.0f / 7.0f);
            auto prog = [&](int i) { t.e->dispatcher(t.e, 2 /* effSetProgram */, 0, i, nullptr, 0); t.run(); };
            auto plain = [&](int id, float max) { return t.e->getParameter(t.e, id) * max; };
            prog(0);
            const bool a0 = std::fabs(plain(kAmount, 100) - 70) < 0.5 && plain(kFx, 4) < 0.5;
            prog(8);                                  // Ring Pump (programs: 7 plain ones, then Gritty Bass, Ring Pump, Bloom Bass)
            const bool a1 = std::lround(plain(kFx, 4)) == 3 && std::lround(plain(kFxEdge, 2)) == 1 &&
                            std::lround(plain(kFxTiming, 1)) == 1 && std::fabs(plain(kFxWidth, 100) - 30) < 0.5 &&
                            std::lround(t.e->getParameter(t.e, 150) * 3) == 2;   // LFO on Width
            const bool keep = std::lround(t.e->getParameter(t.e, kMode)) == 1 && std::fabs(t.e->getParameter(t.e, kLink) - 5.0f / 7.0f) < 0.01;
            const bool clear = t.e->getParameter(t.e, 2) < 0.001f;
            const bool kfRing = std::fabs(plain(kKeyFollow, 100) - 30) < 0.5;
            prog(5);                                  // Full Pump: the whole range alike
            const bool kfPump = std::fabs(plain(kKeyFollow, 100) - 0) < 0.5;
            prog(2);                                  // Vocal Space: only where the voice is
            const bool kfVocal = std::fabs(plain(kKeyFollow, 100) - 75) < 0.5 && plain(kFx, 4) < 0.5;
            prog(0);
            const bool a2 = plain(kFx, 4) < 0.5 && std::lround(plain(kFxTiming, 1)) == 0 &&
                            std::fabs(plain(kKeyFollow, 100) - 50) < 0.5;
            const bool kf = kfRing && kfPump && kfVocal;
            const bool ok = a0 && a1 && a2 && keep && clear && kf;
            std::printf("%s  %-58s %d %d %d keep %d clear %d keyfollow %d%d%d\n", ok ? "PASS" : "FAIL", "Programs: defaults, FX, Key Follow, Mode/Link kept",
                        a0, a1, a2, keep, clear, kfRing, kfPump, kfVocal);
            if (!ok) ++fails;
            t.close();
        }
        // j) FX page knobs: Edge hides with Bloom; Width hides with Bloom and with Edge Zone; both hide on a Key
        {
            enum { kShowEdge = 147, kShowWidth = 148 };
            Inst t; t.open(entry);
            auto at = [&](float fx, float edge, float mode) {
                t.e->setParameter(t.e, kFx, fx); t.e->setParameter(t.e, kFxEdge, edge); t.e->setParameter(t.e, kMode, mode);
                for (int r = 0; r < 20; ++r) t.run();
                return 10 * (int)std::lround(t.e->getParameter(t.e, kShowEdge)) + (int)std::lround(t.e->getParameter(t.e, kShowWidth));
            };
            const int drTop = at(0.25f, 0.0f, 0.0f), drZone = at(0.25f, 1.0f, 0.0f), bloom = at(0.5f, 0.0f, 0.0f),
                      off = at(0.0f, 0.0f, 0.0f), key = at(0.25f, 0.0f, 1.0f);
            const bool ok = drTop == 11 && drZone == 10 && bloom == 0 && off == 11 && key == 0;
            std::printf("%s  %-58s Drive Top %02d, Zone %02d, Bloom %02d, Off %02d, Key %02d\n", ok ? "PASS" : "FAIL",
                        "FX page: Edge / Width shown only where they matter", drTop, drZone, bloom, off, key);
            if (!ok) ++fails;
            t.close();
        }
        // k) LFO on Mix (square, 5 Hz, Depth 100%): on hits it changes the Drive edge against the same setting
        //    without the LFO; with no key it adds nothing (it runs only while the effect plays)
        {
            enum { kLfoT = 150, kLfoS = 151, kLfoR = 152, kLfoD = 153 };
            auto run = [&](bool key, bool lfo) {
                Inst ks, t; ks.open(entry); t.open(entry);
                ks.e->setParameter(ks.e, kMode, 1.0f);
                ks.e->setParameter(ks.e, kLink, 6.0f / 7.0f); t.e->setParameter(t.e, kLink, 6.0f / 7.0f);
                t.e->setParameter(t.e, kAmount, 0.6f);
                t.e->setParameter(t.e, kFx, 0.25f); t.e->setParameter(t.e, kFxDrive, 0.8f); t.e->setParameter(t.e, kFxMix, 0.5f);
                if (lfo)
                {
                    t.e->setParameter(t.e, kLfoT, 1.0f);            // Mix
                    t.e->setParameter(t.e, kLfoS, 4.0f / 5.0f);     // Square
                    t.e->setParameter(t.e, kLfoR, 6.0f / 20.0f);    // 5 Hz
                    t.e->setParameter(t.e, kLfoD, 1.0f);
                }
                std::vector<float> out;
                for (long frame = 0; frame < (long)(2 * kSr); frame += kBlock)
                {
                    for (int i = 0; i < kBlock; ++i)
                    {
                        const double tt = (frame + i) / kSr, ph = std::fmod(tt, 0.5);
                        ks.l[i] = ks.r[i] = key && ph < 0.12 ? (float)(0.8 * std::exp(-ph * 10) * std::sin(2 * kPi * 60 * tt)) : 0.0f;
                        double v = 0; for (int h = 1; h <= 12; ++h) v += std::sin(2 * kPi * 55 * h * tt) / h;
                        t.l[i] = t.r[i] = (float)(0.25 * v);
                    }
                    ks.run(); t.run();
                    out.insert(out.end(), t.l.begin(), t.l.begin() + kBlock);
                }
                ks.close(); t.close();
                return out;
            };
            auto diffDb = [&](const std::vector<float>& a, const std::vector<float>& b) {
                double e = 0; for (size_t i = (size_t)kSr; i < a.size(); ++i) e += (a[i] - b[i]) * (a[i] - b[i]);
                return db(std::sqrt(e / (a.size() - (size_t)kSr)));
            };
            const double withKey = diffDb(run(true, true), run(true, false));
            const double noKey = diffDb(run(false, true), run(false, false));
            check(withKey > -60.0 && noKey < -120.0, "LFO on Mix: changes hits, nothing with no key (dB)", withKey, noKey);
        }
        // m) Sleep: after a silence the banks sleep; when sound returns the output must be exactly what a fresh, never-
        //    sleeping instance gives (sound 1 s, silence 2 s, sound 2 s vs a fresh pair playing the same 2 s), and the
        //    output during the silence must stay silent.
        {
            auto play = [&](Inst& src, Inst& tgt, double t0, double secs, bool sound, std::vector<float>* out) {
                const long blocks = (long)(secs * kSr) / kBlock;
                double peak = 0.0;
                for (long k = 0; k < blocks; ++k)
                {
                    for (int i = 0; i < kBlock; ++i)
                    {
                        const double t = t0 + (k * kBlock + i) / kSr;
                        src.l[i] = src.r[i] = sound && keyOn(t) ? (float)(0.8 * std::sin(2 * kPi * 60.0 * t)) : 0.0f;
                        tgt.l[i] = tgt.r[i] = sound ? (float)(0.4 * std::sin(2 * kPi * 80.0 * t)) : 0.0f;
                    }
                    src.run(); tgt.run();
                    for (int i = 0; i < kBlock; ++i)
                    {
                        peak = std::fmax(peak, std::fabs(tgt.l[i]));
                        if (out) out->push_back(tgt.l[i]);
                    }
                }
                return peak;
            };
            std::vector<float> a, b;
            Inst s1, t1; s1.open(entry); t1.open(entry); s1.e->setParameter(s1.e, kMode, 1.0f);
            play(s1, t1, 0.0, 1.0, true, nullptr);
            play(s1, t1, 0.0, 1.0, false, nullptr);                                 // the filters ring out, then sleep
            const double silentPeak = play(s1, t1, 0.0, 1.0, false, nullptr);      // asleep: silence
            play(s1, t1, 0.0, 2.0, true, &a);
            s1.close(); t1.close();
            Inst s2, t2; s2.open(entry); t2.open(entry); s2.e->setParameter(s2.e, kMode, 1.0f);
            play(s2, t2, 0.0, 2.0, true, &b);
            s2.close(); t2.close();
            double diff = 0.0, ref = 0.0;
            for (size_t i = 0; i < a.size() && i < b.size(); ++i) { diff = std::fmax(diff, std::fabs(a[i] - b[i])); ref = std::fmax(ref, std::fabs(b[i])); }
            const double diffDb = 20.0 * std::log10(diff / ref + 1e-12);
            const bool ok = silentPeak < 1e-6 && diffDb < -80.0;
            std::printf("%s  %-58s silence peak %.1e, after waking vs fresh %.1f dB\n", ok ? "PASS" : "FAIL",
                        "Sleep in silence: wakes exactly like a fresh instance", silentPeak, diffDb);
            if (!ok) ++fails;
        }
        // l) Character and Width say what they do: their texts change with the effect and the edge
        {
            Inst t; t.open(entry);
            auto text = [&](int id) { char b[64] = {}; t.e->dispatcher(t.e, 7 /* effGetParamDisplay */, id, 0, b, 0); return std::string(b); };
            std::string all;
            bool differ = true; std::string prev;
            const char* fxn[] = { "Off", "Drive", "Bloom", "Ring", "Crush" };
            for (int fxi = 0; fxi <= 4; ++fxi)
            {
                t.e->setParameter(t.e, kFx, fxi / 4.0f);
                const std::string c = text(kFxDrive);
                if (fxi > 0 && c == prev) differ = false;
                prev = c;
                all += std::string(fxn[fxi]) + ": " + c + " | ";
            }
            t.e->setParameter(t.e, kFx, 0.25f);
            t.e->setParameter(t.e, kFxEdge, 0.0f); const std::string wTop = text(kFxWidth);
            t.e->setParameter(t.e, kFxEdge, 0.5f); const std::string wBoth = text(kFxWidth);
            // Width's text steps with the bands: it must not change between two values the sound treats alike
            std::string steps;
            t.e->setParameter(t.e, kFxEdge, 0.0f);
            for (int k = 0; k <= 10; ++k) { t.e->setParameter(t.e, kFxWidth, k / 10.0f); steps += text(kFxWidth) + " / "; }
            std::printf("      Width Top 0..100%%: %s\n", steps.c_str());
            const bool ok = differ && wTop.find("Hz") != std::string::npos && wBoth.find("oct") != std::string::npos;
            std::printf("%s  %-58s %sWidth Top %s, Both %s\n", ok ? "PASS" : "FAIL", "Character / Width texts follow the effect",
                        all.c_str(), wTop.c_str(), wBoth.c_str());
            if (!ok) ++fails;
            t.close();
        }
        // h) the cat at rest: with no key it shows the three rest pictures (frames 0..2) in turn, every few seconds
        {
            Inst t; t.open(entry);
            int seen[3] = { 0, 0, 0 }, other = 0;
            for (long frame = 0; frame < (long)(14 * kSr); frame += kBlock)
            {
                for (int i = 0; i < kBlock; ++i) t.l[i] = t.r[i] = (float)(0.2 * std::sin(2 * kPi * 80 * (frame + i) / kSr));
                t.run();
                const int f = (int)std::lround(t.e->getParameter(t.e, 111) * 31);
                if (f <= 2) seen[f] = 1; else ++other;
            }
            const bool ok = seen[0] && seen[1] && seen[2] && other == 0;
            std::printf("%s  %-58s %d %d %d, other frames %d\n", ok ? "PASS" : "FAIL", "Cat at rest: three pictures in turn",
                        seen[0], seen[1], seen[2], other);
            if (!ok) ++fails;
            t.close();
        }
        // g) the FX page sketch: with Drive on the top edge of 20..630 Hz the icon is a strip of 3 slots ending at
        //    High (slots 9..11); it is a Drive frame; on hits it shakes (its frame changes), between hits not; Mix 30%
        //    gives a dimmer frame than Mix 100%.
        {
            enum { kFxIcon0 = 123 };
            Inst ks, t; ks.open(entry); t.open(entry);
            ks.e->setParameter(ks.e, kMode, 1.0f);
            ks.e->setParameter(ks.e, kLink, 3.0f / 7.0f); t.e->setParameter(t.e, kLink, 3.0f / 7.0f);
            t.e->setParameter(t.e, kAmount, 0.6f);
            t.e->setParameter(t.e, kFx, 0.25f);
            t.e->setParameter(t.e, kFxDrive, 0.8f);
            t.e->setParameter(t.e, kFxMix, 1.0f);
            int sizeOn = 0, sizeOff = 0;
            int shown = 0, where = -1, first = 99, frameMin = 999, frameMax = -1, changesOn = 0, last = -1;
            for (long frame = 0; frame < (long)(3 * kSr); frame += kBlock)
            {
                for (int i = 0; i < kBlock; ++i)
                {
                    const double tt = (frame + i) / kSr, ph = std::fmod(tt, 0.5);
                    ks.l[i] = ks.r[i] = ph < 0.12 ? (float)(0.8 * std::exp(-ph * 10) * std::sin(2 * kPi * 60 * tt)) : 0.0f;
                    double v = 0; for (int h = 1; h <= 12; ++h) v += std::sin(2 * kPi * 55 * h * tt) / h;
                    t.l[i] = t.r[i] = (float)(0.25 * v);
                }
                ks.run(); t.run();
                if (frame < (long)kSr) continue;
                int n = 0, f = 0;
                for (int k = 0; k < 24; ++k)
                {
                    const int fr = (int)std::lround(t.e->getParameter(t.e, kFxIcon0 + k) * 216);
                    if (fr) { ++n; where = k; first = std::min(first, k); f = fr; }
                }
                shown = std::max(shown, n);
                if (f) { frameMin = std::min(frameMin, f); frameMax = std::max(frameMax, f); }
                const double ph = std::fmod(frame / kSr, 0.5);
                const int size = f ? ((f - 1) % 9 + 1) / 2 : 0;            // shake size 0..4
                if (ph > 0.02 && ph < 0.10) sizeOn = std::max(sizeOn, size); else if (ph > 0.42) sizeOff = std::max(sizeOff, size);
                if (last >= 0 && f != last && ph < 0.12) ++changesOn;
                last = f;
            }
            // Mix 100%: the brightest Drive frames, 1 + 5 x 9 .. 54
            const bool ok = shown == 3 && first == 9 && where == 11 && frameMin >= 46 && frameMax <= 54 && changesOn > 3 && sizeOn >= 3 && sizeOff < sizeOn;
            std::printf("%s  %-58s slots %d..%d, frames %d..%d, shake size on hits %d, between %d\n", ok ? "PASS" : "FAIL",
                        "FX sketch: Drive strip at High, shakes harder on hits", first, where, frameMin, frameMax, sizeOn, sizeOff);
            if (!ok) ++fails;
            ks.close(); t.close();
        }
        // e) Timing Release ("Release Swell"): the effect is strongest as the cut lets go (0.15..0.35 s after the
        //    hit starts), clearly more than during the hit itself; and still nothing with no key.
        for (int type = 1; type <= 4; ++type)
        {
            double on, off, glow, peak, after = -200;
            char what[80];
            runFx(type, 0.0f, false, on, off, glow, peak, true, &after);
            std::snprintf(what, sizeof(what), "FX %s, Release Swell, no key: adds nothing", names[type]);
            check(on < -80.0 && after < -80.0, what, on, after);
            runFx(type, 0.0f, true, on, off, glow, peak, true, &after);
            std::snprintf(what, sizeof(what), "FX %s, Release Swell: after the hit > on it (after/on)", names[type]);
            check(after > (type == 2 ? -40.0 : -55.0) && after > on + 6.0 && peak < 3.0, what, after, on);
        }
    }

    // 6c. MONITOR: the cut zone is the filter bank's real cut, not the FFT's smear. A dry kick high-passed at 100 Hz
    //     (body 110..180 Hz) cuts a 150 Hz target; the 20..45 Hz columns (no cut there) must show no cut zone, while
    //     the 80..100 Hz ones do. With the FFT's before-minus-after, the 1024-point window smeared it down to 20 Hz.
    {
        struct Biq { double b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
                     double p(double x) { double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; } };
        auto hp = [](double f, double q) { double w = 2 * kPi * f / kSr, c = std::cos(w), a = std::sin(w) / (2 * q), n = 1 + a;
                                           return Biq{ (1 + c) / 2 / n, -(1 + c) / n, (1 + c) / 2 / n, -2 * c / n, (1 - a) / n }; };
        Inst ks, kt; ks.open(entry); kt.open(entry);
        ks.e->setParameter(ks.e, kMode, 1.0f); kt.e->setParameter(kt.e, kMode, 0.0f);
        ks.e->setParameter(ks.e, kLink, 6.0f / 7.0f); kt.e->setParameter(kt.e, kLink, 6.0f / 7.0f);
        kt.e->setParameter(kt.e, kLow, 0.0f); kt.e->setParameter(kt.e, kHigh, logNorm(630.0f, 20.0f, 20000.0f));
        kt.e->setParameter(kt.e, kAmount, 0.7f); kt.e->setParameter(kt.e, kKeyFollow, 1.0f);
        Biq h1 = hp(100.0, 0.5412), h2 = hp(100.0, 1.3066);
        double phase = 0; int lowMint = 0, midMint = 0;
        for (long frame = 0; frame < (long)(3 * kSr); frame += kBlock)
        {
            for (int i = 0; i < kBlock; ++i)
            {
                const double t = (frame + i) / kSr, ph = std::fmod(t, 0.5);
                phase += 2 * kPi * (110 + 70 * std::exp(-ph / 0.03)) / kSr;
                const double k = h2.p(h1.p(0.9 * std::sin(phase) * std::exp(-ph / 0.12)));
                ks.l[i] = ks.r[i] = (float)k;
                kt.l[i] = kt.r[i] = (float)(0.5 * std::sin(2 * kPi * 150.0 * t));
            }
            ks.run(); kt.run();
            if (frame < (long)kSr) continue;
            for (int b = 0; b < 8; ++b)
            {
                const int in = (int)std::lround(kt.e->getParameter(kt.e, 47 + b) * 31);
                const int out = (int)std::lround(kt.e->getParameter(kt.e, 79 + b) * 63);
                const int mint = (in > 0 && out >= 32) ? in - (out - 32) : 0;
                if (b <= 3) lowMint = std::max(lowMint, mint); else if (b >= 6) midMint = std::max(midMint, mint);
            }
        }
        const bool ok = lowMint == 0 && midMint >= 3;
        std::printf("%s  %-58s 20..45 Hz %d steps, 80..100 Hz %d steps\n", ok ? "PASS" : "FAIL",
                    "MONITOR: no cut zone drawn where nothing is cut", lowMint, midMint);
        if (!ok) ++fails;
        ks.close(); kt.close();
    }

    std::printf("\nResult: %s (%d failure%s)\n", fails ? "FAIL" : "PASS", fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
