// spectrum.h - a small FFT band analyzer for the on-screen spectrum of Moo Mother Ducker Pro.
//
// SPDX-License-Identifier: MIT
//
// Takes the newest kN samples of a signal (Hann window, radix-2 FFT) and returns the level of each of
// kBands log-spaced bands from 20 Hz to 20 kHz in dB, with a +3 dB/octave tilt around 1 kHz so typical music
// (which falls ~3 dB/oct) reads roughly flat. A full-scale sine in a band reads 0 dB before the tilt.
//
// Cost: one 1024-point complex FFT (10 passes of 512 butterflies) per analysis. The plugin runs 5 passes per
// audio block, so no block carries a whole FFT; it never works per sample. Memory is allocated in prepare() only.

#ifndef MOO_SPECTRUM_H
#define MOO_SPECTRUM_H

#include <cmath>
#include <vector>

namespace moo {

class SpectrumAnalyzer
{
public:
    static constexpr int kN = 1024;   // 23 ms at 44.1 kHz: short, so the picture follows the sound in time
    static constexpr int kBands = 32;   // 1/3.2 octave each
    static constexpr float kFLo = 20.0f, kFHi = 20000.0f;

    // Centre frequency of band b (geometric mean of its edges).
    static float bandCentre(int b)
    {
        return kFLo * std::pow(kFHi / kFLo, ((float)b + 0.5f) / (float)kBands);
    }

    void prepare(double sampleRate)
    {
        const double kPi = 3.14159265358979323846;
        window_.resize(kN); re_.resize(kN); im_.resize(kN); bitrev_.resize(kN);
        cos_.resize(kN / 2); sin_.resize(kN / 2);
        for (int i = 0; i < kN; ++i) window_[(size_t)i] = (float)(0.5 - 0.5 * std::cos(2.0 * kPi * i / (kN - 1)));
        int bits = 0; while ((1 << bits) < kN) ++bits;
        for (int i = 0; i < kN; ++i)
        {
            int r = 0;
            for (int b = 0; b < bits; ++b) if (i & (1 << b)) r |= 1 << (bits - 1 - b);
            bitrev_[(size_t)i] = r;
        }
        for (int i = 0; i < kN / 2; ++i)
        {
            cos_[(size_t)i] = (float)std::cos(2.0 * kPi * i / kN);
            sin_[(size_t)i] = (float)-std::sin(2.0 * kPi * i / kN);
        }
        const double df = sampleRate / kN;
        for (int b = 0; b < kBands; ++b)
        {
            const double f0 = kFLo * std::pow(kFHi / kFLo, (double)b / kBands);
            const double f1 = kFLo * std::pow(kFHi / kFLo, (double)(b + 1) / kBands);
            int lo = (int)std::ceil(f0 / df), hi = (int)std::ceil(f1 / df);
            if (lo < 1) lo = 1;
            if (hi > kN / 2) hi = kN / 2;
            binLo_[b] = lo; binHi_[b] = hi;
            // A band narrower than the bin spacing (the lows) holds no bin: read it between the two nearest bins
            // at its centre frequency instead, so neighbouring low bands do not all copy the same bin.
            const double pos = std::fmax(1.0, std::fmin(bandCentre(b) / df, kN / 2 - 1.001));
            interpK_[b] = hi <= lo ? (int)pos : -1;
            interpT_[b] = (float)(pos - std::floor(pos));
            tilt_[b] = 3.0f * std::log2(bandCentre(b) / 1000.0f);
        }
        // Hann: coherent gain 0.5 (a sine of amplitude A peaks at A*N/4), noise bandwidth 1.5 bins.
        norm_ = 1.0f / ((float)(kN / 4) * (float)(kN / 4) * 1.5f);
    }

    bool ready() const { return !re_.empty(); }

    // Incremental use, so one FFT is spread over several audio blocks:
    //   load(get)      copies + windows the newest kN samples (get(i): sample i, 0 = oldest)
    //   step(stages)   runs that many of the log2(kN) butterfly passes; returns true when the FFT is complete
    //   bands(outDb)   kBands levels in dB
    template <class Get>
    void load(Get get)
    {
        for (int i = 0; i < kN; ++i)
        {
            const int j = bitrev_[(size_t)i];
            re_[(size_t)j] = get(i) * window_[(size_t)i];
            im_[(size_t)j] = 0.0f;
        }
        len_ = 2;
    }

    bool step(int stages)
    {
        for (; stages > 0 && len_ <= kN; --stages, len_ <<= 1)
        {
            const int half = len_ >> 1, stride = kN / len_;
            for (int s = 0; s < kN; s += len_)
                for (int k = 0; k < half; ++k)
                {
                    const float wr = cos_[(size_t)(k * stride)], wi = sin_[(size_t)(k * stride)];
                    const size_t a = (size_t)(s + k), b = (size_t)(s + k + half);
                    const float tr = re_[b] * wr - im_[b] * wi;
                    const float ti = re_[b] * wi + im_[b] * wr;
                    re_[b] = re_[a] - tr; im_[b] = im_[a] - ti;
                    re_[a] += tr;         im_[a] += ti;
                }
        }
        return len_ > kN;
    }

    void bands(float* outDb) const
    {
        for (int b = 0; b < kBands; ++b)
        {
            float p = 0.0f;
            if (interpK_[b] >= 0)
            {
                const size_t k = (size_t)interpK_[b];
                const float p0 = re_[k] * re_[k] + im_[k] * im_[k], p1 = re_[k + 1] * re_[k + 1] + im_[k + 1] * im_[k + 1];
                p = 1.5f * (p0 + (p1 - p0) * interpT_[b]);   // x1.5: one bin of a Hann-windowed sine, scaled like a sum
            }
            else
                for (int k = binLo_[b]; k < binHi_[b]; ++k) p += re_[(size_t)k] * re_[(size_t)k] + im_[(size_t)k] * im_[(size_t)k];
            outDb[b] = 10.0f * std::log10(p * norm_ + 1.0e-12f) + tilt_[b];
        }
    }

private:
    std::vector<float> window_, re_, im_, cos_, sin_;
    std::vector<int> bitrev_;
    int binLo_[kBands] = {}, binHi_[kBands] = {}, interpK_[kBands] = {};
    float interpT_[kBands] = {};
    float tilt_[kBands] = {};
    float norm_ = 1.0f;
    int len_ = kN * 2;
};

} // namespace moo

#endif
