// Ducker Pro - band-limited "spacer" ducker for the MPC, by Moo.
//
// SPDX-License-Identifier: MIT
//
// ---------------------------------------------------------------------------
// The idea
// ---------------------------------------------------------------------------
// The MPC gives an insert effect exactly two inputs: there is no sidechain bus.
// So the plugin is used TWICE, as two instances of the same plugin:
//
//   track with the KEY sound (kick, vocal...)   -> Ducker Pro, Mode = Source
//   track that should MAKE ROOM (bass, pad...)   -> Ducker Pro, Mode = Target
//
// Both instances run inside the same MPC process and share one small piece of
// memory (the "link"). The Source instance copies its audio (mono) into a ring
// buffer of link 1..8; the Target instance with the same Link number reads it
// and uses it as the sidechain. Several pairs can run at once on different links.
//
// Target signal flow (one band, a dynamic EQ that only cuts):
//
//   key (from the link) -> HP@Low -> LP@High -> envelope (Attack/Release)
//                       -> dB over Threshold x Amount, limited to Max Cut = gain reduction
//
//   own input -> LR4 crossover @Low  -> LOW  ---------------- allpass@High --+
//                                   -> REST -> LR4 @High -> MID x reduction -+-> Output
//                                                        -> HIGH -----------+
//
// Linkwitz-Riley crossovers sum back flat, so with no reduction the Target is
// transparent (only a gentle phase shift). With reduction only the Low..High
// band of the target is pushed down, exactly where the key sound lives.
//
// Visual feedback on the MPC screen: the band is drawn by pictures that follow
// Low and High; "Key Level", "Reduction" and "Status" are read-only meter
// parameters the plugin updates itself 25 times a second (switch "Meters" Off
// if your MPC ever records them as automation).
//
// Live spectrum (page SPECTRUM): 25 times a second the plugin copies the newest
// 1024 samples of the key, its input and its output at the same moment and runs
// an FFT of each (spread over a few audio blocks) and publishes 16 log bands of each as read-only
// parameters "Key n", "In n", "Out n" (32 bands). Each band column on screen is
// a picture that follows its parameter. A Target shows what the key does to it:
// inside Low..High a lit bar (after ducking) under a red zone up to the level
// before ducking; outside the band the track as it is. A Source shows its own
// sound as green key lines.
//
// Rules this file follows: nothing allocates, locks or does I/O in process();
// coefficients are recomputed per block, never per sample; parameter 0
// (Output) has no side effects.

#include "mpc_plugin.h"
#include "dsp/math.h"
#include "dsp/biquad.h"
#include "spectrum.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>

using namespace mpc::dsp;

namespace {

// ---------------------------------------------------------------------------
// Parameters. Order and ids are permanent (saved in projects): append only.
// Programs (presets) cover only kOutput..kListen, so choosing a preset never
// changes an instance's Mode, Link or Meters.
// ---------------------------------------------------------------------------
enum ParamIndex
{
    kOutput = 0,   // dB, output level of this track (harmless parameter 0)
    kAmount,       // %, how hard the key pushes the band down
    kMaxCut,       // dB, the deepest the band is ever cut
    kThreshold,    // dB, key level (in band) where ducking starts
    kLow,          // Hz, lower edge of the ducked band
    kHigh,         // Hz, upper edge of the ducked band
    kAttack,       // ms
    kRelease,      // ms
    kListen,       // Off / Band (hear only the ducked band) / Key (hear the filtered key)
    kProgramParams,               // ---- programs stop here ----
    kMode = kProgramParams,       // Target / Source
    kLink,         // 1..8: Source and Target with the same number are a pair
    kMeters,       // Off / On: update the read-only meters below
    kKeyLevel,     // meter: dB, key level in the band (Target) or input level (Source)
    kReduction,    // meter: dB of cut right now
    kStatus,       // meter: No Source / Linked / Sending / Link Busy
    // Spectrum read-outs, 32 bands each, level steps 0..31 (0 = nothing drawn):
    kSpecKey0,                                            // "Key n": Source only, its own sound (green lines)
    kSpecIn0  = kSpecKey0 + moo::SpectrumAnalyzer::kBands, // "In n": Target, inside Low..High only: level BEFORE ducking
                                                           //   (top of the red "cut" zone); 0 outside the band
    kSpecOut0 = kSpecIn0  + moo::SpectrumAnalyzer::kBands, // "Out n": Target: inside the band the level AFTER ducking
                                                           //   + 32 (lit bar); outside it the level as it is (grey bar)
    kNumParams = kSpecOut0 + moo::SpectrumAnalyzer::kBands
};

enum Mode   { kModeTarget = 0, kModeSource = 1 };
enum Listen { kListenOff = 0, kListenBand = 1, kListenKey = 2 };
enum Status { kStatusNoSource = 0, kStatusLinked = 1, kStatusSending = 2, kStatusBusy = 3 };

constexpr float kMeterFloorDb  = -60.0f;
constexpr float kMeterMaxCutDb = 24.0f;

constexpr int   kSpecBands  = moo::SpectrumAnalyzer::kBands;
constexpr int   kSpecLevels = 32;         // level steps per band column (0 = nothing drawn)
constexpr float kSpecTopDb  = 0.0f;       // level of the top step (after the +3 dB/oct tilt)
constexpr float kSpecStepDb = 2.0f;       // dB per step: 31 steps = 62 dB
constexpr double kMeterRate = 25.0;       // screen updates per second (meters and spectrum)

// ---------------------------------------------------------------------------
// The shared link: lives once per loaded library, i.e. once per MPC process,
// and is shared by every instance of this plugin.
// One writer (the Source that owns the link), any number of readers.
// ---------------------------------------------------------------------------
constexpr int      kNumLinks = 8;
constexpr uint32_t kRingSize = 8192;               // power of two, >> the largest block (512)
constexpr uint32_t kRingMask = kRingSize - 1;

struct Link
{
    std::atomic<uint32_t> writePos{0};             // total samples written (wraps; only differences matter)
    std::atomic<const void*> owner{nullptr};       // the Source instance writing this link
    float ring[kRingSize] = {};
};

Link g_links[kNumLinks];

// Linkwitz-Riley 4th order = two identical Butterworth biquads in series.
struct LR4
{
    Biquad a, b;
    void setCoeffs(const BiquadCoeffs& c) { a.setCoeffs(c); b.setCoeffs(c); }
    float process(float x) { return b.process(a.process(x)); }
    void reset() { a.reset(); b.reset(); }
};

// One channel of the 3-band split.
struct Splitter
{
    LR4 lowLP, lowHP, highLP, highHP;
    Biquad lowAP;   // keeps the low band in phase with mid + high

    void reset() { lowLP.reset(); lowHP.reset(); highLP.reset(); highHP.reset(); lowAP.reset(); }
};

} // namespace

class DuckerPro : public mpc::Plugin
{
public:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i;
        i.name = "Ducker Pro";
        i.vendor = "Moo";
        i.uniqueId = MPC_FOURCC('M', 'N', 'C', 'u');   // == "uid" in plugin.json
        i.version = 1000;
        i.isInstrument = false;
        i.numInputs = 2;
        i.numOutputs = 2;
        i.tailSamples = 1;
        return i;
    }

    DuckerPro() : mpc::Plugin(makeInfo())
    {
        using namespace mpc;
        addParam(floatParam("output",  "Output",    -24.0f, 12.0f, 0.0f, "dB", 1));
        addParam(floatParam("amount",  "Amount",      0.0f, 100.0f, 80.0f, "%", 0));
        addParam(floatParam("maxcut",  "Max Cut",     0.0f, kMeterMaxCutDb, 12.0f, "dB", 1));
        addParam(floatParam("thresh",  "Threshold", -60.0f, 0.0f, -36.0f, "dB", 1));
        addParam(logParam  ("low",     "Low",        20.0f, 20000.0f, 20.0f, "Hz", 0));
        addParam(logParam  ("high",    "High",       20.0f, 20000.0f, 630.0f, "Hz", 0));
        addParam(logParam  ("attack",  "Attack",      0.5f, 100.0f, 1.0f, "ms", 1));
        addParam(logParam  ("release", "Release",    10.0f, 1000.0f, 110.0f, "ms", 0));
        addParam(choiceParam("listen", "Listen", {"Off", "Band", "Key"}, kListenOff));
        addParam(choiceParam("mode",   "Mode",   {"Target", "Source"}, kModeTarget));
        addParam(intParam  ("link",    "Link",        1, kNumLinks, 1));
        addParam(choiceParam("meters", "Meters", {"Off", "On"}, 1));
        addParam(floatParam("keylvl",  "Key Level", kMeterFloorDb, 0.0f, kMeterFloorDb, "dB", 1));
        addParam(floatParam("gr",      "Reduction",   0.0f, kMeterMaxCutDb, 0.0f, "dB", 1));
        addParam(choiceParam("status", "Status", {"No Source", "Linked", "Sending", "Link Busy"}, kStatusNoSource));
        // Spectrum read-outs (appended; the plugin writes them, the screen follows them).
        const char* groups[3][2] = { {"sk", "Key"}, {"si", "In"}, {"so", "Out"} };
        for (int g = 0; g < 3; ++g)
            for (int b = 0; b < kSpecBands; ++b)
            {
                char id[16], name[16];
                std::snprintf(id, sizeof(id), "%s%d", groups[g][0], b + 1);
                std::snprintf(name, sizeof(name), "%s %d", groups[g][1], b + 1);
                addParam(intParam(id, name, 0, g == 2 ? 2 * kSpecLevels - 1 : kSpecLevels - 1, 0));
            }
        if (numParams() != kNumParams) mpc::log("DuckerPro: parameter count mismatch");
        analyzer_.prepare(44100.0);   // real rate in prepare(); allocated here too so process() never sees empty rings
        ringIn_.assign(moo::SpectrumAnalyzer::kN, 0.0f);
        ringOut_.assign(moo::SpectrumAnalyzer::kN, 0.0f);
        snapKey_.assign(moo::SpectrumAnalyzer::kN, 0.0f);
        snapIn_.assign(moo::SpectrumAnalyzer::kN, 0.0f);
        snapOut_.assign(moo::SpectrumAnalyzer::kN, 0.0f);

        // Built-in programs: Output..Listen only (see enum). Unlisted values = defaults.
        auto program = [this](const char* name, std::initializer_list<std::pair<int, float>> overrides)
        {
            std::vector<float> v((size_t)kProgramParams);
            for (int i = 0; i < kProgramParams; ++i) v[(size_t)i] = param(i).def;
            for (const auto& o : overrides) v[(size_t)o.first] = o.second;
            addProgram(name, std::move(v));
        };
        // Program 0 is what the MPC selects when the plugin is inserted, so it equals the parameter defaults.
        program("Kick vs Bass", {});   // from the very bottom (20 Hz) to the middle of the range (630 Hz)
        program("Make Room",    {{kAmount, 60}, {kMaxCut, 12}, {kThreshold, -36}, {kLow, 60}, {kHigh, 4000},
                                 {kAttack, 5}, {kRelease, 150}});
        program("Vocal Space",  {{kAmount, 50}, {kMaxCut, 6}, {kThreshold, -42}, {kLow, 250}, {kHigh, 5000},
                                 {kAttack, 10}, {kRelease, 220}});
        program("Snare Pocket", {{kAmount, 70}, {kMaxCut, 9}, {kThreshold, -36}, {kLow, 150}, {kHigh, 3500},
                                 {kAttack, 2}, {kRelease, 140}});
        program("Hat Hole",     {{kAmount, 60}, {kMaxCut, 8}, {kThreshold, -45}, {kLow, 5000}, {kHigh, 16000},
                                 {kAttack, 0.5f}, {kRelease, 60}});
        program("Full Pump",    {{kAmount, 100}, {kMaxCut, 24}, {kThreshold, -30}, {kLow, 20}, {kHigh, 20000},
                                 {kAttack, 2}, {kRelease, 250}});
        program("Gentle Glue",  {{kAmount, 35}, {kMaxCut, 4}, {kThreshold, -40}, {kLow, 80}, {kHigh, 8000},
                                 {kAttack, 15}, {kRelease, 300}});
    }

    ~DuckerPro() override { releaseLink(); }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sampleRate_ = sampleRate;
        lowHz_ = -1.0f; highHz_ = -1.0f;   // force coefficient update
        meterInterval_ = (int)(sampleRate / kMeterRate);
        analyzer_.prepare(sampleRate);
        ringIn_.assign(moo::SpectrumAnalyzer::kN, 0.0f);
        ringOut_.assign(moo::SpectrumAnalyzer::kN, 0.0f);
        snapKey_.assign(moo::SpectrumAnalyzer::kN, 0.0f);
        snapIn_.assign(moo::SpectrumAnalyzer::kN, 0.0f);
        snapOut_.assign(moo::SpectrumAnalyzer::kN, 0.0f);
    }

    void reset() override
    {
        // The SDK calls reset() on the audio thread after a program change or a state load. Its setProgram() sets
        // the values but does not tell the host, so the knobs on screen would stay where they were: tell it here.
        notifyKnobsPending_ = true;
        for (Splitter& s : split_) s.reset();
        keyHP_.reset(); keyLP_.reset();
        env_ = 0.0f;
        gain_ = 1.0f;
        outGain_ = dbToGain(get(kOutput));
        lastSeenPos_ = 0xFFFFFFFFu;
        staleSamples_ = 1 << 30;
        busySamples_ = 0;
        meterCount_ = 0; meterKeyPeak_ = 0.0f; meterGrMax_ = 0.0f;
        std::fill(ringIn_.begin(), ringIn_.end(), 0.0f);
        std::fill(ringOut_.begin(), ringOut_.end(), 0.0f);
        specStage_ = 0;
        for (int b = 0; b < kSpecBands; ++b) dbKey_[b] = dbIn_[b] = dbOut_[b] = -200.0f;
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int n = ctx.numFrames;
        const float* inL = ctx.inputs[0];
        const float* inR = ctx.numInputs > 1 ? ctx.inputs[1] : ctx.inputs[0];
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];

        if (notifyKnobsPending_)
        {
            notifyKnobsPending_ = false;
            for (int i = 0; i <= kMeters; ++i) notifyHostParameterChanged(i);   // the user-facing parameters
            requestDisplayUpdate();
        }

        const int mode = getInt(kMode);
        const int link = mpc::clamp(getInt(kLink), 1, kNumLinks) - 1;
        if (mode != lastMode_ || link != lastLink_) { releaseLink(); lastMode_ = mode; lastLink_ = link; staleSamples_ = 1 << 30; }

        const float outTarget = dbToGain(get(kOutput));
        const float outStep = (outTarget - outGain_) / (float)(n > 0 ? n : 1);

        if (mode == kModeSource)
        {
            processSource(g_links[link], inL, inR, outL, outR, n, outStep);
            return;
        }
        processTarget(g_links[link], inL, inR, outL, outR, n, outStep);
    }

    bool formatValue(int index, float plain, std::string& out) override
    {
        char buf[32];
        if (index == kReduction) { std::snprintf(buf, sizeof(buf), plain < 0.05f ? "0.0" : "-%.1f", (double)plain); out = buf; return true; }
        if (index == kKeyLevel && plain <= kMeterFloorDb + 0.05f) { out = "-inf"; return true; }
        if ((index == kLow || index == kHigh) && plain >= 1000.0f)
        {
            std::snprintf(buf, sizeof(buf), plain >= 10000.0f ? "%.1fk" : "%.2fk", (double)(plain * 0.001f)); out = buf; return true;
        }
        return false;
    }

private:
    // ---------------------------------------------------------------- Source
    void processSource(Link& L, const float* inL, const float* inR, float* outL, float* outR, int n, float outStep)
    {
        // Claim the link if it is free, or if its owner has stopped writing for ~0.5 s.
        const void* owner = L.owner.load(std::memory_order_acquire);
        bool own = (owner == this);
        if (!own)
        {
            const uint32_t pos = L.writePos.load(std::memory_order_acquire);
            if (owner != nullptr && pos == lastSeenPos_) busySamples_ += n; else busySamples_ = 0;
            lastSeenPos_ = pos;
            if (owner == nullptr || busySamples_ > (int)(0.5 * sampleRate_))
                own = L.owner.compare_exchange_strong(owner, this, std::memory_order_acq_rel);
        }

        float peak = 0.0f;
        if (own)
        {
            uint32_t w = L.writePos.load(std::memory_order_relaxed);
            for (int i = 0; i < n; ++i)
            {
                const float l = inL[i], r = inR[i];
                const float m = 0.5f * (l + r);
                L.ring[(w + (uint32_t)i) & kRingMask] = m;
                ringIn_[(ringPos_ + (uint32_t)i) & kSpecMask] = m;
                peak = std::fmax(peak, std::fabs(m));
                outGain_ += outStep;
                outL[i] = l * outGain_;
                outR[i] = r * outGain_;
            }
            L.writePos.store(w + (uint32_t)n, std::memory_order_release);
        }
        else
        {
            for (int i = 0; i < n; ++i)
            {
                const float l = inL[i], r = inR[i];
                peak = std::fmax(peak, std::fabs(0.5f * (l + r)));
                ringIn_[(ringPos_ + (uint32_t)i) & kSpecMask] = 0.5f * (l + r);
                outGain_ += outStep;
                outL[i] = l * outGain_;
                outR[i] = r * outGain_;
            }
        }
        ringPos_ += (uint32_t)n;
        updateMeters(n, peak, 0.0f, own ? kStatusSending : kStatusBusy);
        spectrumStep(nullptr, true);
    }

    // ---------------------------------------------------------------- Target
    void processTarget(Link& L, const float* inL, const float* inR, float* outL, float* outR, int n, float outStep)
    {
        updateCoefficients();

        // Is a Source feeding this link? Its write position must keep moving.
        const void* owner = L.owner.load(std::memory_order_acquire);
        const uint32_t pos = L.writePos.load(std::memory_order_acquire);
        if (pos == lastSeenPos_) staleSamples_ = std::min(staleSamples_ + n, 1 << 30); else staleSamples_ = 0;
        lastSeenPos_ = pos;
        const bool linked = owner != nullptr && owner != this && staleSamples_ < (int)(0.25 * sampleRate_);
        const uint32_t start = pos - (uint32_t)n;   // the newest n key samples

        const float amount = get(kAmount) * 0.01f;
        const float maxCut = get(kMaxCut);
        const float thresh = get(kThreshold);
        const float att = 1.0f - std::exp(-1.0f / (0.001f * get(kAttack) * (float)sampleRate_));
        const float rel = 1.0f - std::exp(-1.0f / (0.001f * get(kRelease) * (float)sampleRate_));
        const int listen = getInt(kListen);

        float keyPeak = 0.0f, grMax = 0.0f;
        constexpr int kChunk = 16;   // gain is computed in dB every 16 samples and ramped in between
        for (int c0 = 0; c0 < n; c0 += kChunk)
        {
            const int c1 = std::min(n, c0 + kChunk);
            float keyBuf[kChunk];
            for (int i = c0; i < c1; ++i)
            {
                const float k = linked ? L.ring[(start + (uint32_t)i) & kRingMask] : 0.0f;
                const float kb = keyLP_.process(keyHP_.process(k));
                keyBuf[i - c0] = kb;
                const float a = std::fabs(kb);
                keyPeak = std::fmax(keyPeak, a);
                env_ += (a > env_ ? att : rel) * (a - env_);
            }
            env_ = flushDenormal(env_);

            const float envDb = gainToDb(env_, -120.0f);
            const float grDb = mpc::clamp((envDb - thresh) * amount, 0.0f, maxCut);
            grMax = std::fmax(grMax, grDb);
            const float gTarget = dbToGain(-grDb);
            const float gStep = (gTarget - gain_) / (float)(c1 - c0);

            for (int i = c0; i < c1; ++i)
            {
                gain_ += gStep;
                outGain_ += outStep;
                const float x[2] = { inL[i], inR[i] };
                float y[2];
                for (int ch = 0; ch < 2; ++ch)
                {
                    Splitter& s = split_[ch];
                    const float low  = s.lowAP.process(s.lowLP.process(x[ch]));
                    const float rest = s.lowHP.process(x[ch]);
                    const float mid  = s.highLP.process(rest);
                    const float high = s.highHP.process(rest);
                    if (listen == kListenBand)     y[ch] = mid * gain_;
                    else if (listen == kListenKey) y[ch] = keyBuf[i - c0];
                    else                           y[ch] = low + mid * gain_ + high;
                }
                outL[i] = y[0] * outGain_;
                outR[i] = y[1] * outGain_;
                const uint32_t rp = (ringPos_ + (uint32_t)i) & kSpecMask;
                ringIn_[rp] = 0.5f * (x[0] + x[1]);
                ringOut_[rp] = 0.5f * (outL[i] + outR[i]);
            }
        }
        ringPos_ += (uint32_t)n;
        updateMeters(n, keyPeak, grMax, linked ? kStatusLinked : kStatusNoSource);
        spectrumStep(linked ? &L : nullptr, false);
    }

    // Recompute filters when Low/High move (glided per block so sweeps do not click).
    void updateCoefficients()
    {
        const float sr = (float)sampleRate_;
        float lo = mpc::clamp(get(kLow), 20.0f, 0.45f * sr);
        float hi = mpc::clamp(get(kHigh), 20.0f, 0.45f * sr);
        if (hi < lo * 1.26f) hi = std::fmin(lo * 1.26f, 0.45f * sr);   // keep the band at least 1/3 octave wide
        if (lo > hi / 1.26f) lo = hi / 1.26f;

        if (lowHz_ < 0.0f) { lowHz_ = lo; highHz_ = hi; }
        else
        {
            lowHz_ *= std::pow(lo / lowHz_, 0.35f);    // glide in the log domain
            highHz_ *= std::pow(hi / highHz_, 0.35f);
            if (std::fabs(lowHz_ / lo - 1.0f) < 0.002f) lowHz_ = lo;
            if (std::fabs(highHz_ / hi - 1.0f) < 0.002f) highHz_ = hi;
        }
        if (lowHz_ == coefLow_ && highHz_ == coefHigh_) return;
        coefLow_ = lowHz_; coefHigh_ = highHz_;

        const BiquadCoeffs lp1 = BiquadCoeffs::lowpass(sampleRate_, lowHz_);
        const BiquadCoeffs hp1 = BiquadCoeffs::highpass(sampleRate_, lowHz_);
        const BiquadCoeffs lp2 = BiquadCoeffs::lowpass(sampleRate_, highHz_);
        const BiquadCoeffs hp2 = BiquadCoeffs::highpass(sampleRate_, highHz_);
        const BiquadCoeffs ap2 = BiquadCoeffs::allpass(sampleRate_, highHz_);
        for (Splitter& s : split_)
        {
            s.lowLP.setCoeffs(lp1); s.lowHP.setCoeffs(hp1);
            s.highLP.setCoeffs(lp2); s.highHP.setCoeffs(hp2);
            s.lowAP.setCoeffs(ap2);
        }
        keyHP_.setCoeffs(hp1);
        keyLP_.setCoeffs(lp2);
    }

    // Meters: collect peaks for ~1/15 s, then publish them as parameter values the
    // screen pictures follow. Only changes big enough to move a picture are sent.
    void updateMeters(int n, float keyPeak, float grDb, int status)
    {
        meterKeyPeak_ = std::fmax(meterKeyPeak_, keyPeak);
        meterGrMax_ = std::fmax(meterGrMax_, grDb);
        meterCount_ += n;
        if (meterCount_ < meterInterval_) return;

        const float keyDb = mpc::clamp(gainToDb(meterKeyPeak_, kMeterFloorDb), kMeterFloorDb, 0.0f);
        const float gr = mpc::clamp(meterGrMax_, 0.0f, kMeterMaxCutDb);
        meterCount_ = 0; meterKeyPeak_ = 0.0f; meterGrMax_ = 0.0f;

        publish(kKeyLevel, keyDb, 1.0f / 48.0f);
        publish(kReduction, gr, 1.0f / 48.0f);
        publish(kStatus, (float)status, 0.01f);
        if (getInt(kMeters) == 1 && analyzer_.ready() && specStage_ == 0) specStage_ = 1;   // start a spectrum update
    }

    // Spectrum, kMeterRate times a second. The newest kN samples of the key, the input and the output are copied
    // at the SAME moment (stage 1), so the three pictures show the same instant; then three FFTs run, 5 butterfly
    // passes per audio block, and all 48 columns are published together. No smoothing or fall-off: a column shows
    // exactly what was in the last ~23 ms window, so silence shows as nothing.
    // Stages: 0 idle, 1 snapshot + load key, 2 key FFT, 3 input FFT, 4 output FFT, then publish.
    void spectrumStep(const Link* key, bool sourceMode)
    {
        if (specStage_ == 0) return;
        constexpr uint32_t N = (uint32_t)moo::SpectrumAnalyzer::kN;
        constexpr int kPassesPerBlock = 5;
        if (specStage_ == 1)
        {
            const uint32_t pos = ringPos_;
            for (uint32_t i = 0; i < N; ++i)
            {
                snapIn_[i] = ringIn_[(pos - N + i) & kSpecMask];
                snapOut_[i] = ringOut_[(pos - N + i) & kSpecMask];
            }
            if (sourceMode) std::copy(snapIn_.begin(), snapIn_.end(), snapKey_.begin());   // a Source shows its own sound
            else if (key)
            {
                const uint32_t kp = key->writePos.load(std::memory_order_acquire);
                for (uint32_t i = 0; i < N; ++i) snapKey_[i] = key->ring[(kp - N + i) & kRingMask];
            }
            else std::fill(snapKey_.begin(), snapKey_.end(), 0.0f);
            analyzer_.load([&](int i) { return snapKey_[(size_t)i]; });
            specStage_ = 2;
            return;
        }
        if (!analyzer_.step(kPassesPerBlock)) return;
        if (specStage_ == 2)
        {
            analyzer_.bands(dbKey_);
            if (!sourceMode) { analyzer_.load([&](int i) { return snapIn_[(size_t)i]; }); specStage_ = 3; return; }
            for (int b = 0; b < kSpecBands; ++b) dbIn_[b] = dbOut_[b] = -200.0f;
        }
        else if (specStage_ == 3)
        {
            analyzer_.bands(dbIn_);
            analyzer_.load([&](int i) { return snapOut_[(size_t)i]; });
            specStage_ = 4;
            return;
        }
        else analyzer_.bands(dbOut_);

        specStage_ = 0;
        for (int b = 0; b < kSpecBands; ++b)
        {
            if (sourceMode)   // a Source shows its own sound as the key; no bars
            {
                publishStep(kSpecKey0 + b, level(dbKey_[b]));
                publishStep(kSpecIn0 + b, 0);
                publishStep(kSpecOut0 + b, 0);
                continue;
            }
            // A Target shows only what the key does to it: inside Low..High a lit bar (after ducking) under a red
            // zone up to the level before ducking, i.e. exactly what was cut; outside the band the track as it is.
            const float fc = moo::SpectrumAnalyzer::bandCentre(b);
            const bool inBand = fc >= coefLow_ && fc <= coefHigh_;
            const int before = level(dbIn_[b]);
            publishStep(kSpecKey0 + b, 0);
            if (inBand)
            {
                const int after = std::min(level(dbOut_[b]), before);
                publishStep(kSpecIn0 + b, before);
                publishStep(kSpecOut0 + b, after > 0 ? after + kSpecLevels : 0);
            }
            else
            {
                publishStep(kSpecIn0 + b, 0);
                publishStep(kSpecOut0 + b, before);
            }
        }
    }

    static int level(float db)
    {
        const float steps = (db - (kSpecTopDb - kSpecStepDb * (kSpecLevels - 1))) / kSpecStepDb;
        return mpc::clamp((int)std::lround(steps), 0, kSpecLevels - 1);
    }

    void publishStep(int index, int value)
    {
        if (getInt(index) == value) return;
        set(index, (float)value);
        if (getInt(kMeters) == 1) notifyHostParameterChanged(index);
    }

    void publish(int index, float plain, float minNormDelta)
    {
        const float norm = param(index).toNormalised(plain);
        if (std::fabs(norm - getNormalised(index)) < minNormDelta && !(norm == 0.0f && getNormalised(index) != 0.0f))
            return;
        set(index, plain);
        if (getInt(kMeters) == 1) notifyHostParameterChanged(index);
    }

    void releaseLink()
    {
        if (lastLink_ < 0) return;
        const void* me = this;
        g_links[lastLink_].owner.compare_exchange_strong(me, nullptr, std::memory_order_acq_rel);
    }

    double sampleRate_ = 44100.0;
    Splitter split_[2];
    Biquad keyHP_, keyLP_;
    float lowHz_ = -1.0f, highHz_ = -1.0f, coefLow_ = -1.0f, coefHigh_ = -1.0f;
    float env_ = 0.0f, gain_ = 1.0f, outGain_ = 1.0f;

    int lastMode_ = -1, lastLink_ = -1;
    uint32_t lastSeenPos_ = 0xFFFFFFFFu;
    int staleSamples_ = 1 << 30;
    int busySamples_ = 0;

    static constexpr uint32_t kSpecMask = (uint32_t)moo::SpectrumAnalyzer::kN - 1;
    moo::SpectrumAnalyzer analyzer_;
    std::vector<float> ringIn_, ringOut_;     // mono input / output of this track, for the spectrum
    uint32_t ringPos_ = 0;
    std::vector<float> snapKey_, snapIn_, snapOut_;   // the three signals, copied at the same moment
    int specStage_ = 0;
    bool notifyKnobsPending_ = false;
    float dbKey_[kSpecBands] = {}, dbIn_[kSpecBands] = {}, dbOut_[kSpecBands] = {};

    int meterInterval_ = 2940, meterCount_ = 0;
    float meterKeyPeak_ = 0.0f, meterGrMax_ = 0.0f;
};

MPC_PLUGIN_ENTRY(DuckerPro)
