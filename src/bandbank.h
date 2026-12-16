// bandbank.h - a 12-band Linkwitz-Riley filter bank for Claw Sidechain's spectral sidechain.
//
// SPDX-License-Identifier: MIT
//
// The signal is split into 12 bands, 5/6 octave each, from 20 Hz to 20 kHz, by a binary tree of LR4 crossovers
// (two Butterworth biquads in series). An LR4 low + high pair sums to a 2nd-order allpass, so with "phase
// compensation" on, each branch is also passed through the allpasses of the crossovers in its sibling branch: then
// every band has the same phase, and the 12 bands add up exactly to allpassTotal(input), the input through the
// allpasses of all 11 crossovers (flat magnitude, a gentle phase shift only). That is what makes per-band gains clean:
// all gains 1 = transparent, all gains g = exactly g, one band cut = a smooth dip with no boost anywhere else.
//
// Only the bands that are switched on (setActive) are computed: the caller rebuilds the rest as
// allpassTotal(input) - sum of the active bands, so a narrow Low..High costs much less than the full range.
//
// Cost per channel and sample, all bands on: 11 crossovers x 4 biquads + 22 compensation allpasses (+11 for
// allpassTotal). The key analysis needs no compensation: 44 biquads. The filters run block-wise with their state in
// registers; all channels, and the low and high branch of each crossover, run side by side in the same loop.
//
// Everything is allocated in prepare(); split() and setActive() are realtime safe.

#pragma once

#include "dsp/biquad.h"

#include <cmath>
#include <vector>

namespace moo {

template <int C>   // number of channels, processed together
class BandBank
{
public:
    static constexpr int kBands = 12;
    static constexpr int kMaxChunk = 32;   // split() takes at most this many samples per call
    using Buffers = float[C][kMaxChunk];

    // Edge k (0..kBands) of the bands: band b spans edge(b)..edge(b+1).
    static float edge(int k) { return 20.0f * std::pow(1000.0f, (float)k / (float)kBands); }

    void prepare(double sampleRate, bool phaseCompensation)
    {
        nodes_.clear();
        nodes_.reserve(kBands);   // kBands - 1 nodes: never reallocates while building
        build(sampleRate, 0, kBands, phaseCompensation);
        apTotal_.clear();
        if (phaseCompensation)
            for (int j = 1; j < kBands; ++j) { apTotal_.emplace_back(); apTotal_.back().set(mpc::dsp::BiquadCoeffs::allpass(sampleRate, edge(j))); }
        for (int b = 0; b < kBands; ++b) bandOn_[b] = true;
        for (Node& n : nodes_) n.lowOn = n.highOn = true;
    }

    // Which bands to compute (weight > 0). A branch that comes back on starts from a clean state.
    void setActive(const float* weight)
    {
        for (int b = 0; b < kBands; ++b) bandOn_[b] = weight[b] > 0.0f;
        for (Node& n : nodes_)
        {
            bool lo = false, hi = false;
            for (int b = n.lo; b < n.mid; ++b) lo = lo || bandOn_[b];
            for (int b = n.mid; b < n.hi; ++b) hi = hi || bandOn_[b];
            if (lo && !n.lowOn) { n.lp[0].reset(); n.lp[1].reset(); for (auto& s : n.apLow) s.reset(); }
            if (hi && !n.highOn) { n.hp[0].reset(); n.hp[1].reset(); for (auto& s : n.apHigh) s.reset(); }
            n.lowOn = lo; n.highOn = hi;
        }
    }
    bool bandOn(int b) const { return bandOn_[b]; }

    // The input through the allpasses of all crossovers: what all 12 bands add up to (phase compensated banks only).
    void allpassTotal(Buffers& buf, int n) { for (auto& s : apTotal_) s.process(buf, n); }

    void reset()
    {
        for (Node& n : nodes_)
        {
            for (auto& s : n.lp) s.reset();
            for (auto& s : n.hp) s.reset();
            for (auto& s : n.apLow) s.reset();
            for (auto& s : n.apHigh) s.reset();
        }
        for (auto& s : apTotal_) s.reset();
    }

    // Splits n (<= kMaxChunk) samples of each channel of `in` into out[band][channel][i], for the active bands only.
    void split(const Buffers& in, int n, Buffers* out)
    {
        if (nodes_.empty()) { copy(in, out[0], n); return; }
        if (nodes_[0].lowOn || nodes_[0].highOn) run(0, in, n, out);
    }

private:
    // One biquad (transposed direct form II) for C channels sharing coefficients.
    struct Section
    {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        float z1[C] = {}, z2[C] = {};
        void set(const mpc::dsp::BiquadCoeffs& c) { b0 = c.b0; b1 = c.b1; b2 = c.b2; a1 = c.a1; a2 = c.a2; }
        void reset() { for (int c = 0; c < C; ++c) z1[c] = z2[c] = 0.0f; }
        // All channels in one loop: their recursions are independent, so the CPU overlaps them.
        void process(Buffers& buf, int n)
        {
            float s1[C], s2[C];
            for (int c = 0; c < C; ++c) { s1[c] = z1[c]; s2[c] = z2[c]; }
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < C; ++c)
                {
                    const float in = buf[c][i];
                    const float y = b0 * in + s1[c];
                    s1[c] = b1 * in - a1 * y + s2[c];
                    s2[c] = b2 * in - a2 * y;
                    buf[c][i] = y;
                }
            for (int c = 0; c < C; ++c) { z1[c] = s1[c]; z2[c] = s2[c]; }
        }
    };

    // Two sections on two buffers in one loop (the low and the high branch of a crossover): 2 x C independent
    // recursions side by side. The biquad recursion is latency bound, so this roughly doubles the throughput.
    static void processPair(Section& a, Buffers& ba, Section& b, Buffers& bb, int n)
    {
        float as1[C], as2[C], bs1[C], bs2[C];
        for (int c = 0; c < C; ++c) { as1[c] = a.z1[c]; as2[c] = a.z2[c]; bs1[c] = b.z1[c]; bs2[c] = b.z2[c]; }
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < C; ++c)
            {
                const float xa = ba[c][i], xb = bb[c][i];
                const float ya = a.b0 * xa + as1[c];
                const float yb = b.b0 * xb + bs1[c];
                as1[c] = a.b1 * xa - a.a1 * ya + as2[c];
                bs1[c] = b.b1 * xb - b.a1 * yb + bs2[c];
                as2[c] = a.b2 * xa - a.a2 * ya;
                bs2[c] = b.b2 * xb - b.a2 * yb;
                ba[c][i] = ya;
                bb[c][i] = yb;
            }
        for (int c = 0; c < C; ++c) { a.z1[c] = as1[c]; a.z2[c] = as2[c]; b.z1[c] = bs1[c]; b.z2[c] = bs2[c]; }
    }

    struct Node
    {
        int lo = 0, hi = 0, mid = 0, left = -1, right = -1;   // bands lo..hi-1 split at edge(mid)
        bool lowOn = true, highOn = true;                     // does the low / high branch hold an active band?
        Section lp[2], hp[2];
        std::vector<Section> apLow, apHigh;                   // compensation for the other branch's crossovers
        Buffers low = {}, high = {};
    };
    std::vector<Node> nodes_;
    std::vector<Section> apTotal_;
    bool bandOn_[kBands] = {};

    static void copy(const Buffers& from, Buffers& to, int n)
    {
        for (int c = 0; c < C; ++c) for (int i = 0; i < n; ++i) to[c][i] = from[c][i];
    }

    int build(double sr, int lo, int hi, bool comp)
    {
        if (hi - lo < 2) return -1;
        const int idx = (int)nodes_.size();
        nodes_.emplace_back();
        const int mid = (lo + hi + 1) / 2;
        {
            Node& n = nodes_[(size_t)idx];
            n.lo = lo; n.hi = hi; n.mid = mid;
            const auto lpc = mpc::dsp::BiquadCoeffs::lowpass(sr, edge(mid));
            const auto hpc = mpc::dsp::BiquadCoeffs::highpass(sr, edge(mid));
            for (auto& s : n.lp) s.set(lpc);
            for (auto& s : n.hp) s.set(hpc);
            if (comp)
            {
                for (int j = mid + 1; j < hi; ++j) { n.apLow.emplace_back(); n.apLow.back().set(mpc::dsp::BiquadCoeffs::allpass(sr, edge(j))); }
                for (int j = lo + 1; j < mid; ++j) { n.apHigh.emplace_back(); n.apHigh.back().set(mpc::dsp::BiquadCoeffs::allpass(sr, edge(j))); }
            }
        }
        const int l = build(sr, lo, mid, comp);
        const int r = build(sr, mid, hi, comp);
        nodes_[(size_t)idx].left = l;
        nodes_[(size_t)idx].right = r;
        return idx;
    }

    void run(int idx, const Buffers& in, int n, Buffers* out)
    {
        Node& nd = nodes_[(size_t)idx];
        if (nd.lowOn && nd.highOn)
        {
            copy(in, nd.low, n);
            copy(in, nd.high, n);
            processPair(nd.lp[0], nd.low, nd.hp[0], nd.high, n);
            processPair(nd.lp[1], nd.low, nd.hp[1], nd.high, n);
            const size_t nl = nd.apLow.size(), nh = nd.apHigh.size(), both = nl < nh ? nl : nh;
            for (size_t k = 0; k < both; ++k) processPair(nd.apLow[k], nd.low, nd.apHigh[k], nd.high, n);
            for (size_t k = both; k < nl; ++k) nd.apLow[k].process(nd.low, n);
            for (size_t k = both; k < nh; ++k) nd.apHigh[k].process(nd.high, n);
        }
        else if (nd.lowOn)
        {
            copy(in, nd.low, n);
            nd.lp[0].process(nd.low, n); nd.lp[1].process(nd.low, n);
            for (auto& s : nd.apLow) s.process(nd.low, n);
        }
        else
        {
            copy(in, nd.high, n);
            nd.hp[0].process(nd.high, n); nd.hp[1].process(nd.high, n);
            for (auto& s : nd.apHigh) s.process(nd.high, n);
        }
        if (nd.lowOn) { if (nd.left >= 0) run(nd.left, nd.low, n, out); else copy(nd.low, out[nd.lo], n); }
        if (nd.highOn) { if (nd.right >= 0) run(nd.right, nd.high, n, out); else copy(nd.high, out[nd.mid], n); }
    }
};

} // namespace moo
