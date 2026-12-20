// Claw Chain - frequency-range ("spectral") sidechain for the MPC, by Moo.
//
// SPDX-License-Identifier: MIT
//
// ---------------------------------------------------------------------------
// The idea
// ---------------------------------------------------------------------------
// The MPC gives an insert effect exactly two inputs: there is no sidechain bus.
// So the plugin is used TWICE, as two instances of the same plugin:
//
//   track with the KEY sound (kick, vocal...)   -> Claw Chain, Mode = Source
//   track that should MAKE ROOM (bass, pad...)   -> Claw Chain, Mode = Target
//
// Both instances run inside the same MPC process and share one small piece of
// memory (the "link"). The Source instance copies its audio (mono) into a ring
// buffer of link 1..8; the Target instance with the same Link number reads it
// and uses it as the sidechain. Several pairs can run at once on different links.
//
// Target signal flow (spectral: the cut follows the SHAPE of the key's spectrum):
//
//   key (from the link) -> 12-band filter bank -> one envelope per band (Attack/Release)
//                       -> per band: depth from Amount (20% ~4 dB .. 50% ~12 dB .. 100% gone)
//                          x how far the key is over Threshold (full 18 dB above it)
//                          x shape (1 where the key is loudest, falling elsewhere in Low..High; Key Follow sets how far)
//                          x how much of the band lies inside Low..High        = that band's cut
//
//   own input -> 12-band Linkwitz-Riley filter bank (phase compensated) -> band b x its gain -> sum -> Output
//
// The cut is deepest where the key's spectrum is loudest. Key Follow sets what the
// rest of Low..High gets: at 100% only the bands the key plays are cut (a kick
// with its lows filtered off leaves the bass's lows alone), at 0% the whole
// range is cut alike, like a plain ducker; in between, every band gets at least
// (100% - Key Follow) of the deepest cut. The bank sums back flat, so
// with no cut the Target is transparent (only a gentle phase shift); outside
// Low..High nothing is ever cut.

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
#include "bandbank.h"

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
    kOutput = 0,   // dB, "Level": Target: its output level. Key: no effect (hidden there): the key goes into the Link
                   // at its own level, and each Target's Threshold sets how sensitive it is. Harmless parameter 0.
    kAmount,       // %, how deep a loud key cuts: 20% ~4 dB, 50% ~12 dB, 75% ~24 dB, 100% the band gone
    kMaxCut,       // hidden (was Max Cut; Amount sets the depth now). Programs use it to carry their number + 1, so
                   // reset() can set what lies past the programs' range (their Edge FX setting and Key Follow), which
                   // must not reach Mode or Link. After a program loads, reset() applies those and sets this back to 0.
    kThreshold,    // dB, key level (inside Low..High) where the cut starts; full depth 18 dB above
    kLow,          // Hz, lower edge of the ducked band
    kHigh,         // Hz, upper edge of the ducked band
    kAttack,       // ms
    kRelease,      // ms
    kListen,       // Full track (normal) / Band only (hear only the ducked band, to set Low and High)
    kProgramParams,               // ---- programs stop here ----
    kMode = kProgramParams,       // Target / Source
    kLink,         // "#1".."#8": Source and Target with the same number are a pair
    kMeters,       // Off / On: update the read-only meters below
    kKeyLevel,     // meter: dB, key level in the band (Target) or input level (Source)
    kReduction,    // meter: dB of cut right now
    kStatus,       // meter: No Key / Linked / Sending / Link Busy
    // Spectrum read-outs, 32 bands each, level steps 0..31 (0 = nothing drawn):
    kSpecKey0,                                            // "Key n": Source only, its own sound (green lines)
    kSpecIn0  = kSpecKey0 + moo::SpectrumAnalyzer::kBands, // "In n": Target, inside Low..High only: level BEFORE ducking
                                                           //   (top of the red "cut" zone); 0 outside the band
    kSpecOut0 = kSpecIn0  + moo::SpectrumAnalyzer::kBands, // "Out n": Target: inside the band the level AFTER ducking
                                                           //   + 32 (lit bar); outside it the level as it is (grey bar)
    kDuck     = kSpecOut0 + moo::SpectrumAnalyzer::kBands, // the mascot on the main page: 0..31 (read-only)
    // Edge FX (page FX, Target only): colour the edge of the ducked range, as hard as it is ducked.
    kFx,           // Off / Drive / Bloom / Ring / Crush
    kFxEdge,       // Top (the upper edge, at High; was Inner) / Both / Zone (the whole Low..High)
    kFxDrive,      // %, the effect's character: how hard (Drive), how many overtones (Bloom), how high (Ring), how coarse (Crush)
    kKeyFollow,        // %, how closely the cut follows the key's spectrum: 100 only where the key plays, 0 the whole
                   // Low..High alike (was Follow, then unused; its slot reused, the parameter count is unchanged)
    kFxMix,        // %, how much of it you hear (Drive / Crush / Ring: dry/wet of the edge; Bloom: overtone level)
    kFxGlow,       // meter: 0..31, how strong the effect is right now (read-only)
    kFxTiming,     // Hit (the effect swells with the cut) / Release (it swells as the cut lets go: "Release Swell")
    // MONITOR legend toggles (Shown / Hidden), set by a tap on the legend: a hidden layer is not published, so it
    // vanishes from the spectrum. The bars after the cut are always shown. (Slots of three unused FX icons.)
    kHideOutside,  // the grey bars outside Low..High
    kHideCut,      // the mint zone: what the key cut away
    kHideKey,      // the key's level marks over the bars
    kFxWidth,      // %, how wide an edge is: 0 one band (5/6 octave) at the edge, 100 all of Low..High from it
    // The FX page sketch: 24 slots across it, each showing a piece of the effect's pattern or nothing, so the icon
    // stretches over the part of the range the effect works on (read-only). 0 = nothing there, else
    // 1 + ((FX - 1) x 6 + brightness (Mix)) x 9 + shake (0 still, then 4 sizes: right, left).
    kFxIcon0,
    // Which FX knobs the FX page shows (read-only, set by the plugin; a control shows by one parameter only):
    kFxShowEdge = kFxIcon0 + 24,   // Edge: Target and not Bloom (Bloom always takes the whole zone)
    kFxShowWidth,                  // Width: as Edge, and Edge is not Zone
    kFxTail,       // ms, 0..2000: after the key lets go, the effect holds at its last hit's strength this long, then
                   // fades out (in 120 ms). 0 = it follows the cut as it releases
    // One LFO for the Edge FX: it swings Drive, Width or Mix around the knob's own value (the effect still plays
    // only from the key).
    kLfoTarget,    // Off / Drive / Width / Mix
    kLfoShape,     // Sine / Triangle / Saw Up / Saw Down / Square / S&H
    kLfoRate,      // free rates in Hz, then rates locked to the host tempo (bars, notes, triplets): kLfoRates
    kLfoDepth,     // %, 100 = +-50% of the knob's whole range
    kNumParams
};

enum Mode   { kModeTarget = 0, kModeKey = 1 };   // "Key" was called "Source" (same index, projects keep it)
enum Listen { kListenFull = 0, kListenBand = 1 };
constexpr float kSilentPeak = 3.0e-5f;    // -90 dBFS: below this a track counts as silent (Sleep)
constexpr float kSleepSeconds = 0.25f;    // silent this long, with nothing ringing on, before the banks sleep
constexpr float kRingMinHz = 150.0f;   // Ring's tone at a low edge is taken octaves up to at least this
enum FxType { kFxOff = 0, kFxDriveT = 1, kFxBloom = 2, kFxRing = 3, kFxCrush = 4 };
enum FxTiming { kTimingHit = 0, kTimingRelease = 1 };
enum FxEdge { kEdgeTop = 0, kEdgeBoth = 1, kEdgeZone = 2 };
enum Status { kStatusNoSource = 0, kStatusLinked = 1, kStatusSending = 2, kStatusBusy = 3 };

constexpr float kMeterFloorDb  = -60.0f;
constexpr float kMeterMaxCutDb = 48.0f;   // Max Cut and the CUT meter: up to 48 dB, the Target all but gone

constexpr int   kSpecBands  = moo::SpectrumAnalyzer::kBands;
constexpr int   kSpecLevels = 32;         // level steps per band column (0 = nothing drawn)
constexpr float kSpecTopDb  = 0.0f;       // level of the top step (after the +3 dB/oct tilt)
constexpr float kSpecStepDb = 2.0f;       // dB per step: 31 steps = 62 dB
constexpr float  kMinBandRatio = 1.26f;   // High is at least this times Low (1/3 octave)
constexpr int    kDuckFrames = 32;          // frames of the mascot pictures (punch / groove)
constexpr float kDepthSpanDb = 18.0f;    // the cut reaches its full depth this far above Threshold
// Amount -> the deepest cut, dB: the gain at full depth is (1 - Amount)^2, so 20% ~4 dB, 50% ~12 dB, 75% ~24 dB,
// 90% ~40 dB, 100% the band gone (kFullCutDb).
constexpr float kFullCutDb = 96.0f;
static float amountToCutDb(float amount)
{
    const float g = (1.0f - mpc::clamp(amount, 0.0f, 1.0f));
    return g <= 1e-4f ? kFullCutDb : std::fmin(kFullCutDb, -40.0f * std::log10(g));
}
constexpr float kFxFullCutDb = 12.0f;    // Edge FX: a cut this deep (or deeper) drives the effect fully
constexpr int   kFxGlowSteps = 32;
constexpr int   kFxIconPos = 24;           // icon positions across the FX page sketch (= the kFxIcon params)
constexpr int   kFxBright = 6;             // icon brightness steps (Mix)
constexpr int   kFxShakeSizes = 4;         // icon shake sizes (the effect's strength); each to the right and left
constexpr int   kFxShakes = 1 + 2 * kFxShakeSizes;
constexpr int   kFxIconFrames = 1 + 4 * kFxBright * kFxShakes;   // none, then 4 effects x brightness x shake
constexpr float kShapeHalfDb = 9.0f;     // a band this far below the key's loudest band gets half the cut
constexpr double kMeterRate = 25.0;       // screen updates per second (meters and spectrum)
constexpr double kCatIdleSeconds = 4.0;
// Declicking: how fast things that would otherwise jump are faded.
constexpr float kLevelGlideSec = 0.010f;  // Level (one-pole)
constexpr float kModeFadeSec   = 0.005f;  // a Mode switch: the old path fades out this long, the new one fades in
constexpr float kListenFadeSec = 0.010f;  // Listen Full track <-> Band only crossfade
constexpr float kFxSwitchSec   = 0.010f;  // Edge FX: a change of effect fades the old one out, the new one in
constexpr float kHoldCutDb     = 0.01f;   // a band moved out of Low..High is computed until its cut is below this

// The Edge FX settings the built-in programs use (each program names one in programExtra_, see kMaxCut): FX, Edge, Drive, Tail (ms), Mix,
// Timing, Width, LFO target, shape, rate (index into kLfoRates), depth. Number 1 = no effect, every FX knob at its
// default.
struct ProgramFx { int fx, edge; float drive, tail, mix; int timing; float width; int lfo, shape, rate; float depth; };
struct ProgramExtra { int fx; float keyFollow; };   // per built-in program: its kProgramFx entry and Key Follow
constexpr ProgramFx kProgramFx[] = {
    { 0, 0,  0,   0,   0, 0,  0, 0, 0, 14,  0 },   // 0: unused (parameter 2 at 0 = nothing to apply)
    { 0, 0, 50,   0,  50, 0,  0, 0, 0, 14, 50 },   // 1: no effect
    { 1, 0, 65, 150,  60, 0, 35, 0, 0, 14, 50 },   // 2: Drive on the top edge, a bit wide, on the hit, a short tail
    { 3, 1, 55, 250,  45, 1, 30, 2, 1, 14, 60 },   // 3: Ring on both edges, swelling on the release; its width breathes
                                                   //    in quarter notes (triangle LFO)
    { 2, 2, 60, 400,  55, 0,  0, 0, 0, 14, 50 },   // 4: Bloom: the ducked bass comes back as overtones, ringing on
};
constexpr int kNumProgramFx = (int)(sizeof(kProgramFx) / sizeof(kProgramFx[0]));

enum { kLfoOff = 0, kLfoDrive, kLfoWidth, kLfoMix };
enum { kShapeSine = 0, kShapeTri, kShapeSawUp, kShapeSawDown, kShapeSquare, kShapeSH };
// LFO rates: hz > 0 a free rate; else beats (quarter notes) per cycle, locked to the host's tempo and position.
struct LfoRate { const char* name; float hz, beats; };
constexpr LfoRate kLfoRates[] = {
    {"0.1 Hz", 0.1f, 0}, {"0.2 Hz", 0.2f, 0}, {"0.5 Hz", 0.5f, 0}, {"1 Hz", 1.0f, 0}, {"2 Hz", 2.0f, 0},
    {"3 Hz", 3.0f, 0}, {"5 Hz", 5.0f, 0}, {"8 Hz", 8.0f, 0}, {"12 Hz", 12.0f, 0}, {"20 Hz", 20.0f, 0},
    {"4 bars", 0, 16.0f}, {"2 bars", 0, 8.0f}, {"1 bar", 0, 4.0f}, {"1/2", 0, 2.0f}, {"1/4", 0, 1.0f},
    {"1/4 T", 0, 2.0f / 3.0f}, {"1/8", 0, 0.5f}, {"1/8 T", 0, 1.0f / 3.0f}, {"1/16", 0, 0.25f},
    {"1/16 T", 0, 1.0f / 6.0f}, {"1/32", 0, 0.125f},
};
constexpr int kNumLfoRates = (int)(sizeof(kLfoRates) / sizeof(kLfoRates[0]));
constexpr int kLfoRateDefault = 14;   // 1/4   // at rest, the cat changes its picture this often
// Spectrum ballistics, per 40 ms update (see glide): changes within kSpecJitterDb are window-to-window jitter and
// move the column only part of the way; bigger rises show at once, bigger falls go at most kSpecDropDb per update,
// so a column is gone ~0.2 s after its sound stops: smooth, but no false tail.
constexpr float kSpecJitterDb = 8.0f;
constexpr float kSpecSmooth   = 0.25f;
constexpr float kSpecDropDb   = 22.0f;
constexpr float kSpecCutFallDb = 10.0f;    // the drawn cut zone lets go at most this much per update
constexpr float kSpecKeyMinDecay = 0.25f; // the key's columns / marks fall the picture's 62 dB over Release, clamped to
constexpr float kSpecKeyMaxDecay = 0.5f;  // these (s): a short kick stays readable, a long Release does not smear it
constexpr float kSpecHyst   = 1.0f;       // a column moves only when the level is this many steps from the shown one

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

} // namespace

class ClawChain : public mpc::Plugin
{
public:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i;
        i.name = "Claw Chain";
        i.vendor = "Moo";
        i.uniqueId = MPC_FOURCC('M', 'N', 'C', 'u');   // == "uid" in plugin.json
        i.version = 1201;
        i.isInstrument = false;
        i.numInputs = 2;
        i.numOutputs = 2;
        i.tailSamples = 1;
        return i;
    }

    ClawChain() : mpc::Plugin(makeInfo())
    {
        using namespace mpc;
        // "Level" (id "output"): a Target's output level; on a Source the level its key goes into the Link at.
        addParam(floatParam("output",  "Level",    -24.0f, 12.0f, 0.0f, "", 1));
        addParam(floatParam("amount",  "Amount",      0.0f, 100.0f, 70.0f, "", 0));
        addParam(floatParam("maxcut",  "Unused",      0.0f, kMeterMaxCutDb, 0.0f, "", 1));    // was Max Cut
        addParam(floatParam("thresh",  "Threshold", -60.0f, 0.0f, -40.0f, "", 1));
        addParam(logParam  ("low",     "Low",        20.0f, 20000.0f, 20.0f, "", 0));
        addParam(logParam  ("high",    "High",       20.0f, 20000.0f, 630.0f, "", 0));
        addParam(logParam  ("attack",  "Attack",      0.5f, 100.0f, 1.0f, "", 1));
        addParam(logParam  ("release", "Release",    10.0f, 1000.0f, 110.0f, "", 0));
        // Two plain choices (it used to be Off / Band / Key; a saved Key now opens as Band only).
        addParam(choiceParam("listen", "Listen", {"Full track", "Band only"}, kListenFull));
        addParam(choiceParam("mode",   "Mode",   {"Target", "Key"}, kModeTarget));
        // A choice "#1".."#8", so it steps on the knob, the data wheel and the menu. Same normalized values as the
        // int 1..8 it used to be, so projects keep their link.
        addParam(choiceParam("link",   "Link",   {"#1", "#2", "#3", "#4", "#5", "#6", "#7", "#8"}, 0));   // not bare digits: the SDK's UI tools would take it for a number and give it no steps
        // "Live view": switches the spectrum, the meters and the cat (id unchanged). Not on the skin: stays On.
        addParam(choiceParam("meters", "Live view", {"Off", "On"}, 1));
        addParam(floatParam("keylvl",  "Key Level", kMeterFloorDb, 0.0f, kMeterFloorDb, "", 1));
        addParam(floatParam("gr",      "Reduction",   0.0f, kMeterMaxCutDb, 0.0f, "", 1));
        addParam(choiceParam("status", "Status", {"No Key", "Linked", "Sending", "Link Busy"}, kStatusNoSource));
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
        // The mascot on the main page (appended). Target: how hard the cat punches = the cut relative to Max Cut, so it is
        // the hardest punch at Max Cut. Source: how hard it grooves = the key level. 32 steps = the 32 frames of its picture.
        addParam(intParam("duck", "Cat",   /* id stays "duck" */ 0, kDuckFrames - 1, 0));
        // Edge FX (appended). Past the programs' range: programs set it through kProgramFx.
        addParam(choiceParam("fx",      "FX",     {"Off", "Drive", "Bloom", "Ring", "Crush"}, kFxOff));
        addParam(choiceParam("fxedge",  "Edge",   {"Top", "Both", "Zone"}, kEdgeTop));
        addParam(floatParam("fxdrive",  "Character",  0.0f, 100.0f, 50.0f, "", 0));
        addParam(floatParam("keyfollow", "Key Follow", 0.0f, 100.0f, 50.0f, "", 0));      // slot of the old Follow
        addParam(floatParam("fxmix",    "Mix",    0.0f, 100.0f, 50.0f, "", 0));
        addParam(intParam("fxglow",     "FX Glow", 0, kFxGlowSteps - 1, 0));
        addParam(choiceParam("fxtime",  "Timing", {"Hit", "Release"}, kTimingHit));
        addParam(choiceParam("hideout", "Show Outside", {"Shown", "Hidden"}, 0));
        addParam(choiceParam("hidecut", "Show Cut",     {"Shown", "Hidden"}, 0));
        addParam(choiceParam("hidekey", "Show Key",     {"Shown", "Hidden"}, 0));
        addParam(floatParam("fxwidth",  "Width",  0.0f, 100.0f, 0.0f, "", 0));
        for (int k = 0; k < kFxIconPos; ++k)
        {
            char id[16], name[16];
            std::snprintf(id, sizeof(id), "fxico%d", k + 1);
            std::snprintf(name, sizeof(name), "FX Icon %d", k + 1);
            addParam(intParam(id, name, 0, kFxIconFrames - 1, 0));
        }
        addParam(choiceParam("fxshowedge",  "Show Edge",  {"Off", "On"}, 1));
        addParam(choiceParam("fxshowwidth", "Show Width", {"Off", "On"}, 1));
        addParam(floatParam("fxtail",   "Tail",   0.0f, 2000.0f, 0.0f, "", 0));
        addParam(choiceParam("lfotarget", "LFO Target", {"Off", "Drive", "Width", "Mix"}, kLfoOff));
        addParam(choiceParam("lfoshape",  "Shape", {"Sine", "Triangle", "Saw Up", "Saw Down", "Square", "S&H"}, kShapeSine));
        {
            std::vector<std::string> rates;
            for (const auto& r : kLfoRates) rates.push_back(r.name);
            addParam(choiceParam("lforate", "Rate", rates, kLfoRateDefault));
        }
        addParam(floatParam("lfodepth",  "Depth", 0.0f, 100.0f, 50.0f, "", 0));
        if (numParams() != kNumParams) mpc::log("ClawChain: parameter count mismatch");
        analyzer_.prepare(44100.0);   // real rate in prepare(); allocated here too so process() never sees empty rings
        bank_.prepare(44100.0, true);
        keyBank_.prepare(44100.0, false);
        for (int b = 0; b < kBands; ++b) bandGain_[b] = 1.0f;
        ringIn_.assign(moo::SpectrumAnalyzer::kN, 0.0f);
        ringOut_.assign(moo::SpectrumAnalyzer::kN, 0.0f);
        snapKey_.assign(moo::SpectrumAnalyzer::kN, 0.0f);
        snapIn_.assign(moo::SpectrumAnalyzer::kN, 0.0f);
        snapOut_.assign(moo::SpectrumAnalyzer::kN, 0.0f);

        // Built-in programs: Output..Listen only (see enum), plus what lies past that range: their Edge FX setting
        // (kProgramFx) and Key Follow. Parameter 2 carries the program's number + 1, reset() looks both up in
        // programExtra_. Unlisted values = defaults; no FX setting given = no effect; Key Follow 50% unless given.
        auto program = [this](const char* name, std::initializer_list<std::pair<int, float>> overrides, int fx = 1,
                              float keyFollow = 50.0f)
        {
            std::vector<float> v((size_t)kProgramParams);
            for (int i = 0; i < kProgramParams; ++i) v[(size_t)i] = param(i).def;
            for (const auto& o : overrides) v[(size_t)o.first] = o.second;
            programExtra_.push_back({fx, keyFollow});
            v[(size_t)kMaxCut] = (float)programExtra_.size();
            addProgram(name, std::move(v));
        };
        // Program 0 is what the MPC selects when the plugin is inserted, so it equals the parameter defaults (and
        // no effect).
        program("Kick vs Bass", {});   // from the very bottom (20 Hz) to the middle of the range (630 Hz), Amount 70
        // Amount alone sets how deep it goes (see amountToCutDb).
        program("Make Room",    {{kAmount, 55}, {kThreshold, -40}, {kLow, 60}, {kHigh, 4000},
                                 {kAttack, 5}, {kRelease, 150}});
        program("Vocal Space",  {{kAmount, 45}, {kThreshold, -45}, {kLow, 250}, {kHigh, 5000},
                                 {kAttack, 10}, {kRelease, 220}}, 1, 75.0f);   // only where the voice is
        program("Snare Pocket", {{kAmount, 60}, {kThreshold, -40}, {kLow, 150}, {kHigh, 3500},
                                 {kAttack, 2}, {kRelease, 140}});
        program("Hat Hole",     {{kAmount, 50}, {kThreshold, -45}, {kLow, 5000}, {kHigh, 16000},
                                 {kAttack, 0.5f}, {kRelease, 60}}, 1, 70.0f);  // a hole the shape of the hat
        program("Full Pump",    {{kAmount, 100}, {kThreshold, -36}, {kLow, 20}, {kHigh, 20000},
                                 {kAttack, 2}, {kRelease, 250}}, 1, 0.0f);     // the whole range alike: a plain pump
        program("Gentle Glue",  {{kAmount, 30}, {kThreshold, -45}, {kLow, 80}, {kHigh, 8000},
                                 {kAttack, 15}, {kRelease, 300}}, 1, 25.0f);   // even, no dips by frequency
        // With an Edge FX
        program("Gritty Bass",  {{kAmount, 65}, {kLow, 20}, {kHigh, 500}, {kRelease, 120}}, 2);
        program("Ring Pump",    {{kAmount, 60}, {kThreshold, -40}, {kLow, 60}, {kHigh, 2500},
                                 {kAttack, 3}, {kRelease, 200}}, 3, 30.0f);    // a pump: fairly even
        program("Bloom Bass",   {{kAmount, 85}, {kLow, 20}, {kHigh, 315}, {kAttack, 1}, {kRelease, 140}}, 4);
    }

    ~ClawChain() override { releaseLink(); }

    void prepare(double sampleRate, int /*maxBlockSize*/) override
    {
        sampleRate_ = sampleRate;
        lowHz_ = -1.0f; highHz_ = -1.0f; coefLow_ = coefHigh_ = -1.0f;   // force a weight update
        bank_.prepare(sampleRate, true);      // the target (L+R): bands must add up flat
        keyBank_.prepare(sampleRate, false);  // the key: only band levels are needed
        meterInterval_ = (int)(sampleRate / kMeterRate);
        outCoef_ = 1.0f - std::exp(-1.0f / (kLevelGlideSec * (float)sampleRate));
        clearAudioState();
        outGain_ = dbToGain(get(kOutput));
        analyzer_.prepare(sampleRate);
        ringIn_.assign(moo::SpectrumAnalyzer::kN, 0.0f);
        ringOut_.assign(moo::SpectrumAnalyzer::kN, 0.0f);
        snapKey_.assign(moo::SpectrumAnalyzer::kN, 0.0f);
        snapIn_.assign(moo::SpectrumAnalyzer::kN, 0.0f);
        snapOut_.assign(moo::SpectrumAnalyzer::kN, 0.0f);
        fxReset();
    }

    void reset() override
    {
        // The SDK calls reset() on the audio thread after a program change or a state load. Its setProgram() sets
        // the values but does not tell the host, so the knobs on screen would stay where they were: tell it here.
        notifyKnobsPending_ = true;
        // a program just loaded: apply the Edge FX setting it carries, then clear it, so a saved project (which
        // keeps parameter 2 at 0) never has its own FX settings replaced
        const int pno = (int)std::lround(get(kMaxCut));
        if (pno >= 1 && pno <= (int)programExtra_.size() && std::fabs(get(kMaxCut) - (float)pno) < 0.05f)
        {
            const ProgramExtra& pe = programExtra_[(size_t)(pno - 1)];
            const ProgramFx& f = kProgramFx[pe.fx >= 0 && pe.fx < kNumProgramFx ? pe.fx : 1];
            set(kKeyFollow, pe.keyFollow);
            set(kFx, (float)f.fx); set(kFxEdge, (float)f.edge); set(kFxDrive, f.drive); set(kFxTail, f.tail);
            set(kFxMix, f.mix); set(kFxTiming, (float)f.timing); set(kFxWidth, f.width);
            set(kLfoTarget, (float)f.lfo); set(kLfoShape, (float)f.shape); set(kLfoRate, (float)f.rate); set(kLfoDepth, f.depth);
            set(kMaxCut, 0.0f);
        }
        // The audio state (filters, envelopes, band gains, Edge FX, Level) is NOT cleared here: the SDK also calls
        // reset() after a program change or state load while the track plays, and clearing the filters under a
        // sounding signal clicks. A new program's values reach the sound through the usual smoothing (Attack /
        // Release, the Level glide, the FX crossfade). prepare() starts from a clean state.
        meterCount_ = 0; meterKeyPeak_ = 0.0f; meterGrMax_ = 0.0f;
        std::fill(ringIn_.begin(), ringIn_.end(), 0.0f);
        std::fill(ringOut_.begin(), ringOut_.end(), 0.0f);
        specStage_ = 0;
        for (int b = 0; b < kSpecBands; ++b) dbKey_[b] = dbIn_[b] = dbOut_[b] = showKey_[b] = showIn_[b] = showOut_[b] = -200.0f, showCut_[b] = 0.0f;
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
            for (int i = kFx; i <= kFxMix; ++i) notifyHostParameterChanged(i);   // FX, Edge, Character, Key Follow, Mix
            notifyHostParameterChanged(kFxTiming);
            notifyHostParameterChanged(kFxWidth);
            notifyHostParameterChanged(kFxTail);
            for (int i = kLfoTarget; i <= kLfoDepth; ++i) notifyHostParameterChanged(i);
            requestDisplayUpdate();
        }
        holdBandOrder();

        // Mode switch: the running path (runMode_) fades out (kModeFadeSec), then the new one starts from a clean
        // state and fades in, so the jump between the dry Key path and the filtered Target path does not click.
        const int mode = getInt(kMode);
        const int link = mpc::clamp(getInt(kLink), 0, kNumLinks - 1);
        if (runMode_ < 0) runMode_ = mode;
        if (mode != runMode_ && modeGain_ <= 0.0f) { runMode_ = mode; clearAudioState(); }
        if (runMode_ != lastMode_ || link != lastLink_) { releaseLink(); lastMode_ = runMode_; lastLink_ = link; staleSamples_ = 1 << 30; }

        outTarget_ = dbToGain(get(kOutput));

        if (runMode_ == kModeKey) processSource(g_links[link], inL, inR, outL, outR, n);
        else
        {
            transport_ = ctx.transport;        // for the LFO's tempo rates
            processTarget(g_links[link], inL, inR, outL, outR, n);
        }
        modeFade(outL, outR, n, mode == runMode_ ? 1.0f : 0.0f);
    }

    // The text the MPC shows for a value. The MPC's knob labels show this text only (not the parameter's unit), so
    // the unit is part of the text here and the parameters declare no unit of their own: "12.0 dB", "630 Hz", "1.20 kHz".
    bool formatValue(int index, float plain, std::string& out) override
    {
        char buf[32];
        auto num = [&](const char* fmt, double v) { std::snprintf(buf, sizeof(buf), fmt, v); out = buf; return true; };
        switch (index)
        {
            case kOutput: case kMaxCut: case kThreshold: case kKeyLevel:
                if (index == kKeyLevel && plain <= kMeterFloorDb + 0.05f) { out = "-inf dB"; return true; }
                return num(std::fabs(plain) < 0.05f ? "0.0 dB" : "%.1f dB", (double)plain);
            case kReduction: return num(plain < 0.05f ? "0.0 dB" : "-%.1f dB", (double)plain);
            case kAmount: case kKeyFollow: case kFxMix: case kLfoDepth: return num("%.0f %%", (double)plain);
            case kFxDrive:   // "Character": what it does in the chosen effect (the same numbers as edgeFx uses)
            {
                const float D = plain * 0.01f;
                switch (getInt(kFx))
                {
                    case kFxDriveT: return num("+%.0f dB", 20.0 * std::log10(1.0 + 11.0 * D));
                    case kFxBloom: return num("%.0f harmonics", std::round(1.0 + 2.0 * (1.0 + 3.0 * D)));
                    case kFxRing:  return num("up to x%.2f", 1.0 + 0.618 * D);
                    case kFxCrush:
                    {
                        const int hold = (int)std::lround(1.0 + 29.0 * D * D);
                        if (hold <= 1) return num("%.1f bit", 10.0 - 8.5 * D);
                        std::snprintf(buf, sizeof(buf), "%.1f bit, 1/%d", 10.0 - 8.5 * D, hold);
                        out = buf;
                        return true;
                    }
                    default: return num("%.0f %%", (double)plain);
                }
            }
            case kFxWidth:   // the range the effect works on, from the same bands as the sound
            {
                const int edge = getInt(kFxEdge);
                if (getInt(kFx) == kFxBloom || edge == kEdgeZone) return num("%.0f %%", (double)plain);
                const float lo = get(kLow), hi = get(kHigh);
                float w[kBands];
                const float l0 = std::log(lo), l1 = std::log(hi);
                for (int b = 0; b < kBands; ++b)
                {
                    float e0 = std::log(TargetBank::edge(b)), e1 = std::log(TargetBank::edge(b + 1));
                    if (b == 0) e0 = std::log(10.0f);
                    if (b == kBands - 1) e1 = std::log(30000.0f);
                    w[b] = mpc::clamp((std::fmin(e1, l1) - std::fmax(e0, l0)) / (e1 - e0), 0.0f, 1.0f);
                }
                int b0[2], b1[2];
                float bw[kBands];
                const int groups = edgeBands(w, edge, plain * 0.01f, false, b0, b1, bw);
                if (groups == 0) return num("%.0f %%", (double)plain);
                // a band taking part only partly counts by its share (on a log scale), from the group's inner side
                auto from = [&](int b) {
                    const float e0 = std::fmax(TargetBank::edge(b), lo), e1 = std::fmin(TargetBank::edge(b + 1), hi);
                    return e1 * std::pow(e0 / e1, bw[b]);
                };
                auto to = [&](int b) {
                    const float e0 = std::fmax(TargetBank::edge(b), lo), e1 = std::fmin(TargetBank::edge(b + 1), hi);
                    return e0 * std::pow(e1 / e0, bw[b]);
                };
                if (groups == 2)
                {
                    std::snprintf(buf, sizeof(buf), "%.1f + %.1f oct", (double)std::log2(to(b1[0]) / from(b0[0])),
                                  (double)std::log2(to(b1[1]) / from(b0[1])));
                    out = buf;
                    return true;
                }
                auto hz = [](float f, char* b, size_t n) {
                    if (f >= 1000.0f) std::snprintf(b, n, "%.1fk", f * 0.001f); else std::snprintf(b, n, "%.0f", f);
                };
                char fa[12], fb[12];
                hz(from(b0[0]), fa, sizeof(fa)); hz(to(b1[0]), fb, sizeof(fb));
                std::snprintf(buf, sizeof(buf), "%s-%s Hz", fa, fb);
                out = buf;
                return true;
            }
            case kFxTail: return plain < 999.5f ? num("%.0f ms", (double)plain) : num("%.2f s", (double)plain * 0.001);
            case kLow: case kHigh:
                if (plain >= 10000.0f) return num("%.1f kHz", plain * 0.001);
                if (plain >= 1000.0f)  return num("%.2f kHz", plain * 0.001);
                return num("%.0f Hz", (double)plain);
            case kAttack:  return num(plain < 10.0f ? "%.1f ms" : "%.0f ms", (double)plain);
            case kRelease: return num("%.0f ms", (double)plain);
            default: return false;
        }
    }

private:
    // Level: a one-pole glide (kLevelGlideSec) towards outTarget_, per sample.
    float nextOutGain() { return outGain_ += outCoef_ * (outTarget_ - outGain_); }

    // The Mode switch fade: the output times modeGain_, ramped linearly towards target.
    void modeFade(float* outL, float* outR, int n, float target)
    {
        if (modeGain_ == target && target == 1.0f) return;
        const float step = 1.0f / (kModeFadeSec * (float)sampleRate_);
        for (int i = 0; i < n; ++i)
        {
            modeGain_ = target > modeGain_ ? std::fmin(target, modeGain_ + step) : std::fmax(target, modeGain_ - step);
            outL[i] *= modeGain_;
            if (outR != outL) outR[i] *= modeGain_;
        }
    }

    // A clean start: filters, envelopes, band gains, Edge FX, Listen and Sleep (prepare() and a Mode switch, while
    // the output is faded out). Not from reset(): see there.
    void clearAudioState()
    {
        bank_.reset();
        keyBank_.reset();
        keyIdle_ = false;
        for (int b = 0; b < kBands; ++b) { bandEnv_[b] = 0.0f; bandGain_[b] = 1.0f; bandCut_[b] = 0.0f; soloW_[b] = -1.0f; }
        fxReset();
        listenMix_ = getInt(kListen) == kListenBand ? 1.0f : 0.0f;
        quietSamples_ = 0; asleep_ = false;
    }

    // ---------------------------------------------------------------- Source
    void processSource(Link& L, const float* inL, const float* inR, float* outL, float* outR, int n)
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

        // A Key passes its track through untouched and sends it to the Link at its own level (Level does nothing on a
        // Key: each Target's Threshold sets how sensitive it is). The KEY meter and the spectrum show the key as sent.
        float peak = 0.0f;
        uint32_t w = own ? L.writePos.load(std::memory_order_relaxed) : 0u;
        for (int i = 0; i < n; ++i)
        {
            const float l = inL[i], r = inR[i];
            nextOutGain();         // kept gliding, so switching to Target starts from the right Level
            const float m = 0.5f * (l + r);
            if (own) L.ring[(w + (uint32_t)i) & kRingMask] = m;
            ringIn_[(ringPos_ + (uint32_t)i) & kSpecMask] = m;
            peak = std::fmax(peak, std::fabs(m));
            outL[i] = l;
            outR[i] = r;
        }
        if (own) L.writePos.store(w + (uint32_t)n, std::memory_order_release);
        ringPos_ += (uint32_t)n;
        updateMeters(n, peak, 0.0f, own ? kStatusSending : kStatusBusy);
        spectrumStep(nullptr, true);
    }

    // ---------------------------------------------------------------- Target
    void processTarget(Link& L, const float* inL, const float* inR, float* outL, float* outR, int n)
    {
        updateBand();

        // Is a Source feeding this link? Its write position must keep moving.
        const void* owner = L.owner.load(std::memory_order_acquire);
        const uint32_t pos = L.writePos.load(std::memory_order_acquire);
        if (pos == lastSeenPos_) staleSamples_ = std::min(staleSamples_ + n, 1 << 30); else staleSamples_ = 0;
        lastSeenPos_ = pos;
        const bool linked = owner != nullptr && owner != this && staleSamples_ < (int)(0.25 * sampleRate_);
        const uint32_t start = pos - (uint32_t)n;   // the newest n key samples

        // Sleep. When the track and the key have both been silent for kSleepSeconds and nothing rings on any more (no
        // cut, no effect, no Tail), the output is silence however it is computed: the filter banks (most of the work)
        // are skipped and the input passes through. The first sound wakes it in the same block, from cleared filters,
        // exactly as the running banks would have met it (their state has decayed to nothing by then).
        float inPk = 0.0f, keyPk = 0.0f;
        for (int i = 0; i < n; ++i) inPk = std::fmax(inPk, std::fmax(std::fabs(inL[i]), std::fabs(inR[i])));
        if (linked) for (int i = 0; i < n; ++i) keyPk = std::fmax(keyPk, std::fabs(L.ring[(start + (uint32_t)i) & kRingMask]));
        quietSamples_ = (inPk < kSilentPeak && keyPk < kSilentPeak) ? std::min(quietSamples_ + n, 1 << 30) : 0;
        if (quietSamples_ >= (int)(kSleepSeconds * sampleRate_) && (asleep_ || settled()))
        {
            if (!asleep_)
            {
                asleep_ = true;
                bank_.reset();
                keyBank_.reset();
                keyIdle_ = true;
                for (int b = 0; b < kBands; ++b) { bandEnv_[b] = 0.0f; bandGain_[b] = 1.0f; bandCut_[b] = 0.0f; }
                fxReset();
            }
            for (int i = 0; i < n; ++i)
            {
                const uint32_t rp = (ringPos_ + (uint32_t)i) & kSpecMask;
                ringIn_[rp] = ringOut_[rp] = 0.5f * (inL[i] + inR[i]);
                const float og = nextOutGain();
                outL[i] = inL[i] * og;
                outR[i] = inR[i] * og;
            }
            ringPos_ += (uint32_t)n;
            listenMix_ = getInt(kListen) == kListenBand ? 1.0f : 0.0f;   // silent: nothing to fade
            updateLfo(transport_, n);
            fxGlowMax_ = 0.0f; fxAmtMax_ = 0.0f;
            updateMeters(n, 0.0f, 0.0f, linked ? kStatusLinked : kStatusNoSource);
            spectrumStep(linked ? &L : nullptr, false);
            return;
        }
        asleep_ = false;

        const float amount = get(kAmount) * 0.01f;
        const float maxCut = amountToCutDb(amount);
        const float thresh = get(kThreshold);
        // The key detector per band is fast and fixed (1 ms up, 30 ms down: it follows each hit, with little ripple
        // even at 40 Hz); Attack and Release smooth the CUT itself, once per chunk, so Release is how long the cut
        // takes to let go however loud the key was.
        const float dAtt = 1.0f - std::exp(-1.0f / (0.001f * (float)sampleRate_));
        const float dRel = 1.0f - std::exp(-1.0f / (0.030f * (float)sampleRate_));
        // Listen: Full track (0) and Band only (1) are crossfaded over kListenFadeSec; both are computed while
        // Band only is heard or the fade runs.
        const float listenTarget = getInt(kListen) == kListenBand ? 1.0f : 0.0f;
        const float listenStep = 1.0f / (kListenFadeSec * (float)sampleRate_);
        // Band only plays each band times its weight: the weights move once per block (Low / High glide), so they
        // are ramped across the block from the last ones.
        float soloS[kBands], soloD[kBands];
        for (int b = 0; b < kBands; ++b)
        {
            soloS[b] = soloW_[b] < 0.0f ? weight_[b] : soloW_[b];
            soloD[b] = (weight_[b] - soloS[b]) / (float)(n > 0 ? n : 1);
            soloW_[b] = weight_[b];
        }
        // The bands computed: those inside Low..High, and those just moved out of it that are still cut, until the
        // cut has let go (with Release): dropping a cut band at once would jump its gain back to 1. Also, for one
        // block, a band whose Band only weight is still ramping down to 0.
        {
            float active[kBands];
            for (int b = 0; b < kBands; ++b)
                active[b] = (weight_[b] > 0.0f || soloS[b] > 0.0f || bandCut_[b] > kHoldCutDb) ? 1.0f : 0.0f;
            bank_.setActive(active);
        }

        updateLfo(transport_, n);
        // Edge FX: a change of effect (or Off) first fades the running one out (kFxSwitchSec), then fades the new
        // one in, so the wet signal never jumps from one effect to another.
        const int fxWant = getInt(kFx);
        if (fxRun_ != fxWant && (fxRun_ == kFxOff || fxFade_ <= 0.0f)) { fxRun_ = fxWant; fxSwitchReset(); }
        const FxSetup fx = fxSetup(fxRun_);
        if (fx.type == kFxOff) fxFade_ = 0.0f;         // nothing sounds: the next effect may start at once
        const float fxFadeTarget = fxRun_ == fxWant ? 1.0f : 0.0f;
        const float fxFadeStep = 1.0f / (kFxSwitchSec * (float)sampleRate_);
        float keyPeak = 0.0f, grMax = 0.0f;
        constexpr int kChunk = 32;   // the band gains are computed in dB every 32 samples (0.7 ms) and ramped in between
        static_assert(kChunk <= KeyBank::kMaxChunk && kChunk <= TargetBank::kMaxChunk, "chunk too long for the filter bank");
        for (int c0 = 0; c0 < n; c0 += kChunk)
        {
            const int m = std::min(n, c0 + kChunk) - c0;
            KeyBank::Buffers keyIn;
            float* key = keyIn[0];                // raw key
            float keyBand[kChunk];                // key inside Low..High (for the KEY meter)
            if (linked)
            {
                for (int i = 0; i < m; ++i) key[i] = L.ring[(start + (uint32_t)(c0 + i)) & kRingMask];
                keyBank_.split(keyIn, m, keyBands_);
                keyIdle_ = false;
            }
            else
            {
                for (int i = 0; i < m; ++i) key[i] = 0.0f;
                if (!keyIdle_) { keyBank_.reset(); keyIdle_ = true; }   // no key: skip the analysis
                for (int b = 0; b < kBands; ++b) for (int i = 0; i < m; ++i) keyBands_[b][0][i] = 0.0f;
            }

            // One envelope per band (Attack / Release). The cut:
            //   depth  = how far the key (all its bands inside Low..High together) is over Threshold, 0 at the
            //            threshold, 1 from kDepthSpanDb above it;
            //   shape  = 1 in the key's loudest band, falling to the floor (1 - Key Follow) for bands where the key is
            //            2 x kShapeHalfDb or more below that: Key Follow 100% cuts only where the key sounds, 0% the
            //            whole Low..High alike;
            //   cut    = amountToCutDb(Amount) x depth x shape x how much of the band lies inside Low..High.
            float gStart[kBands], gStep[kBands], bandDb[kBands];
            float keyPow = 0.0f, loudest = -120.0f;
            for (int i = 0; i < m; ++i) keyBand[i] = 0.0f;
            for (int b = 0; b < kBands; ++b)
            {
                float e = bandEnv_[b];
                const float w = weight_[b];
                if (w <= 0.0f) { bandEnv_[b] = 0.0f; bandDb[b] = -120.0f; continue; }   // outside Low..High
                for (int i = 0; i < m; ++i)
                {
                    const float x = keyBands_[b][0][i];
                    const float a = std::fabs(x);
                    e += (a > e ? dAtt : dRel) * (a - e);
                    keyBand[i] += w * x;
                }
                bandEnv_[b] = e = flushDenormal(e);
                bandDb[b] = gainToDb(e, -120.0f);
                keyPow += w * e * e;
                loudest = std::fmax(loudest, bandDb[b]);
            }
            const float cAtt = 1.0f - std::exp(-(float)m / (0.001f * get(kAttack) * (float)sampleRate_));
            const float cRel = 1.0f - std::exp(-(float)m / (0.001f * get(kRelease) * (float)sampleRate_));
            const float keyDb = 10.0f * std::log10(keyPow + 1e-12f);
            const float depth = mpc::clamp((keyDb - thresh) / kDepthSpanDb, 0.0f, 1.0f);
            const float shapeFloor = 1.0f - 0.01f * mpc::clamp(get(kKeyFollow), 0.0f, 100.0f);
            for (int b = 0; b < kBands; ++b)
            {
                const float w = weight_[b];
                // Outside Low..High: no cut. A band just moved out lets its cut go with Release (it is still computed,
                // see setActive above); once let go it is left alone.
                if (w <= 0.0f && bandCut_[b] <= kHoldCutDb)
                {
                    bandGain_[b] = 1.0f; bandCut_[b] = 0.0f; gStart[b] = 1.0f; gStep[b] = 0.0f;
                    continue;
                }
                // Spectral shape, never below the floor Key Follow leaves: 0% the whole range alike, 100% only where
                // the key sounds.
                const float floor = shapeFloor;
                const float shape = floor + (1.0f - floor) *
                                    mpc::clamp(1.0f + (bandDb[b] - loudest) / (2.0f * kShapeHalfDb), 0.0f, 1.0f);
                const float want = w > 0.0f ? w * maxCut * depth * shape : 0.0f;
                float gr = bandCut_[b];
                gr += (want > gr ? cAtt : cRel) * (want - gr);
                bandCut_[b] = gr = flushDenormal(gr);
                specCutMax_[b] = std::fmax(specCutMax_[b], gr);   // for the spectrum's cut zone
                grMax = std::fmax(grMax, gr);
                gStart[b] = bandGain_[b];
                gStep[b] = (dbToGain(-gr) - gStart[b]) / (float)m;
                bandGain_[b] = gStart[b] + gStep[b] * (float)m;
            }
            // KEY meter: the key inside Low..High, but never more than the raw key, so it drops the moment the key
            // stops (the band filters ring on for a few ms after it; the meter should not).
            float rawPk = 0.0f, bandPk = 0.0f;
            for (int i = 0; i < m; ++i) { rawPk = std::fmax(rawPk, std::fabs(key[i])); bandPk = std::fmax(bandPk, std::fabs(keyBand[i])); }
            keyPeak = std::fmax(keyPeak, std::fmin(rawPk, bandPk));

            TargetBank::Buffers x;
            for (int i = 0; i < m; ++i) { x[0][i] = inL[c0 + i]; x[1][i] = inR[c0 + i]; }
            bank_.split(x, m, bands_);   // the bands inside Low..High only
            // Output = all bands, each times its gain. The bands outside Low..High have gain 1 and are not computed:
            // together with the active bands they add up to allpassTotal(input), so
            //   output = allpassTotal(input) + sum over active bands of (gain - 1) x band.
            // Listen Band only: only the bands inside Low..High, each times weight x gain.
            // The spectrum's "before ducking" is allpassTotal(input) too, not the raw input: the output went through
            // the same filters, which delay the lows of a transient by a few ms, and measured against the raw input
            // that delay would show up as a cut on every kick even with no key. With all gains at 1 the two are
            // identical, so no key means no red zone.
            const bool band = listenMix_ > 0.0f || listenTarget > 0.0f;   // Band only heard (or fading)
            float y[2][kChunk] = {};       // the whole ducked track (Full track)
            float yb[2][kChunk] = {};      // Band only
            bank_.allpassTotal(x, m);
            for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < m; ++i) y[ch][i] = x[ch][i];
            for (int b = 0; b < kBands; ++b)
            {
                if (!bank_.bandOn(b)) continue;
                for (int ch = 0; ch < 2; ++ch)
                {
                    const float* bd = bands_[b][ch];
                    float g = gStart[b] - 1.0f;
                    if (!band)
                        for (int i = 0; i < m; ++i) { g += gStep[b]; y[ch][i] += g * bd[i]; }
                    else
                        for (int i = 0; i < m; ++i)
                        {
                            g += gStep[b];
                            const float wb = soloS[b] + soloD[b] * (float)(c0 + i + 1);
                            y[ch][i] += g * bd[i];
                            yb[ch][i] += wb * (g + 1.0f) * bd[i];
                        }
                }
            }
            if (fx.type != kFxOff)
            {
                // the effect's part is added to both, so Listen hears it either way
                float fxd[2][kChunk] = {};
                const float fadeS = fxFade_;
                const float fadeE = fxFadeTarget > fadeS ? std::fmin(fxFadeTarget, fadeS + fxFadeStep * (float)m)
                                                         : std::fmax(fxFadeTarget, fadeS - fxFadeStep * (float)m);
                edgeFx(fx, m, fxd, gStart, gStep, fadeS, fadeE);
                fxFade_ = fadeE;
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < m; ++i) { y[ch][i] += fxd[ch][i]; yb[ch][i] += fxd[ch][i]; }
            }

            // The spectrum compares the same path before and after the band gains: not the Output level and not
            // what Listen plays, so turning those does not paint a cut either.
            for (int i = 0; i < m; ++i)
            {
                const uint32_t rp = (ringPos_ + (uint32_t)(c0 + i)) & kSpecMask;
                ringIn_[rp] = 0.5f * (x[0][i] + x[1][i]);
                ringOut_[rp] = 0.5f * (y[0][i] + y[1][i]);
            }
            for (int i = 0; i < m; ++i)
            {
                const float og = nextOutGain();
                float l = y[0][i], r = y[1][i];
                if (band)
                {
                    listenMix_ = listenTarget > listenMix_ ? std::fmin(listenTarget, listenMix_ + listenStep)
                                                           : std::fmax(listenTarget, listenMix_ - listenStep);
                    l += listenMix_ * (yb[0][i] - l);
                    r += listenMix_ * (yb[1][i] - r);
                }
                outL[c0 + i] = l * og;
                outR[c0 + i] = r * og;
            }
        }
        ringPos_ += (uint32_t)n;
        if (fx.type == kFxOff) { fxGlowMax_ = 0.0f; fxAmtMax_ = 0.0f; for (int g = 0; g < 2; ++g) fxLevel_[g] = 0.0f; }
        updateMeters(n, keyPeak, grMax, linked ? kStatusLinked : kStatusNoSource);
        spectrumStep(linked ? &L : nullptr, false);
    }

    // ---------------------------------------------------------------- Edge FX
    // Colours the edge of the ducked range, as hard as it is ducked. Up to two groups of bands ("edges"): Top = the
    // upper edge of Low..High (High), Both = the bottom and the top edge, Zone = all of Low..High.
    // An edge is its outermost band (plus the next one inward when the outer band lies less than half inside the
    // range), and Width more bands inward: 0% that alone, 100% all of Low..High (Both: each edge up to the middle).
    // Each group's amount a (0..1) = its cut / kFxFullCutDb (Timing Release: how much the cut has let go instead),
    // held for Tail after it falls, then fading in 120 ms; ramped per chunk. With no key there is no effect, ever. Drive sets the character only; Mix x a sets how much of it you hear.
    //   Drive, Crush, Ring REPLACE the edge band (as it is after the cut) by its processed version, Mix x a being the
    //   dry/wet of that band: the duck stays, the ducked edge changes its sound.
    //   Drive: a soft saturator, level-normalised: Drive 0 nearly clean, 100 almost square, with some even colour.
    //   Crush: sample-and-hold and quantise: Drive 100 = about 2 bits and 1/30 of the rate.
    //   Ring:  the edge times a sine at the edge frequency; Drive glides it up on the hit (to 1.618 x).
    //   Bloom: ADDS overtones: the ducked range (all of Low..High, as it comes in) folded into harmonics (Drive: how
    //          many) and high-passed at High, as loud as Mix x a: the ducked sound comes back above the range.
    struct FxSetup
    {
        int type = kFxOff;
        int groups = 0;
        int b0[2] = {}, b1[2] = {};   // band range of each group
        float bw[moo::BandBank<2>::kBands] = {};   // each band's share in it (the band where Width's reach ends: a part)
        float hz[2] = {};             // its edge frequency (Ring carrier; Bloom's high-pass is hz[0])
        float drive = 0.0f, mix = 0.0f;
        int tail = 0;                 // samples
        bool swell = false;
    };

    // ---------------------------------------------------------------- LFO
    // Once per block: the LFO's value (-1..1) at the block start. Like the effect, it runs only from the key: while
    // the effect plays (a hit, and Tail after it); when the effect has died away it stops at 0 (the knobs as set),
    // and the next hit starts it from the top of its cycle. Free rates run from there; tempo rates take their phase
    // from the host's song position while it plays (so they sit on the beat), and run at its tempo when it is
    // stopped. S&H takes a new random value each cycle.
    void updateLfo(const mpc::Transport& tr, int n)
    {
        const int target = getInt(kLfoTarget);
        const bool active = fxActiveNow_;            // did the effect play in the last block?
        fxActiveNow_ = false;
        if (target == kLfoOff || !active) { lfoValue_ = 0.0f; lfoPhase_ = 0.0; lfoCycle_ = -1.0; return; }
        const LfoRate& r = kLfoRates[mpc::clamp(getInt(kLfoRate), 0, kNumLfoRates - 1)];
        double phase;
        if (r.hz > 0.0f)
        {
            phase = lfoPhase_;
            lfoPhase_ += r.hz * (double)n / sampleRate_;
        }
        else
        {
            const double bpm = (tr.valid && tr.tempoValid && tr.bpm > 1.0) ? tr.bpm : 120.0;
            if (tr.valid && tr.playing && tr.ppqValid) lfoPhase_ = tr.ppqPos / (double)r.beats;
            phase = lfoPhase_;
            lfoPhase_ += (double)n / sampleRate_ * bpm / 60.0 / (double)r.beats;
        }
        const double cyc = std::floor(phase);
        const float p = (float)(phase - cyc);
        if (cyc != lfoCycle_)
        {
            lfoCycle_ = cyc;
            lfoRand_ = lfoRand_ * 1664525u + 1013904223u;
            lfoHeld_ = (float)(lfoRand_ >> 8) / 8388608.0f - 1.0f;
        }
        if (lfoPhase_ > 1.0e6) lfoPhase_ -= std::floor(lfoPhase_);
        switch (getInt(kLfoShape))
        {
            case kShapeTri:     lfoValue_ = p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p; break;
            case kShapeSawUp:   lfoValue_ = 2.0f * p - 1.0f; break;
            case kShapeSawDown: lfoValue_ = 1.0f - 2.0f * p; break;
            case kShapeSquare:  lfoValue_ = p < 0.5f ? 1.0f : -1.0f; break;
            case kShapeSH:      lfoValue_ = lfoHeld_; break;
            default:            lfoValue_ = std::sin(6.2831853f * p); break;
        }
    }

    // Drive, Width, Mix (0..1) as the effect uses them: the knob, plus the LFO when it swings that one.
    float fxKnob(int param, int lfoTarget) const
    {
        float v = get(param) * 0.01f;
        if (getInt(kLfoTarget) == lfoTarget) v += 0.5f * get(kLfoDepth) * 0.01f * lfoValue_;
        return mpc::clamp(v, 0.0f, 1.0f);
    }

    // Which bands the effect works on (FX setup and Width's text use the same rule): Bloom and Zone all of
    // Low..High; Top the High edge; Both each edge. An edge is one band (two if the outer one is less than half
    // inside), plus Width's share of the rest (Both: each up to the middle). Width is continuous: the band where its
    // reach ends takes part by the fraction reached (bw, 0..1; 1 for every other band in a group), so the effect grows
    // smoothly into the range instead of in whole-band steps. Returns the number of groups (0: none).
    static int edgeBands(const float* weight, int edge, float width, bool bloom, int b0[2], int b1[2], float* bw)
    {
        for (int b = 0; b < kBands; ++b) bw[b] = 1.0f;
        int lo = -1, hi = -1;
        for (int b = 0; b < kBands; ++b) if (weight[b] > 0.0f) { if (lo < 0) lo = b; hi = b; }
        if (lo < 0) return 0;
        const int span = hi - lo + 1;
        const float r = std::max(0.0f, width * (float)((edge == kEdgeBoth ? span / 2 : span) - 1));
        const int reach = (int)std::floor(r);
        const float frac = r - (float)reach;
        auto lowEdge = [&](int& a, int& z) {
            a = lo; z = std::min(hi, lo + ((weight[lo] < 0.5f && lo < hi) ? 1 : 0) + reach);
            if (frac > 1e-4f && z < hi) bw[++z] = frac;
        };
        auto highEdge = [&](int& a, int& z) {
            z = hi; a = std::max(lo, hi - ((weight[hi] < 0.5f && hi > lo) ? 1 : 0) - reach);
            if (frac > 1e-4f && a > lo) bw[--a] = frac;
        };
        if (edge == kEdgeZone || bloom) { b0[0] = lo; b1[0] = hi; return 1; }
        if (edge == kEdgeBoth && hi - lo >= 2)
        {
            lowEdge(b0[0], b1[0]); highEdge(b0[1], b1[1]);
            if (b1[0] >= b0[1]) { b1[0] = b0[1] - 1; bw[b0[1]] = 1.0f; }   // the two edges meet in the middle
            return 2;
        }
        highEdge(b0[0], b1[0]);
        return 1;
    }

    FxSetup fxSetup(int type)
    {
        FxSetup f;
        f.type = type;
        if (f.type == kFxOff) return f;
        const float sr = (float)sampleRate_;
        const float hiHz = std::fmin(highHz_, 0.4f * sr);
        // Ring's tone at a low edge: under 150 Hz a ring modulator only pumps the level (a tremolo), so the tone is
        // taken octaves up from the edge (still in tune with it) until it is at least 150 Hz
        float loHz = lowHz_;
        if (f.type == kFxRing) while (loHz < kRingMinHz) loHz *= 2.0f;
        f.groups = edgeBands(weight_, getInt(kFxEdge), fxKnob(kFxWidth, kLfoWidth), f.type == kFxBloom, f.b0, f.b1, f.bw);
        if (f.groups == 0) { f.type = kFxOff; return f; }
        f.hz[0] = f.groups == 2 ? loHz : hiHz;
        f.hz[1] = hiHz;
        f.drive = fxKnob(kFxDrive, kLfoDrive);
        f.tail = (int)(get(kFxTail) * 0.001f * sr);
        f.mix = fxKnob(kFxMix, kLfoMix);
        f.swell = getInt(kFxTiming) == kTimingRelease;
        if (f.type == kFxBloom && f.hz[0] != fxBloomHz_)
        {
            fxBloomHz_ = f.hz[0];
            const auto c = BiquadCoeffs::highpass(sampleRate_, mpc::clamp(f.hz[0], 40.0f, 0.4f * sr), 0.9f);
            for (int ch = 0; ch < 2; ++ch) { fxHp_[ch][0].setCoeffs(c); fxHp_[ch][1].setCoeffs(c); }
        }
        return f;
    }

    // y: receives the effect's part of the chunk (added); gStart / gStep: the band gains as they were ramped into the
    // chunk; fadeS..fadeE: the effect-switch fade over the chunk (1 = fully on).
    void edgeFx(const FxSetup& f, int m, float (*y)[32], const float* gStart, const float* gStep, float fadeS, float fadeE)
    {
        const float sr = (float)sampleRate_;
        const float envAtt = 1.0f - std::exp(-1.0f / (0.002f * sr));
        const float envRel = 1.0f - std::exp(-1.0f / (0.060f * sr));
        const float D = f.drive;
        for (int g = 0; g < f.groups; ++g)
        {
            // how much: the group's deepest cut right now (or, Release Swell, how much it has let go)
            float cut = 0.0f;
            for (int b = f.b0[g]; b <= f.b1[g]; ++b) cut = std::fmax(cut, f.bw[b] * bandCut_[b]);
            float c = mpc::clamp(cut / kFxFullCutDb, 0.0f, 1.0f);
            // the recent peak of the cut follows it up at once and falls with a 250 ms time constant
            fxPeak_[g] = std::fmax(c, fxPeak_[g] * std::exp(-(float)m / (0.25f * sr)));
            if (f.swell) c = mpc::clamp(2.0f * (fxPeak_[g] - c), 0.0f, 1.0f);
            // Tail: a new high is taken at once and held for Tail; then the hold fades towards the cut (120 ms)
            if (c >= fxTail_[g]) { fxTail_[g] = c; fxTailLeft_[g] = f.tail; }
            else if (fxTailLeft_[g] > 0) fxTailLeft_[g] -= m;
            else fxTail_[g] = c + (fxTail_[g] - c) * std::exp(-(float)m / (0.12f * sr));
            const float amt = f.tail > 0 ? fxTail_[g] : c;
            const float target = f.mix * amt;              // the wet share (Bloom: the level of the overtones)
            const float w0 = fxLevel_[g], dw = (target - w0) / (float)m;
            fxLevel_[g] = target;
            fxGlowMax_ = std::fmax(fxGlowMax_, target * (0.35f + 0.65f * D));
            fxAmtMax_ = std::fmax(fxAmtMax_, amt);         // how hard the effect works, Mix aside: the icon shakes with it
            if (amt > 0.01f) fxActiveNow_ = true;

            // the source: Bloom the ducked range as it comes in; the others the edge as it is played (after the cut)
            // each band's share glides over the chunk (Width and its LFO move it without clicks)
            float bwS[kBands], bwD[kBands];
            for (int b = f.b0[g]; b <= f.b1[g]; ++b)
            {
                bwS[b] = fxBw_[b] < 0.0f ? f.bw[b] : fxBw_[b];
                bwD[b] = (f.bw[b] - bwS[b]) / (float)m;
            }
            float src[2][32];
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < m; ++i)
                {
                    float v = 0.0f;
                    if (f.type == kFxBloom)
                        for (int b = f.b0[g]; b <= f.b1[g]; ++b) v += weight_[b] * bands_[b][ch][i];
                    else
                        for (int b = f.b0[g]; b <= f.b1[g]; ++b)
                            v += (bwS[b] + bwD[b] * (float)(i + 1)) * (gStart[b] + gStep[b] * (float)(i + 1)) * bands_[b][ch][i];
                    src[ch][i] = v;
                }
            float env = fxEnv_[g];
            float ph = fxPhase_[g];
            for (int i = 0; i < m; ++i)
            {
                const float wet = (w0 + dw * (float)(i + 1)) * (fadeS + (fadeE - fadeS) * (float)(i + 1) / (float)m);
                const float pk = std::fmax(std::fabs(src[0][i]), std::fabs(src[1][i]));
                env += (pk > env ? envAtt : envRel) * (pk - env);
                if (f.type == kFxRing)
                {
                    const float hz = std::fmin(f.hz[g] * (1.0f + 0.618f * D * amt), 0.45f * sr);
                    ph += hz / sr; ph -= std::floor(ph);
                    const float car = 1.414f * std::sin(6.2831853f * ph);   // same loudness as the edge
                    for (int ch = 0; ch < 2; ++ch)
                    {
                        const float v = src[ch][i] * car;
                        fxDc_[g][ch] += 0.002f * (v - fxDc_[g][ch]);   // no sub rumble from the low sideband
                        y[ch][i] += wet * ((v - fxDc_[g][ch]) - src[ch][i]);
                    }
                    continue;
                }
                const float inv = 1.0f / (env + 1e-5f);
                for (int ch = 0; ch < 2; ++ch)
                {
                    const float u = src[ch][i] * inv;            // about -1..1 whatever the level
                    if (f.type == kFxCrush)
                    {
                        // sample-and-hold (rate down to 1/30) and quantise (down to ~2 bits), both by Drive
                        if (ch == 0)
                        {
                            fxHoldCount_[g] -= 1.0f;
                            if (fxHoldCount_[g] <= 0.0f) { fxHoldCount_[g] += 1.0f + 29.0f * D * D; fxHold_[g][0] = fxHold_[g][1] = 1e9f; }
                        }
                        if (fxHold_[g][ch] > 1e8f)
                        {
                            const float steps = std::exp2(10.0f - 8.5f * D);   // 1024 .. ~2.8 levels per unit
                            fxHold_[g][ch] = std::round(mpc::clamp(u, -1.5f, 1.5f) * steps) / steps;
                        }
                        y[ch][i] += wet * (env * fxHold_[g][ch] - src[ch][i]);
                    }
                    else if (f.type == kFxDriveT)
                    {
                        const float k = 1.0f + 11.0f * D;
                        const float t = fastTanh(k * u) / fastTanh(k);          // peak 1, like the edge itself
                        const float v = t + 0.3f * D * t * t;                   // a little even colour (DC removed)
                        fxDc_[g][ch] += 0.002f * (v - fxDc_[g][ch]);
                        y[ch][i] += wet * (env * (v - fxDc_[g][ch]) - src[ch][i]);
                    }
                    else                                         // Bloom: wavefold + octave, above High, added
                    {
                        const float k = 1.0f + 3.0f * D;
                        float v = std::sin(1.5707963f * k * u) + 0.6f * std::fabs(u);
                        v = fxHp_[ch][1].process(fxHp_[ch][0].process(v));
                        y[ch][i] += wet * env * v;
                    }
                }
            }
            fxEnv_[g] = flushDenormal(env);
            fxPhase_[g] = ph;
        }
        for (int b = 0; b < kBands; ++b) fxBw_[b] = -1.0f;           // a band out of the groups starts afresh
        for (int g = 0; g < f.groups; ++g) for (int b = f.b0[g]; b <= f.b1[g]; ++b) fxBw_[b] = f.bw[b];
    }

    // The FX page sketch: which icon (FX) goes where (Edge, Width, and Low / High as set), how bright (Mix), and how
    // hard it shakes (how much of the effect is heard right now; still with Live view Off).
    void publishFxIcons(float amtNow)
    {
        bool on[kFxIconPos] = {};
        const int type = getInt(kFx);
        int frame = 0;
        if (type != kFxOff && getInt(kMode) == kModeTarget)
        {
            // the sketch is kFxIconPos slots across 20 Hz..20 kHz; the icon is a strip of pattern over every slot the
            // effect works on: one band (5/6 octave) at the edge, wider with Width (Both: each edge up to the middle)
            auto slot = [](float hz) {
                const float n = std::log(mpc::clamp(hz, 20.0f, 20000.0f) / 20.0f) / std::log(1000.0f);
                return mpc::clamp((int)(n * kFxIconPos), 0, kFxIconPos - 1);
            };
            auto strip = [&](float fa, float fb, int s) {          // slots of fa..fb, at least 3, grown inward
                int a = slot(fa), b = slot(fb);
                while (b - a < 2) { if (s > 0 && b < kFxIconPos - 1) ++b; else if (a > 0) --a; else ++b; }
                for (int k = a; k <= b; ++k) on[k] = true;
            };
            const float lo = get(kLow), hi = get(kHigh);
            const int edge = getInt(kFxEdge);
            const float span = std::log(hi / lo), band = std::log(2.0f) * 5.0f / 6.0f;
            const float w = std::fmin(std::fmax(band, fxKnob(kFxWidth, kLfoWidth) * span * (edge == kEdgeBoth ? 0.5f : 1.0f)), span);
            if (edge == kEdgeZone || type == kFxBloom) strip(lo, hi, 0);
            else
            {
                strip(hi * std::exp(-w), hi, -1);
                if (edge == kEdgeBoth) strip(lo, lo * std::exp(w), 1);
            }
            // brightness: Mix, in kFxBright steps (0%: faint, 100%: full)
            const int bright = mpc::clamp((int)(fxKnob(kFxMix, kLfoMix) * kFxBright), 0, kFxBright - 1);
            // shake: from 10% of the effect's strength (Mix aside), 4 sizes up to 100%; it swings to one side and
            // the other every 2 updates (12.5 times a second, slow enough for the MPC's screen to show)
            int shake = 0;
            if (getInt(kMeters) == 1 && amtNow >= 0.10f)
            {
                const int size = mpc::clamp(1 + (int)((amtNow - 0.10f) / 0.90f * kFxShakeSizes), 1, kFxShakeSizes);
                fxShakeTick_ = (fxShakeTick_ + 1) & 3;
                shake = 2 * size - 1 + (fxShakeTick_ < 2 ? 0 : 1);
            }
            frame = 1 + ((type - 1) * kFxBright + bright) * kFxShakes + shake;
        }
        // these follow the knobs too, not only the audio: told to the host even with Live view Off
        const bool target = getInt(kMode) == kModeTarget;
        // Character and Width say what they do in the chosen effect, edge and band: re-show their text on a change
        const float textKey = (float)getInt(kFx) * 7.0f + (float)getInt(kFxEdge) + get(kLow) * 1.0e-3f + get(kHigh) * 1.0e-6f;
        if (textKey != fxTextKey_)
        {
            fxTextKey_ = textKey;
            notifyHostParameterChanged(kFxDrive);
            notifyHostParameterChanged(kFxWidth);
        }
        const int showEdge = (target && type != kFxBloom) ? 1 : 0;
        const int showWidth = (showEdge && getInt(kFxEdge) != kEdgeZone) ? 1 : 0;
        if (getInt(kFxShowEdge) != showEdge) { set(kFxShowEdge, (float)showEdge); notifyHostParameterChanged(kFxShowEdge); }
        if (getInt(kFxShowWidth) != showWidth) { set(kFxShowWidth, (float)showWidth); notifyHostParameterChanged(kFxShowWidth); }
        for (int k = 0; k < kFxIconPos; ++k)
        {
            const int v = on[k] ? frame : 0;
            if (getInt(kFxIcon0 + k) != v) { set(kFxIcon0 + k, (float)v); notifyHostParameterChanged(kFxIcon0 + k); }
        }
    }

    void fxReset()
    {
        for (int g = 0; g < 2; ++g)
        {
            fxLevel_[g] = fxEnv_[g] = fxPhase_[g] = fxPeak_[g] = fxHoldCount_[g] = fxTail_[g] = 0.0f;
            fxTailLeft_[g] = 0;
            fxHold_[g][0] = fxHold_[g][1] = 0.0f;
            fxDc_[g][0] = fxDc_[g][1] = 0.0f;
            fxHp_[g][0].reset(); fxHp_[g][1].reset();
        }
        fxGlowMax_ = 0.0f;
        fxBloomHz_ = -1.0f;   // recompute the high-pass (the rate may have changed)
        fxFade_ = 0.0f;
        for (int b = 0; b < kBands; ++b) fxBw_[b] = -1.0f;
    }

    // A new effect starts (the old one has faded out): clear what belongs to one effect, keep the cut's history
    // (peak, Tail) and the level envelope.
    void fxSwitchReset()
    {
        for (int g = 0; g < 2; ++g)
        {
            fxLevel_[g] = fxPhase_[g] = fxHoldCount_[g] = 0.0f;
            fxHold_[g][0] = fxHold_[g][1] = 0.0f;
            fxDc_[g][0] = fxDc_[g][1] = 0.0f;
            fxHp_[g][0].reset(); fxHp_[g][1].reset();
        }
        for (int b = 0; b < kBands; ++b) fxBw_[b] = -1.0f;
        fxBloomHz_ = -1.0f;
        fxFade_ = 0.0f;
    }

    // Low and High stop at each other, at least kMinBandRatio (1/3 octave) apart: the knob that was turned is held
    // back at the other one, and the host is told so the knob on screen shows where it stopped. When both changed
    // at once (a preset, a loaded project) High gives way.
    void holdBandOrder()
    {
        float lo = get(kLow), hi = get(kHigh);
        if (lo == seenLow_ && hi == seenHigh_) return;
        if (hi < lo * kMinBandRatio * 0.999f)
        {
            const bool lowTurned = lo != seenLow_ && hi == seenHigh_;
            constexpr float kMinHz = 20.0f, kMaxHz = 20000.0f;
            bool setLow = false, setHigh = false;
            if (lowTurned)
            {
                lo = hi / kMinBandRatio; setLow = true;
                if (lo < kMinHz) { lo = kMinHz; hi = lo * kMinBandRatio; setHigh = true; }
            }
            else
            {
                hi = lo * kMinBandRatio; setHigh = true;
                if (hi > kMaxHz) { hi = kMaxHz; lo = hi / kMinBandRatio; setLow = true; }
            }
            if (setLow)  { set(kLow, lo);  notifyHostParameterChanged(kLow); }
            if (setHigh) { set(kHigh, hi); notifyHostParameterChanged(kHigh); }
            requestDisplayUpdate();
            lo = get(kLow); hi = get(kHigh);   // as stored
        }
        seenLow_ = lo; seenHigh_ = hi;
    }

    // Low/High (glided per block so sweeps do not click) -> how much of each band lies inside Low..High (0..1).
    void updateBand()
    {
        const float sr = (float)sampleRate_;
        float lo = mpc::clamp(get(kLow), 20.0f, 0.45f * sr);
        float hi = mpc::clamp(get(kHigh), 20.0f, 0.45f * sr);
        if (hi < lo * kMinBandRatio) hi = std::fmin(lo * kMinBandRatio, 0.45f * sr);   // keep the band at least 1/3 octave wide
        if (lo > hi / kMinBandRatio) lo = hi / kMinBandRatio;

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

        const float l0 = std::log(lowHz_), l1 = std::log(highHz_);
        for (int b = 0; b < kBands; ++b)
        {
            float e0 = std::log(TargetBank::edge(b)), e1 = std::log(TargetBank::edge(b + 1));
            if (b == 0) e0 = std::log(10.0f);                  // the outer bands also hold what lies beyond 20 Hz / 20 kHz
            if (b == kBands - 1) e1 = std::log(30000.0f);
            weight_[b] = mpc::clamp((std::fmin(e1, l1) - std::fmax(e0, l0)) / (e1 - e0), 0.0f, 1.0f);
        }
        keyBank_.setActive(weight_);   // the key: only the bands inside Low..High (the target's: see processTarget)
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
        publishStep(kDuck, duckFrame(keyDb, gr));
        const float glowNow = mpc::clamp(fxGlowMax_, 0.0f, 1.0f);
        publishStep(kFxGlow, (int)std::lround(glowNow * (kFxGlowSteps - 1)));
        fxGlowMax_ = 0.0f;
        const float amtNow = mpc::clamp(fxAmtMax_, 0.0f, 1.0f);
        fxAmtMax_ = 0.0f;
        publishFxIcons(amtNow);
        if (getInt(kMeters) == 1 && analyzer_.ready() && specStage_ == 0) specStage_ = 1;   // start a spectrum update
    }

    // The cat's frame (see cat.py). Source: the key level, 0..31. Target: d = cut / Max Cut. Below 7% the cat rests
    // (frames 0..2, three pictures in turn); below half it winds up (3..7). From half up the cat punches, at 8 depths, and strong hits take turns between the
    // three punch pictures in turn: 8..15 attack, 16..23 attack (max), 24..31 rage. A hit is new once the cut has fallen below 45% since
    // the last one, so one long hit keeps its picture.
    int duckFrame(float keyDb, float gr)
    {
        if (getInt(kMode) == kModeKey)
            return (int)std::lround(mpc::clamp((keyDb - kMeterFloorDb) / -kMeterFloorDb, 0.0f, 1.0f) * (float)(kDuckFrames - 1));
        const float maxCut = std::fmin(amountToCutDb(get(kAmount) * 0.01f), kMeterMaxCutDb);
        const float d = maxCut > 0.1f ? mpc::clamp(gr / maxCut, 0.0f, 1.0f) : 0.0f;
        if (d < 0.07f)
        {
            // at rest: three pictures (frames 0..2). The next one each time the cat comes back, and every few
            // seconds while nothing happens.
            duckArmed_ = true;
            if (!duckResting_ || ++duckRestCount_ >= (int)(kCatIdleSeconds * kMeterRate))
            {
                duckIdle_ = (duckIdle_ + 1) % 3;
                duckRestCount_ = 0;
            }
            duckResting_ = true;
            return duckIdle_;
        }
        duckResting_ = false;
        if (d < 0.5f)
        {
            if (d < 0.45f) duckArmed_ = true;
            return 3 + (int)std::lround((d - 0.07f) / (0.5f - 0.07f) * 4.0f);    // winding up
        }
        if (duckArmed_) { duckPose_ = (duckPose_ + 1) % 3; duckArmed_ = false; }   // attack, attack (max), rage
        return 8 + 8 * duckPose_ + (int)std::lround((d - 0.5f) / 0.5f * 7.0f);
    }

    // Spectrum, kMeterRate times a second. The newest kN samples of the key, the input and the output are copied
    // at the SAME moment (stage 1), so the three pictures show the same instant; then three FFTs run, 5 butterfly
    // passes per audio block, and all 96 columns are published together. Each 23 ms window alone jumps up and down
    // from one update to the next (a column blinked), so the columns have ballistics: small changes are smoothed,
    // a real rise shows at once, a real fall is gone in ~0.2 s, and a column moves only past kSpecHyst steps (no
    // flicker between two neighbouring steps). A few float ops per band, 25 times a second.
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
            for (int b = 0; b < kBands; ++b) { specCutSnap_[b] = specCutMax_[b]; specCutMax_[b] = 0.0f; }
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
        // The key falls slower than the other columns: over Release (clamped to 0.25..0.5 s) instead of ~0.2 s, so a
        // short kick (in one or two windows only) stays readable. Rises and jitter as for the others (see glide).
        const float keyDecay = mpc::clamp(0.001f * get(kRelease), kSpecKeyMinDecay, kSpecKeyMaxDecay);
        const float keyDrop = 62.0f / (keyDecay * (float)kMeterRate);
        for (int b = 0; b < kSpecBands; ++b)
        {
            glide(showKey_[b], dbKey_[b], std::fmin(kSpecDropDb, keyDrop));
            glide(showIn_[b], dbIn_[b]);
            // The cut zone is the filter bank's real cut at this band's frequency (the deepest since the last update),
            // not before minus after from the FFT: the short window smears the lows, so a cut at 60..150 Hz showed up
            // at 20..50 Hz too. Not smoothed like the levels: it shows at once, at full depth, and lets go at
            // kSpecCutFallDb per update.
            const float cut = sourceMode ? 0.0f : modelCut(moo::SpectrumAnalyzer::bandCentre(b));
            showCut_[b] = cut >= showCut_[b] ? cut : std::fmax(cut, showCut_[b] - kSpecCutFallDb);
            showOut_[b] = showIn_[b] - showCut_[b];
        }
        const bool hideOutside = getInt(kHideOutside) == 1, hideCut = getInt(kHideCut) == 1, hideKey = getInt(kHideKey) == 1;
        for (int b = 0; b < kSpecBands; ++b)
        {
            if (sourceMode)   // a Source shows its own sound as the key; no bars
            {
                publishStep(kSpecKey0 + b, level(showKey_[b], getInt(kSpecKey0 + b)));
                publishStep(kSpecIn0 + b, 0);
                publishStep(kSpecOut0 + b, 0);
                continue;
            }
            // A Target shows what the key does to it: inside Low..High a lit bar (after ducking) under a mint zone
            // up to the level before ducking, i.e. exactly what was cut; outside the band the track as it is; and
            // over every band the key's own level as a mark. Layers hidden on the legend are published as 0 (none).
            const float fc = moo::SpectrumAnalyzer::bandCentre(b);
            const bool inBand = fc >= coefLow_ && fc <= coefHigh_;
            const int shownOut = getInt(kSpecOut0 + b);
            const int shownIn = getInt(kSpecIn0 + b);
            const int before = level(showIn_[b], inBand ? (shownIn > 0 ? shownIn : shownOut - kSpecLevels) : shownOut);
            publishStep(kSpecKey0 + b, hideKey ? 0 : level(showKey_[b], getInt(kSpecKey0 + b)));   // across the whole spectrum
            if (inBand)
            {
                const int after = std::min(level(showOut_[b], shownOut >= kSpecLevels ? shownOut - kSpecLevels : 0), before);
                publishStep(kSpecIn0 + b, hideCut ? 0 : before);
                publishStep(kSpecOut0 + b, after > 0 ? after + kSpecLevels : 0);
            }
            else
            {
                publishStep(kSpecIn0 + b, 0);
                publishStep(kSpecOut0 + b, hideOutside ? 0 : before);
            }
        }
    }

    // The cut (dB) the filter bank applies at hz: the bands' cuts, interpolated between band centres on a log scale.
    float modelCut(float hz) const
    {
        const float lf = std::log(hz);
        float prevL = 0.0f, prevC = 0.0f;
        for (int b = 0; b < kBands; ++b)
        {
            const float c = std::log(std::sqrt(TargetBank::edge(b) * TargetBank::edge(b + 1)));
            const float cut = weight_[b] > 0.0f ? specCutSnap_[b] : 0.0f;
            if (lf <= c) return b == 0 ? cut : prevC + (cut - prevC) * (lf - prevL) / (c - prevL);
            prevL = c; prevC = cut;
        }
        return prevC;
    }

    // Ballistics (see kSpecJitterDb). Starts from silence (-200 dB); the floor of the picture is -62 dB.
    static void glide(float& shown, float db, float maxDrop = kSpecDropDb)
    {
        db = std::fmax(db, -70.0f);
        shown = std::fmax(shown, -70.0f);
        const float d = db - shown;
        if (std::fabs(d) <= kSpecJitterDb) shown += kSpecSmooth * d;
        else if (d > 0.0f) shown = db;
        else shown += std::fmax(d, -maxDrop);
    }

    // The step for a level, kept at the shown step `last` while the level is within kSpecHyst steps of it.
    static int level(float db, int last)
    {
        const float steps = (db - (kSpecTopDb - kSpecStepDb * (kSpecLevels - 1))) / kSpecStepDb;
        const int r = mpc::clamp((int)std::lround(steps), 0, kSpecLevels - 1);
        if (last > 0 && r != 0 && std::fabs(steps - (float)last) < kSpecHyst) return last;
        return r;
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
    using TargetBank = moo::BandBank<2>;
    using KeyBank = moo::BandBank<1>;
    static constexpr int kBands = TargetBank::kBands;
    TargetBank bank_;                        // the target, L and R (phase compensated)
    KeyBank keyBank_;                        // the key (mono)
    bool keyIdle_ = false;
    int quietSamples_ = 0;                     // how long the track and the key have both been silent
    bool asleep_ = false;                      // the filter banks are skipped (see processTarget)

    // Nothing rings on: no band is cut, no effect sounds and no Tail is holding one (Sleep may start).
    bool settled() const
    {
        for (int b = 0; b < kBands; ++b) if (bandCut_[b] > 1.0e-3f) return false;
        for (int g = 0; g < 2; ++g) if (fxLevel_[g] > 1.0e-5f || fxTail_[g] > 1.0e-3f || fxTailLeft_[g] > 0) return false;
        return true;
    }
    TargetBank::Buffers bands_[kBands] = {};  // scratch: the target's bands
    KeyBank::Buffers keyBands_[kBands] = {};
    float bandEnv_[kBands] = {}, bandGain_[kBands] = {}, weight_[kBands] = {};
    float bandCut_[kBands] = {};             // each band's cut in dB, after Attack / Release
    float fxBw_[TargetBank::kBands] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };   // FX: each band's last share (-1: none)
    float specCutMax_[kBands] = {}, specCutSnap_[kBands] = {};   // the deepest cut per band since the last spectrum
    float lowHz_ = -1.0f, highHz_ = -1.0f, coefLow_ = -1.0f, coefHigh_ = -1.0f;
    float seenLow_ = -1.0f, seenHigh_ = -1.0f;   // Low / High as last checked by holdBandOrder()
    float outGain_ = 1.0f, outTarget_ = 1.0f;  // Level now and where it glides to
    float outCoef_ = 1.0f - std::exp(-1.0f / (kLevelGlideSec * 44100.0f));
    int runMode_ = -1;                         // the Mode being played (lags kMode while the switch fades)
    float modeGain_ = 1.0f;                    // the Mode switch fade
    float listenMix_ = 0.0f;                   // 0 Full track .. 1 Band only, faded
    float soloW_[kBands] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };   // Band only: the weights last played
    int fxRun_ = 0;                            // the Edge FX being played (lags kFx while a switch fades)
    float fxFade_ = 0.0f;                      // its switch fade, 0..1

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
    bool duckArmed_ = true;                      // the cat: ready for a new hit
    int duckPose_ = 2;                           // the last hit's picture: 0 attack, 1 attack (max), 2 rage
    bool duckResting_ = true;                    // the cat is at rest (frames 0..2) ...
    int duckIdle_ = 0, duckRestCount_ = 0;       // ... showing this rest picture, for this many updates
    float dbKey_[kSpecBands] = {}, dbIn_[kSpecBands] = {}, dbOut_[kSpecBands] = {};
    float showKey_[kSpecBands], showIn_[kSpecBands], showOut_[kSpecBands];   // after ballistics (see glide)
    float showCut_[kSpecBands] = {};          // the drawn cut zone, dB
    // Edge FX state: per group, its intensity, envelope, Ring phase and DC blockers; Bloom's high-pass per channel.
    float fxLevel_[2] = {}, fxEnv_[2] = {}, fxPhase_[2] = {}, fxDc_[2][2] = {};
    float fxPeak_[2] = {};                     // the recent peak of each group's cut (Timing Release)
    float fxTail_[2] = {};                     // each group's strength as Tail holds it
    int fxTailLeft_[2] = {};                   // samples of Tail left
    double lfoPhase_ = 0.0, lfoCycle_ = -1.0;  // the LFO: phase in cycles, the cycle S&H last sampled
    float lfoValue_ = 0.0f, lfoHeld_ = 0.0f;   // its value this block (-1..1), S&H's held value
    uint32_t lfoRand_ = 22222u;
    mpc::Transport transport_;                 // this block's transport (tempo, song position)
    bool fxActiveNow_ = false;
    std::vector<ProgramExtra> programExtra_;   // filled once in the constructor, read in reset()
    float fxTextKey_ = -1.0f;                  // FX / Edge / Low / High as Character's and Width's texts last showed                 // the effect played in this block (amount > 1%): the LFO runs
    float fxHoldCount_[2] = {}, fxHold_[2][2] = {};   // Crush: samples left to hold, the held values
    Biquad fxHp_[2][2];
    float fxBloomHz_ = -1.0f, fxGlowMax_ = 0.0f, fxAmtMax_ = 0.0f;
    int fxShakeTick_ = 0;

    int meterInterval_ = 2940, meterCount_ = 0;
    float meterKeyPeak_ = 0.0f, meterGrMax_ = 0.0f;
};

MPC_PLUGIN_ENTRY(ClawChain)
