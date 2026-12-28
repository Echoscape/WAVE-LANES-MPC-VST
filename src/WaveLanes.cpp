// Wave Lanes - wave-sequencing synth for MPC standalone (Wavestate-style lanes + Wavestation .syx).
// By ECHOSCAPE. SPDX-License-Identifier: MIT
//
// SOUND ENGINE
//   Every note runs a WAVE SEQUENCE built from five independent LANES (Wavestate-style):
//     Timing  - how long each step lasts (1/32 ... 1 bar, triplets and dotted values)
//     Wave    - which of 48 built-in waves plays (Saw, formant "Vox", FM bells/EPs, digital, chip...)
//     Pitch   - semitone offset per step
//     Shape   - per-step amplitude decay (0 = sustained, high = short pluck/chop)
//     Mod     - per-step filter modulation (scaled by "Mod Amount")
//   Each lane has its own LENGTH (1-8) and RANDOM amount, so lanes drift against each other and the
//   pattern keeps evolving instead of repeating.
//   Four LAYERS (A-D) play the sequence together, each with a wave offset, octave and level, mixed by
//   the VECTOR X/Y position (+ optional tempo-synced vector LFO): Wavestation-style vector synthesis.
//   Steps crossfade (Xfade). Timing follows the MPC tempo; "Lane Sync" = Key (restart on each note)
//   or Song (all voices share one sequence locked to the MPC's transport).
//
// WAVESTATION BANKS (.syx, .wsram, .fxb)
//   Any Wavestation file in Content/SysEx/, <drive>/Wave Lanes/SysEx/ or <drive>/Wavestation/ (sub-folders
//   too) appears in "WS Bank". Program banks, wave-sequence banks, All Data dumps, single programs,
//   Korg Legacy Collection .wsram RAM banks and Wavestation VST .fxb banks are all read.
//   * WS Patch picks a program: each of its 1, 2 or 4 oscillators plays its own wave sequence (or a
//     single wave) with its own timing, mixed by the program's vector envelope plus the joystick, with
//     the program's amp envelope and cutoff (or the panel knobs: Patch Env = Knobs). Lanes are idle.
//   * Syx Seq (with WS Patch Off) replaces the Time and Wave lanes with one wave sequence; the Pitch,
//     Shape and Mod lanes still apply on top.
//   Korg's ROM waves are not included: each Wavestation wave number plays a stand-in built-in wave, or
//   your own single-cycle WAV at Content/Wavestation/<number>.wav.
//
// MPCe PADS (1.4, MPC Live III and XL, off by default)
//   Each corner of a pad brings one layer of the vector mix to the front, clockwise A, B, C, D like the
//   joystick. Hit = the corner you strike stays for the whole note; Slide = the finger blends the corners.
//   The position arrives as MPE (pitch bend and CC 74 on the note's own channel), so the track's MPE must be on.
//
// SIGNAL FLOW
//   per voice: 4 layer oscillators (band-limited wavetables) -> step shape -> filter -> amp env -> pan
//   master:    drive -> ping-pong delay (tempo synced) -> reverb -> output

#include "mpc_plugin.h"
#include "dsp/math.h"
#include "dsp/wav.h"
#include "dsp/mpe.h"
#include "mpce_pads.h"
#include "Waves.h"
#include "WavestationImport.h"
#include "WsWaves.h"

#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <dirent.h>
#include <memory>
#include <mutex>
#include <sys/stat.h>
#include <string>
#include <thread>
#include <vector>

using namespace mpc::dsp;

namespace wlp {

constexpr double kSR = 44100.0;     // MPC host rate (fixed)
constexpr int kVoices = 8;
constexpr int kLayers = 4;
constexpr int kLanes = 5;
constexpr int kSteps = 8;      // per lane (two lanes per Q-Link page)
constexpr int kCtrl = 32;
constexpr int kMaxSyx = 128;      // wave sequences listed per bank file
constexpr int kMaxPatches = 128;  // programs listed per bank file
constexpr int kMaxFiles = 2048;

enum Lane { lTiming = 0, lWave, lPitch, lShape, lMod };
static const char* const kLaneNames[kLanes] = { "Time", "Wave", "Pitch", "Shape", "Mod" };

enum Global
{
    gOutput = 0, gVecX, gVecY, gVecLfo, gVecDepth, gLaneSync, gSwing, gGlide, gAttack, gRelease,
    gCutoff, gReso, gModAmt, gDrive, gXfade, gDelayMix, gDelayTime, gReverbMix, gSyxSeq, gSyxSpeed,
    gDetune,
    kNumGlobals
};
constexpr int kLayerBase = kNumGlobals;                    // per layer: wave offset, octave, level
constexpr int kLaneCfgBase = kLayerBase + kLayers * 3;     // per lane: length, random
constexpr int kStepBase = kLaneCfgBase + kLanes * 2;       // per lane: 16 step values
constexpr int kExtraBase = kStepBase + kLanes * kSteps;     // added in 1.1 (kept last so older indices hold)
enum Extra { xBank = 0, xPatch, xVecEnv, xPatchEnv, xSyxClock, xInfo, kNumExtras };
constexpr int kViewBase = kExtraBase + kNumExtras;          // added in 1.2: display-only, drive the LANES screen
enum View { vLane0 = 0, vWave = vLane0 + kLanes, vLayer0, vMix0 = vLayer0 + kLayers, vBpm0 = vMix0 + kLayers, kNumViews = vBpm0 + 3 };
constexpr int kViewIdle = 49;                                // wave view frame for "nothing playing"
constexpr int kViewUser = 48;                                // wave view frame for a Wavestation / user table
constexpr int kModBase = kViewBase + kNumViews;               // added in 1.3: LFOs, mod envelope, mod matrix
constexpr int kModSlots = 6;
enum ModP { mLfo1Shape = 0, mLfo1Rate, mLfo1Sync, mLfo2Shape, mLfo2Rate, mLfo2Sync, mEnvA, mEnvD, mEnvS, mSlot0 };
constexpr int kNumModParams = mSlot0 + kModSlots * 3;
constexpr int kNumParams = kModBase + kNumModParams;
inline int modP(int m) { return kModBase + m; }
inline int slotP(int slot, int k) { return kModBase + mSlot0 + slot * 3 + k; }   // k: 0 source, 1 destination, 2 amount

// added in 1.4, after the MPE parameters, counted from pad_ (what addPads() returned)
enum PadP { ppOn = 0, ppStyle, ppLayer, ppAmt = ppLayer + 4, ppCorner, ppX, ppY, ppPress, ppWave, kNumPadParams = ppWave + 4 };
enum PadState { psOff = 0, psReady, psCorner };              // Pad Corner readout: Off, Ready, then the four corners

enum ModSrc { sOff = 0, sLfo1, sLfo2, sEnv, sVel, sWheel, sPressure, sModLane, sRandom, sKey, kNumSrc };
static const std::vector<std::string> kSrcNames = { "Off", "LFO 1", "LFO 2", "Mod Env", "Velocity", "Mod Wheel", "Aftertouch", "Mod Lane", "Note Random", "Key Track" };
enum ModDst { dOff = 0, dPitch, dVibrato, dCutoff, dReso, dVecX, dVecY, dLevel, dPan, dDetune, dLfo1Depth, dLfo2Depth, kNumDst };
static const std::vector<std::string> kDstNames = { "Off", "Pitch", "Vibrato", "Cutoff", "Resonance", "Vector X", "Vector Y", "Level", "Pan", "Detune", "LFO 1 Depth", "LFO 2 Depth" };
static const std::vector<std::string> kLfoShapes = { "Sine", "Triangle", "Saw Up", "Saw Down", "Square", "S&H", "Smooth Rnd", "Arp Steps" };
static const std::vector<std::string> kLfoRates = { "1/32", "1/16T", "1/16", "1/8T", "1/8", "1/8.", "1/4T", "1/4", "1/2", "1 Bar", "2 Bars", "4 Bars", "8 Bars" };
static const double kLfoBeats[] = { 0.125, 1.0 / 6.0, 0.25, 1.0 / 3.0, 0.5, 0.75, 2.0 / 3.0, 1.0, 2.0, 4.0, 8.0, 16.0, 32.0 };
inline int extraP(int e) { return kExtraBase + e; }
inline int viewP(int v) { return kViewBase + v; }
inline int layerP(int l, int k) { return kLayerBase + l * 3 + k; }
inline int laneLen(int lane) { return kLaneCfgBase + lane * 2; }
inline int laneRnd(int lane) { return kLaneCfgBase + lane * 2 + 1; }
inline int stepP(int lane, int s) { return kStepBase + lane * kSteps + s; }

static const double kTimingBeats[] = { 0.125, 1.0 / 6.0, 0.25, 0.375, 1.0 / 3.0, 0.5, 0.75, 1.0, 2.0, 4.0 };
static const std::vector<std::string> kTimingNames = { "1/32", "1/16T", "1/16", "1/16.", "1/8T", "1/8", "1/8.", "1/4", "1/2", "1 Bar" };
enum { T32 = 0, T16T, T16, T16D, T8T, T8, T8D, T4, T2, T1 };
static const double kDelayBeats[] = { 0.25, 0.5, 0.75, 1.0, 1.0 / 3.0 };
static const double kVecLfoBeats[] = { 0.0, 2.0, 4.0, 8.0, 16.0, 1.0 };
static const double kSyxSpeed[] = { 0.25, 0.5, 1.0, 2.0, 4.0 };

struct Rng
{
    uint32_t s = 0x2545F491u;
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float uni() { return (float)(next() >> 8) * (1.0f / 16777216.0f); }
};

// One step's resolved values
struct StepVals
{
    int   wave = 0;          // wave table index (before layer offset)
    float pitch = 0.0f;      // semitones
    float shape = 0.0f;      // 0..1
    float mod = 0.0f;        // 0..1
    float level = 1.0f;
    float xfade = 0.0f;      // 0..1 of step length
    double beats = 0.25;     // step length
};

// Sequence playhead (one per voice in Key sync, one shared in Song sync)
struct SeqState
{
    int    pos[kLanes] = {};
    int    shown[kLanes] = { -1, -1, -1, -1, -1 };   // the step each lane last played (after Random)
    bool   started = false;
    double nextBeat = 0.0;
    double clock = 0.0;      // Key sync: beats since note-on
    struct Head { int pos = -1, dir = 1, loopsLeft = 0; bool done = false; } head;   // Wavestation sequence
    Rng    rng;
    void reset(double at)
    {
        for (int& p : pos) p = -1;
        for (int& p : shown) p = -1;
        started = false; nextBeat = at; clock = at;
        head = Head();
    }
};

// A Wavestation oscillator, resolved for playback
struct WsLayer
{
    bool  seq = false;
    int   table = 0;                 // single wave (when !seq)
    float pitch = 0.0f;              // oscillator coarse + fine, semitones
    std::vector<StepVals> steps;     // wave sequence (wave = table index)
    int   loopStart = 0, loopEnd = 0, loopCount = 0;
    bool  backForth = false;
};

// What the audio thread plays from a bank: a whole program, or one sequence for the lanes
struct WsSound
{
    bool  patch = false;
    int   numLayers = 1;
    WsLayer layer[4];
    float att = 0.005f, d1 = 0.1f, d2 = 0.1f, rel = 0.2f;     // program amp envelope (seconds)
    float l0 = 0.0f, l1 = 1.0f, l2 = 1.0f, l3 = 1.0f;         // its levels (0..1)
    float cutoff = 18000.0f;
    bool  vecEnv = false;
    float vx[5] = {}, vy[5] = {}, seg[4] = {};                // vector envelope points (-1..1) and times
    int   vecLoop = 0, vecRepeats = 0;
};

// Next step index of a Wavestation sequence (loops, loop count, back-and-forth, play-through)
inline int nextStep(SeqState::Head& h, const WsLayer& q)
{
    const int n = (int)q.steps.size();
    if (n <= 0) return 0;
    if (!h.done)
    {
        if (h.pos < 0) { h.pos = 0; h.loopsLeft = q.loopCount; h.dir = 1; }
        else
        {
            const int next = h.pos + h.dir;
            const bool looping = q.loopCount != 0 && (q.loopCount == 127 || h.loopsLeft > 0);
            if (h.dir > 0 && h.pos >= q.loopEnd && looping)
            {
                if (q.loopCount != 127) --h.loopsLeft;
                if (q.backForth && q.loopEnd > q.loopStart) { h.dir = -1; h.pos = h.pos - 1; }
                else h.pos = q.loopStart;
            }
            else if (h.dir < 0 && h.pos <= q.loopStart) { h.dir = 1; h.pos = std::min(q.loopStart + 1, n - 1); }
            else if (next >= n) h.done = true;          // played through: hold the last step
            else h.pos = next;
        }
    }
    return mpc::clamp(h.pos, 0, n - 1);
}

struct Svf
{
    float ic1 = 0, ic2 = 0, a1 = 1, a2 = 0, a3 = 0;
    void reset() { ic1 = ic2 = 0.0f; }
    void set(float cutoff, float k)
    {
        const float g = std::tan(kPi * clamp(cutoff, 20.0f, 19000.0f) / (float)kSR);
        a1 = 1.0f / (1.0f + g * (g + k)); a2 = g * a1; a3 = g * a2;
        kk = k;
    }
    inline float lp(float x)
    {
        const float v3 = x - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1; ic2 = 2.0f * v2 - ic2;
        return v2;
    }
    float kk = 1.4f;
};

struct LayerOsc
{
    double ph = 0.0, phOld = 0.0;
    float  inc = 0.0f, incOld = 0.0f;
    int    table = 0, tableOld = 0, lvl = 0, lvlOld = 0;
    float  semiOff = 0.0f;                                  // patch mode: oscillator + step tuning
    // patch mode: each oscillator steps through its own sequence
    SeqState::Head head;
    double next = 0.0;                                      // beat of its next step
    float  xf = 1.0f, xfInc = 1.0f, level = 1.0f, levelTarget = 1.0f;
};

struct Voice
{
    bool   active = false, held = false;
    int    note = 60, ch = 0;
    float  vel = 1.0f;
    float  press = 0.0f, slide = 0.0f, bend = 0.0f;         // 1.4 per-note expression; a released note keeps its last values
    float  padW[4] = {};                                    // strength of each pad corner
    uint32_t age = 0;
    float  amp = 0.0f;           // amp envelope value
    bool   releasing = false;
    float  shapeEnv = 1.0f, shapeCoef = 1.0f, shapeAtt = 1.0f;
    float  level = 1.0f, levelTarget = 1.0f;
    float  xf = 1.0f, xfInc = 1.0f;
    float  semis = 60.0f, semisTarget = 60.0f;
    float  modVal = 0.0f;
    float  pan = 0.0f;
    StepVals cur;
    SeqState seq;
    LayerOsc osc[kLayers];
    Svf    svf;
    int    ctr = 0;
    float  gain_[kLayers] = {};
    // patch mode
    float  vt = 0.0f;                                       // seconds since note-on (vector envelope)
    int    envStage = 0;                                    // program amp env: 0 attack, 1 d1, 2 d2, 3 sustain
    float  env = 0.0f;
    // 1.3 modulation
    double lfoPh[2] = { 0.0, 0.0 };                         // Key-sync LFO phases (cycles)
    long   lfoCycle[2] = { -1, -1 };
    float  lfoRnd[2][2] = { { 0.0f, 0.0f }, { 0.0f, 0.0f } }; // previous / next random value per LFO
    float  modEnv = 0.0f; int modEnvStage = 0;               // 0 attack, 1 decay, 2 sustain
    float  noteRnd = 0.0f;
    float  mSemis = 0.0f, mOct = 0.0f, mReso = 0.0f, mVecX = 0.0f, mVecY = 0.0f, mLevel = 1.0f, mPan = 0.0f, mDetune = 0.0f;
};

struct Comb
{
    std::vector<float> buf; int idx = 0; float store = 0.0f;
    void prepare(int n) { buf.assign((size_t)(n < 1 ? 1 : n), 0.0f); idx = 0; store = 0.0f; }
    void reset() { std::fill(buf.begin(), buf.end(), 0.0f); store = 0.0f; }
    inline float process(float x, float fb, float damp)
    {
        const float o = buf[(size_t)idx];
        store = o + (store - o) * damp;
        buf[(size_t)idx] = x + store * fb;
        if (++idx >= (int)buf.size()) idx = 0;
        return o;
    }
};
struct Allpass
{
    std::vector<float> buf; int idx = 0;
    void prepare(int n) { buf.assign((size_t)(n < 1 ? 1 : n), 0.0f); idx = 0; }
    void reset() { std::fill(buf.begin(), buf.end(), 0.0f); }
    inline float process(float x)
    {
        const float b = buf[(size_t)idx];
        buf[(size_t)idx] = x + b * 0.5f;
        if (++idx >= (int)buf.size()) idx = 0;
        return b - x;
    }
};


} // namespace wlp

using namespace wlp;

// =============================================================================================
class WaveLanes : public mpc::Plugin
{
public:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo info;
        info.name         = "Wave Lanes";
        info.vendor       = "ECHOSCAPE";
        info.uniqueId     = MPC_FOURCC(kUid[0], kUid[1], kUid[2], kUid[3]);   // must match plugin.json "uid"
        info.version      = 1400;
        info.isInstrument = true;
        info.numInputs    = 0;
        info.numOutputs   = 2;
        return info;
    }

    WaveLanes() : mpc::Plugin(makeInfo())
    {
        lib_.build();
        scanFiles();

        using namespace mpc;
        addParam(floatParam ("output",    "Output",     -24.0f, 6.0f, -3.0f, "dB", 1));
        addParam(floatParam ("vecx",      "Vector X",   -100.0f, 100.0f, 0.0f, "", 0));
        addParam(floatParam ("vecy",      "Vector Y",   -100.0f, 100.0f, 0.0f, "", 0));
        addParam(choiceParam("veclfo",    "Vector LFO", { "Off", "2 Beats", "1 Bar", "2 Bars", "4 Bars", "1 Beat" }, 0));
        addParam(floatParam ("vecdepth",  "Vec Depth",  0.0f, 100.0f, 60.0f, "%", 0));
        addParam(choiceParam("lanesync",  "Lane Sync",  { "Key", "Song" }, 0));
        addParam(floatParam ("swing",     "Swing",      0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam ("glide",     "Glide",      0.0f, 500.0f, 0.0f, "ms", 0));
        addParam(floatParam ("attack",    "Attack",     0.0f, 2000.0f, 2.0f, "ms", 0));
        addParam(floatParam ("release",   "Release",    5.0f, 4000.0f, 250.0f, "ms", 0));
        addParam(logParam   ("cutoff",    "Cutoff",     60.0f, 18000.0f, 9000.0f, "Hz", 0));
        addParam(floatParam ("reso",      "Resonance",  0.0f, 100.0f, 15.0f, "%", 0));
        addParam(floatParam ("modamt",    "Mod Amount", -100.0f, 100.0f, 40.0f, "%", 0));
        addParam(floatParam ("drive",     "Drive",      0.0f, 100.0f, 0.0f, "%", 0));
        addParam(floatParam ("xfade",     "Xfade",      0.0f, 100.0f, 10.0f, "%", 0));
        addParam(floatParam ("delaymix",  "Delay Mix",  0.0f, 100.0f, 15.0f, "%", 0));
        addParam(choiceParam("delaytime", "Delay Time", { "1/16", "1/8", "1/8 D", "1/4", "1/8T" }, 2));
        addParam(floatParam ("reverbmix", "Reverb Mix", 0.0f, 100.0f, 20.0f, "%", 0));
        addParam(intParam   ("syxseq",    "Syx Seq",    0, kMaxSyx, 0));        // 0 = Off; names come from the bank
        addParam(choiceParam("syxspeed",  "Syx Speed",  { "x0.25", "x0.5", "x1", "x2", "x4" }, 2));
        addParam(floatParam ("detune",    "Detune",     0.0f, 50.0f, 6.0f, "ct", 0));

        static const int   defOff[kLayers] = { 0, 8, 16, 41 };
        static const int   defOct[kLayers] = { 0, 1, 0, -1 };
        static const float defLvl[kLayers] = { 0.0f, -9.0f, -6.0f, -9.0f };
        const char* L = "ABCD";
        for (int l = 0; l < kLayers; ++l)
        {
            const std::string n(1, L[l]), id = std::string(1, (char)('a' + l));
            addParam(intParam  ((id + "_wave").c_str(), (n + " Wave").c_str(), 0, wl::kNumWaves - 1, defOff[l]));
            addParam(intParam  ((id + "_oct").c_str(), (n + " Octave").c_str(), -2, 2, defOct[l]));
            addParam(floatParam((id + "_level").c_str(), (n + " Level").c_str(), -48.0f, 6.0f, defLvl[l], "dB", 1));
        }
        static const int defLen[kLanes] = { 8, 7, 8, 5, 6 };
        for (int ln = 0; ln < kLanes; ++ln)
        {
            const std::string n = kLaneNames[ln], id = "lane" + std::to_string(ln);
            addParam(intParam  ((id + "_len").c_str(), (n + " Length").c_str(), 1, kSteps, defLen[ln]));
            addParam(floatParam((id + "_rnd").c_str(), (n + " Random").c_str(), 0.0f, 100.0f, 0.0f, "%", 0));
        }
        static const int defWave[16]  = { 0, 17, 10, 45, 8, 21, 35, 0, 17, 10, 45, 8, 21, 35, 0, 17 };
        static const int defPitch[16] = { 0, 12, 7, 0, 3, 12, 10, 7, 0, 12, 7, 0, 3, 12, 10, 7 };
        static const int defShape[16] = { 20, 70, 50, 70, 40, 20, 70, 50, 20, 70, 50, 70, 40, 20, 70, 50 };
        static const int defMod[16]   = { 80, 20, 50, 10, 60, 30, 80, 20, 50, 10, 60, 30, 80, 20, 50, 10 };
        for (int s = 0; s < kSteps; ++s)
            addParam(choiceParam(("t_" + std::to_string(s + 1)).c_str(), ("Time " + std::to_string(s + 1)).c_str(), kTimingNames, T16));
        for (int s = 0; s < kSteps; ++s)
            addParam(intParam(("w_" + std::to_string(s + 1)).c_str(), ("Wave " + std::to_string(s + 1)).c_str(), 0, wl::kNumWaves - 1, defWave[s]));
        for (int s = 0; s < kSteps; ++s)
            addParam(intParam(("p_" + std::to_string(s + 1)).c_str(), ("Pitch " + std::to_string(s + 1)).c_str(), -24, 24, defPitch[s]));
        for (int s = 0; s < kSteps; ++s)
            addParam(intParam(("s_" + std::to_string(s + 1)).c_str(), ("Shape " + std::to_string(s + 1)).c_str(), 0, 100, defShape[s]));
        for (int s = 0; s < kSteps; ++s)
            addParam(intParam(("m_" + std::to_string(s + 1)).c_str(), ("Mod " + std::to_string(s + 1)).c_str(), 0, 100, defMod[s]));

        addParam(intParam   ("wsbank",    "WS Bank",    1, kMaxFiles, 1));
        addParam(intParam   ("wspatch",   "WS Patch",   0, kMaxPatches, 0));     // 0 = Off (lanes)
        addParam(boolParam  ("vecenv",    "Vec Env",    true));
        addParam(choiceParam("patchenv",  "Patch Env",  { "Patch", "Knobs" }, 0));
        addParam(choiceParam("syxclock",  "Syx Clock",  { "MIDI Clock", "Fit 1/16" }, 0));
        {
            mpc::Param info = intParam("wsinfo", "WS Info", 0, 999, 0);
            info.automatable = false;
            addParam(info);
        }

        // 1.2: display-only parameters behind the LANES screen (playheads, scopes, mix meters, BPM digits)
        auto view = [this](const std::string& id, const std::string& name, int lo, int hi, int def)
        { mpc::Param v = intParam(id.c_str(), name.c_str(), lo, hi, def); v.automatable = false; addParam(v); };
        for (int ln = 0; ln < kLanes; ++ln)
            view(std::string("view_") + kLaneNames[ln], std::string(kLaneNames[ln]) + " Lane View", 0, kSteps, 0);
        view("view_wave", "Wave Scope", 0, kViewIdle, kViewIdle);
        for (int l = 0; l < kLayers; ++l) view(std::string("view_layer") + (char)('a' + l), std::string(1, (char)('A' + l)) + " Scope", 0, kViewIdle, kViewIdle);
        for (int l = 0; l < kLayers; ++l) view(std::string("view_mix") + (char)('a' + l), std::string(1, (char)('A' + l)) + " Mix View", 0, 20, 0);
        for (int d = 0; d < 3; ++d) view("view_bpm" + std::to_string(d), "BPM Digit " + std::to_string(d + 1), 0, 10, 10);

        // 1.3: modulation (kept last so every older index holds)
        addParam(choiceParam("lfo1shape", "LFO 1 Shape", kLfoShapes, 0));
        addParam(choiceParam("lfo1rate",  "LFO 1 Rate",  kLfoRates, 7));
        addParam(choiceParam("lfo1sync",  "LFO 1 Sync",  { "Song", "Key" }, 0));
        addParam(choiceParam("lfo2shape", "LFO 2 Shape", kLfoShapes, 1));
        addParam(choiceParam("lfo2rate",  "LFO 2 Rate",  kLfoRates, 9));
        addParam(choiceParam("lfo2sync",  "LFO 2 Sync",  { "Song", "Key" }, 0));
        addParam(floatParam ("menva",     "Mod Env Attack",  0.0f, 4000.0f, 10.0f, "ms", 0));
        addParam(floatParam ("menvd",     "Mod Env Decay",   5.0f, 8000.0f, 600.0f, "ms", 0));
        addParam(floatParam ("menvs",     "Mod Env Sustain", 0.0f, 100.0f, 0.0f, "%", 0));
        for (int k = 0; k < kModSlots; ++k)
        {
            const std::string n = "Slot " + std::to_string(k + 1);
            const std::string id = "mod" + std::to_string(k + 1);
            addParam(choiceParam((id + "src").c_str(), (n + " Source").c_str(), kSrcNames, 0));
            addParam(choiceParam((id + "dst").c_str(), (n + " Dest").c_str(), kDstNames, 0));
            addParam(floatParam ((id + "amt").c_str(), (n + " Amount").c_str(), -100.0f, 100.0f, 0.0f, "%", 0));
        }

        if (numParams() != kNumParams) mpc::log("WaveLanes: parameter count mismatch");
        for (int v = 0; v < kNumViews; ++v) viewShown_[v] = getInt(viewP(v));
        if (!files_.empty()) loadBank(0);
        addPrograms();

        // 1.4: per-note expression and the pad corners. Appended last; programs stop before these, so changing the
        // program never switches the pads.
        mpc::MpeOptions o;
        o.destinations = { "Cutoff", "Resonance", "Vector X", "Vector Y", "Level" };
        o.pressDest = 0; o.pressDepth = 40.0f; o.slideDest = 3; o.slideDepth = 60.0f;
        enableMpe(o);
        addPads();
        worker_ = std::thread([this] { while (!quit_.load()) { std::this_thread::sleep_for(std::chrono::milliseconds(36)); showPads(); } });
    }

    ~WaveLanes() override { quit_ = true; if (worker_.joinable()) worker_.join(); }

    void addPads()
    {
        using namespace mpc;
        static const char* const id[4] = { "tl", "tr", "ll", "lr" };
        static const char* const nm[4] = { "Top Left", "Top Right", "Low Left", "Low Right" };
        static const int layer[4] = { 0, 1, 3, 2 };                         // clockwise, like the joystick
        pad_ = addParam(boolParam("pad_on", "MPCe Pads", false));
        addParam(choiceParam("pad_style", "Pad Style", { "Hit", "Slide" }, 0));
        for (int c = 0; c < 4; ++c) addParam(choiceParam((std::string("pad_l_") + id[c]).c_str(), nm[c], { "A", "B", "C", "D" }, layer[c]));
        addParam(floatParam("pad_amt", "Pad Amount", 0.0f, 100.0f, 100.0f, "%", 0));
        // what the pads are doing, for the screen only
        auto show = [this](Param q) { q.automatable = false; addParam(q); };
        show(choiceParam("pad_corner", "Pad Corner", { "Off", "Ready", "Top Left", "Top Right", "Low Left", "Low Right" }, 0));
        show(floatParam("pad_x", "Pad X", -100.0f, 100.0f, 0.0f, "", 0));
        show(floatParam("pad_y", "Pad Y", -100.0f, 100.0f, 0.0f, "", 0));
        show(floatParam("pad_press", "Pad Press", 0.0f, 100.0f, 0.0f, "%", 0));
        for (int c = 0; c < 4; ++c) show(intParam((std::string("pad_w_") + id[c]).c_str(), (std::string(nm[c]) + " Scope").c_str(), 0, kViewIdle, kViewIdle));
    }

    // The pad picture and readouts are parameters the plugin moves itself, so the MPC must be told, off the audio thread.
    void showPads()
    {
        const bool on = getBool(pad_ + ppOn);
        const int k = shCorner_.load();
        auto put = [this](int i, float v) { if (std::fabs(get(i) - v) > 0.5f) { set(i, v); notifyHostParameterChanged(i); } };
        put(pad_ + ppCorner, (float)(!on ? psOff : k < 0 ? psReady : psCorner + k));
        put(pad_ + ppX, on ? shX_.load() * 100.0f : 0.0f);
        put(pad_ + ppY, on ? shY_.load() * 100.0f : 0.0f);
        put(pad_ + ppPress, on ? shPress_.load() * 100.0f : 0.0f);
        for (int c = 0; c < 4; ++c) { const int w = shWave_[c].load(); if (w >= 0) put(pad_ + ppWave + c, (float)w); }
    }

    bool formatValue(int index, float plain, std::string& out) override
    {
        const bool waveStep = index >= stepP(lWave, 0) && index < stepP(lWave, 0) + kSteps;
        const bool layerWave = index >= kLayerBase && index < kLaneCfgBase && (index - kLayerBase) % 3 == 0;
        if (waveStep || layerWave)
        {
            const int w = (int)std::lrint(plain);
            if (w >= 0 && w < wl::kNumWaves) { out = wl::kWaveNames[w]; return true; }
        }
        const int v = (int)std::lrint(plain);
        if (index == extraP(xBank))
        {
            if (files_.empty()) { out = "No WS files found"; return true; }
            const int f = wrap(v - 1, (int)files_.size());
            out = std::to_string(f + 1) + " " + stem(files_[(size_t)f]);
            return true;
        }
        if (index == extraP(xPatch) || index == gSyxSeq)
        {
            std::lock_guard<std::mutex> lock(bankMutex_);
            const auto& names = index == gSyxSeq ? seqNames_ : patchNames_;
            if (v <= 0) out = index == gSyxSeq ? "Off" : "Off (lanes)";
            else if (v <= (int)names.size()) out = std::to_string(v) + " " + names[(size_t)v - 1];
            else out = std::to_string(v) + " (empty)";
            return true;
        }
        if (index == extraP(xInfo)) { std::lock_guard<std::mutex> lock(bankMutex_); out = info_; return true; }
        if (index == viewP(vWave) || (index >= viewP(vLayer0) && index < viewP(vLayer0) + kLayers)
            || (pad_ > 0 && index >= pad_ + ppWave && index < pad_ + ppWave + 4))
        {
            out = v >= kViewIdle ? std::string("-") : v == kViewUser ? std::string("WS wave") : std::string(wl::kWaveNames[mpc::clamp(v, 0, wl::kNumWaves - 1)]);
            return true;
        }
        if (index >= viewP(vLane0) && index < viewP(vLane0) + kLanes)
        {
            const int len = mpc::clamp(getInt(laneLen(index - viewP(vLane0))), 1, kSteps), st = v;
            out = st == 0 ? std::to_string(len) + " steps" : std::to_string(st) + " / " + std::to_string(len);
            return true;
        }
        if (index >= viewP(vMix0) && index < viewP(vMix0) + kLayers) { out = std::to_string(v * 5) + "%"; return true; }
        return false;
    }

    void parameterChanged(int index, float plain) override
    {
        if (index == extraP(xBank))
        {
            if (files_.empty()) return;
            const int f = wrap((int)std::lrint(plain) - 1, (int)files_.size());
            if (f != bankFile_) loadBank(f);
        }
        else if (index == extraP(xPatch) || index == gSyxSeq || index == extraP(xSyxClock) || index == extraP(xVecEnv))
            rebuildSound();
    }

    // test hooks
    int numFilesForTest() const { return (int)files_.size(); }
    int patchCountForTest() const { return (int)patchList_.size(); }
    int seqCountForTest() const { return (int)seqList_.size(); }
    std::string infoForTest() const { return info_; }

    // state: remember the bank file by name, so moving files around doesn't change the sound
    void saveExtraState(std::vector<uint8_t>& out) override
    {
        const std::string n = (bankFile_ >= 0 && bankFile_ < (int)files_.size()) ? relName(files_[(size_t)bankFile_]) : std::string();
        out.assign({ 'W', 'L', 'B', '1' });
        out.insert(out.end(), n.begin(), n.end());
    }
    void loadExtraState(const uint8_t* data, size_t size) override
    {
        adoptView_ = true;                           // the loaded display values stand until what they show changes
        if (size < 4 || std::memcmp(data, "WLB1", 4) != 0) return;
        const std::string n(reinterpret_cast<const char*>(data + 4), size - 4);
        for (size_t i = 0; i < files_.size(); ++i)
            if (relName(files_[i]) == n)
            {
                if ((int)i != bankFile_) loadBank((int)i, false);
                if (wrap(getInt(extraP(xBank)) - 1, (int)files_.size()) != (int)i) set(extraP(xBank), (float)(i + 1));
                rebuildSound(false);                 // the WS Info label's value came with the state
                break;
            }
    }

    // -----------------------------------------------------------------------------------------
    void prepare(double, int) override
    {
        delayL_.assign((size_t)(kSR * 2.2), 0.0f);
        delayR_.assign((size_t)(kSR * 2.2), 0.0f);
        static const int combT[4] = { 1116, 1277, 1422, 1557 };
        static const int apT[2] = { 556, 341 };
        for (int i = 0; i < 4; ++i) { combL_[i].prepare(combT[i]); combR_[i].prepare(combT[i] + 23); }
        for (int i = 0; i < 2; ++i) { apL_[i].prepare(apT[i]); apR_[i].prepare(apT[i] + 23); }
        smooth_ = onePoleCoeff(10.0f, kSR);
    }

    void reset() override
    {
        for (int v = 0; v < kNumViews; ++v) viewShown_[v] = getInt(viewP(v));   // only send what changes
        for (auto& v : voices_) { v = Voice(); }
        std::fill(delayL_.begin(), delayL_.end(), 0.0f);
        std::fill(delayR_.begin(), delayR_.end(), 0.0f);
        delayW_ = 0;
        for (int i = 0; i < 4; ++i) { combL_[i].reset(); combR_[i].reset(); }
        for (int i = 0; i < 2; ++i) { apL_[i].reset(); apR_[i].reset(); }
        mpeIn_.reset(); pads_.reset();
        songSeq_.reset(0.0);
        freeClock_ = 0.0;
        wasPlaying_ = false;
        lastPpq_ = 0.0;
        outGain_ = dbToGain(get(gOutput));
    }

    // -----------------------------------------------------------------------------------------
    void process(mpc::ProcessContext& ctx) override
    {
        const auto& tr = ctx.transport;
        bpm_ = (tr.tempoValid && tr.bpm > 1.0) ? tr.bpm : 120.0;
        const double bps = bpm_ / (60.0 * kSR);   // beats per sample
        bps_ = bps;
        const bool songSync = getInt(gLaneSync) == 1;
        const bool hostPlaying = tr.playing && tr.ppqValid;

        updateBlock();

        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];
        double ppq = tr.ppqPos;

        // Song sync: (re)align the shared playhead when the transport starts or jumps
        if (songSync && hostPlaying)
        {
            if (!wasPlaying_ || ppq < lastPpq_ - 0.01 || ppq > lastPpq_ + 1.0)
                songSeq_.reset(std::ceil(ppq * 4.0 - 1.0e-6) / 4.0);   // start on the next 16th
        }
        wasPlaying_ = hostPlaying;

        int ev = 0;
        for (int i = 0; i < ctx.numFrames; ++i)
        {
            while (ev < ctx.numMidiEvents && ctx.midi[ev].sampleOffset <= i)
            {
                const mpc::MidiEvent& m = ctx.midi[ev++];
                if (mpeIn_.handle(m))                        // MPE: bend, pressure and slide of one note
                {
                    const int ch = m.channel();
                    pads_.move(ch, mpeIn_.settings().isNoteChannel(ch) ? mpeIn_.bend(ch) : 0.0f, mpeIn_.slide(ch));
                }
                else if (m.isNoteOn()) { pads_.noteOn(m.channel()); noteOn(m.note(), m.channel(), (float)m.velocity() / 127.0f, songSync, hostPlaying ? ppq : freeClock_); }
                else if (m.isNoteOff()) { pads_.noteOff(m.channel()); noteOff(m.note(), m.channel()); }
                else if (m.isAllNotesOff()) { for (int c = 0; c < 16; ++c) pads_.noteOff(c); for (auto& v : voices_) if (v.active) { v.held = false; v.releasing = true; } }
                else if (m.isController() && m.controller() == 1) modWheel_ = (float)m.controllerValue() / 127.0f;
                else if ((m.data[0] & 0xF0) == 0xD0) pressure_ = (float)m.data[1] / 127.0f;
                else if ((m.data[0] & 0xF0) == 0xA0) pressure_ = (float)m.data[2] / 127.0f;
            }

            const double songClock = hostPlaying ? ppq : freeClock_;

            // Song sync: one shared sequence, pushed to every sounding voice
            if (songSync && !patchMode_)
            {
                if (!songSeq_.started) songSeq_.nextBeat = std::fmax(songSeq_.nextBeat, songClock);
                if (anyActive_ && songClock >= songSeq_.nextBeat)
                {
                    if (songClock - songSeq_.nextBeat > 1.0) songSeq_.reset(std::ceil(songClock * 4.0 - 1.0e-6) / 4.0);
                    const StepVals sv = advance(songSeq_, songSeq_.nextBeat);
                    lastSongStep_ = sv;
                    for (auto& v : voices_) if (v.active) applyStep(v, sv);
                }
            }

            vecClock_ = songClock;
            if (--padTick_ <= 0) { padTick_ = kCtrl; pads_.advance((float)kCtrl / (float)kSR); }
            float mixL = 0.0f, mixR = 0.0f;
            anyActive_ = false;
            for (auto& v : voices_)
            {
                if (!v.active) continue;
                anyActive_ = true;
                if (patchMode_)
                {
                    // Wavestation patch: every oscillator steps through its own sequence
                    v.seq.clock += bps;
                    for (int l = 0; l < snd_->numLayers; ++l)
                        if (v.seq.clock >= v.osc[l].next) advanceLayer(v, l);
                }
                else if (!songSync)
                {
                    // Key sync: each voice has its own playhead, counted in beats from its note-on
                    v.seq.clock += bps;
                    if (v.seq.clock >= v.seq.nextBeat)
                    {
                        const StepVals sv = advance(v.seq, v.seq.nextBeat);   // sets the next nextBeat
                        applyStep(v, sv);
                    }
                }
                float l, r;
                renderVoice(v, l, r);
                mixL += l; mixR += r;
            }

            if (!anyActive_) songSeq_.started = false;   // next note starts the shared sequence afresh

            // master FX
            if (drive_ > 0.0f) { mixL = fastTanh(mixL * driveGain_) * driveComp_; mixR = fastTanh(mixR * driveGain_) * driveComp_; }

            const int n = (int)delayL_.size();
            int rp = delayW_ - delaySamples_; if (rp < 0) rp += n;
            const float dl = delayL_[(size_t)rp], dr = delayR_[(size_t)rp];
            const float send = 0.5f * (mixL + mixR) * delayMix_;
            delayL_[(size_t)delayW_] = flushDenormal(send + dr * 0.45f);
            delayR_[(size_t)delayW_] = flushDenormal(dl * 0.45f);
            if (++delayW_ >= n) delayW_ = 0;
            mixL += dl; mixR += dr;

            if (reverbMix_ > 0.0f || verbTail_ > 0)
            {
                const float in = 0.5f * (mixL + mixR) * reverbMix_ * 0.02f;
                float vl = 0.0f, vr = 0.0f;
                for (int c = 0; c < 4; ++c) { vl += combL_[c].process(in, 0.84f, 0.3f); vr += combR_[c].process(in, 0.84f, 0.3f); }
                for (int a = 0; a < 2; ++a) { vl = apL_[a].process(vl); vr = apR_[a].process(vr); }
                mixL += vl * 1.4f; mixR += vr * 1.4f;
                verbTail_ = reverbMix_ > 0.0f ? (int)(kSR * 6) : verbTail_ - 1;
            }

            outGain_ += smooth_ * (outTarget_ - outGain_);
            outL[i] = softClip(mixL * outGain_);
            outR[i] = softClip(mixR * outGain_);

            ppq += bps;
            if (!hostPlaying) freeClock_ += bps;
        }
        lastPpq_ = ppq;
        publishView();
        publishPads();
    }

private:
    // What the PADS page shows; showPads() passes it on.
    void publishPads()
    {
        shCorner_ = pads_.shownCorner(); shX_ = pads_.shownX(); shY_ = pads_.shownY();
        shPress_ = padsOn_ ? mpeIn_.pressure(pads_.shownChannel()) : 0.0f;
        const Voice* f = nullptr;                                   // the newest held voice
        for (const auto& v : voices_) if (v.active && v.held && (!f || v.age > f->age)) f = &v;
        const int n = patchMode_ ? snd_->numLayers : kLayers;
        for (int c = 0; c < 4; ++c)
        {
            const int l = padLayer_[c] % mpc::clamp(n, 1, kLayers);
            const int table = f ? f->osc[l].table                   // at rest: the wave its first step would play
                            : patchMode_ ? (snd_->layer[l].steps.empty() ? snd_->layer[l].table : snd_->layer[l].steps[0].wave)
                            : waveTableFor(seqMode_ ? snd_->layer[0].steps[0].wave : getInt(stepP(lWave, 0)), l);
            shWave_[c] = waveFrame(table);
        }
    }

    // ---- LANES screen: what is playing, as display-only parameters (set only when they change) ----
    void showView(int v, int value)
    {
        if (adoptView_) { viewShown_[v] = value; return; }
        if (viewShown_[v] == value) return;
        viewShown_[v] = value;
        set(viewP(v), (float)value);
    }

    static int waveFrame(int table) { return table >= 0 && table < wl::kNumWaves ? table : kViewUser; }

    void publishView()
    {
        const Voice* f = nullptr;                                   // the newest sounding voice
        for (const auto& v : voices_) if (v.active && !v.releasing && (!f || v.age > f->age)) f = &v;
        if (!f) for (const auto& v : voices_) if (v.active && (!f || v.age > f->age)) f = &v;
        const bool songSync = getInt(gLaneSync) == 1;
        const SeqState* sq = f == nullptr ? nullptr : (songSync && !patchMode_ ? &songSeq_ : &f->seq);
        for (int ln = 0; ln < kLanes; ++ln)
        {
            const int len = mpc::clamp(getInt(laneLen(ln)), 1, kSteps);
            const int st = (sq == nullptr || patchMode_) ? -1 : sq->shown[ln];
            showView(vLane0 + ln, st >= 0 && st < len ? st + 1 : 0);
        }
        if (f == nullptr)
        {
            showView(vWave, kViewIdle);
            for (int l = 0; l < kLayers; ++l) { showView(vLayer0 + l, kViewIdle); showView(vMix0 + l, 0); }
        }
        else
        {
            const int n = patchMode_ ? snd_->numLayers : kLayers;
            showView(vWave, waveFrame(patchMode_ ? f->osc[0].table : (seqMode_ && f->cur.wave >= wl::kNumWaves ? f->cur.wave : f->cur.wave % wl::kNumWaves)));
            for (int l = 0; l < kLayers; ++l)
            {
                showView(vLayer0 + l, l < n ? waveFrame(f->osc[l].table) : kViewIdle);
                const float g = l < n ? f->gain_[l] * f->amp : 0.0f;
                showView(vMix0 + l, mpc::clamp((int)std::lrint(g / 1.6f * 20.0f), 0, 20));
            }
        }
        const int b = mpc::clamp((int)std::lrint(bpm_), 0, 999);
        showView(vBpm0, b >= 100 ? b / 100 : 10);
        showView(vBpm0 + 1, b >= 10 ? (b / 10) % 10 : 10);
        showView(vBpm0 + 2, b % 10);
        adoptView_ = false;
    }

    // ---- per-block parameters ------------------------------------------------------------
    void updateBlock()
    {
        outTarget_ = dbToGain(get(gOutput));
        drive_ = get(gDrive) * 0.01f;
        driveGain_ = 1.0f + drive_ * 8.0f;
        driveComp_ = 1.0f / std::sqrt(driveGain_);
        delayMix_ = get(gDelayMix) * 0.01f;
        reverbMix_ = get(gReverbMix) * 0.01f;
        delaySamples_ = mpc::clamp((int)(kDelayBeats[mpc::clamp(getInt(gDelayTime), 0, 4)] * 60.0 / bpm_ * kSR), 1, (int)delayL_.size() - 1);
        attackInc_ = 1.0f / std::fmax(1.0f, msToSamples(get(gAttack), kSR));
        releaseCoef_ = std::exp(-1.0f / std::fmax(1.0f, msToSamples(get(gRelease), kSR) * 0.25f));
        glideCoef_ = get(gGlide) < 1.0f ? 1.0f : 1.0f - std::exp(-1.0f / msToSamples(get(gGlide), kSR) * kCtrl);
        cutoff_ = get(gCutoff);
        resoK_ = 1.4f - 1.25f * get(gReso) * 0.01f;
        modAmt_ = get(gModAmt) * 0.01f;
        detune_ = get(gDetune);
        for (int l = 0; l < kLayers; ++l)
        {
            layerOff_[l] = getInt(layerP(l, 0));
            layerOct_[l] = getInt(layerP(l, 1));
            layerLvl_[l] = dbToGain(get(layerP(l, 2)));
        }
        snd_ = sound_.load(std::memory_order_acquire);
        patchMode_ = snd_ != nullptr && snd_->patch;
        seqMode_ = snd_ != nullptr && !snd_->patch && !snd_->layer[0].steps.empty();
        knobEnv_ = getInt(extraP(xPatchEnv)) == 1;
        syxSpeed_ = kSyxSpeed[mpc::clamp(getInt(gSyxSpeed), 0, 4)];
        swing_ = get(gSwing) * 0.01f;
        // pads and MPE. One switch: the corners need per-note input, so Pads On also listens on every channel.
        mpc::MpeSettings ms = mpe();
        padsOn_ = getBool(pad_ + ppOn);
        if (padsOn_) ms.enabled = true;
        if (ms.enabled != mpeOn_) { mpeOn_ = ms.enabled; pressure_ = 0.0f; mpeIn_.reset(); }
        mpeIn_.setSettings(ms);
        pads_.set(padsOn_, getInt(pad_ + ppStyle) == 1);
        padAmt_ = get(pad_ + ppAmt) * 0.01f;
        for (int c = 0; c < 4; ++c) padLayer_[c] = mpc::clamp(getInt(pad_ + ppLayer + c), 0, kLayers - 1);
        const mpc::MpePerformance pf = mpePerformance();
        static const int perfDst[] = { dCutoff, dReso, dVecX, dVecY, dLevel };
        pressDst_ = mpeOn_ && pf.pressOn ? perfDst[mpc::clamp(pf.pressDest, 0, 4)] : (int)dOff;
        slideDst_ = mpeOn_ && pf.slideOn && !padsOn_ ? perfDst[mpc::clamp(pf.slideDest, 0, 4)] : (int)dOff;   // the corners own the position
        pressAmt_ = pf.pressDepth; slideAmt_ = pf.slideDepth;
        // mod matrix
        numSlots_ = 0;
        for (int k = 0; k < kModSlots; ++k)
        {
            const int src = getInt(slotP(k, 0)), dst = getInt(slotP(k, 1));
            const float amt = get(slotP(k, 2)) * 0.01f;
            if (src <= sOff || src >= kNumSrc || dst <= dOff || dst >= kNumDst || std::fabs(amt) < 1.0e-4f) continue;
            slots_[numSlots_++] = { src, dst, amt };
        }
        for (int i = 0; i < 2; ++i)
        {
            lfoShape_[i] = mpc::clamp(getInt(modP(i == 0 ? mLfo1Shape : mLfo2Shape)), 0, (int)kLfoShapes.size() - 1);
            lfoBeats_[i] = kLfoBeats[mpc::clamp(getInt(modP(i == 0 ? mLfo1Rate : mLfo2Rate)), 0, (int)kLfoRates.size() - 1)];
            lfoKey_[i] = getInt(modP(i == 0 ? mLfo1Sync : mLfo2Sync)) == 1;
        }
        menvAttInc_ = (float)kCtrl / std::fmax(1.0f, msToSamples(get(modP(mEnvA)), kSR));
        menvDecCoef_ = std::exp(-(float)kCtrl / std::fmax(1.0f, msToSamples(get(modP(mEnvD)), kSR) * 0.3f));
        menvSus_ = get(modP(mEnvS)) * 0.01f;
        if (patchMode_)
        {
            pAttInc_ = 1.0f / (std::fmax(0.002f, snd_->att) * (float)kSR);
            pD1Inc_ = 1.0f / (std::fmax(0.002f, snd_->d1) * (float)kSR);
            pD2Inc_ = 1.0f / (std::fmax(0.002f, snd_->d2) * (float)kSR);
            pRelCoef_ = std::exp(-1.0f / (std::fmax(0.015f, snd_->rel) * (float)kSR * 0.25f));
        }
    }

    // Vector mix at a given beat position. The joystick is a diamond: A left, B top, C right, D bottom.
    void vectorGains(const Voice& vc, double beat, float g[kLayers]) const
    {
        float x = get(gVecX) * 0.01f, y = get(gVecY) * 0.01f;
        if (patchMode_ && snd_->vecEnv && getBool(extraP(xVecEnv)))
        {
            float ex, ey;
            vectorEnv(*snd_, vc.vt, ex, ey);
            x = clamp(x + ex, -1.0f, 1.0f);
            y = clamp(y + ey, -1.0f, 1.0f);
        }
        const int lfo = mpc::clamp(getInt(gVecLfo), 0, 5);
        if (lfo > 0)
        {
            const double ph = std::fmod(beat / kVecLfoBeats[lfo], 1.0);
            const float d = get(gVecDepth) * 0.01f;
            x = clamp(x + d * fastSin01((float)ph + 0.25f), -1.0f, 1.0f);
            y = clamp(y + d * fastSin01((float)ph), -1.0f, 1.0f);
        }
        x = clamp(x + vc.mVecX, -1.0f, 1.0f);
        y = clamp(y + vc.mVecY, -1.0f, 1.0f);
        diamond(x, y, patchMode_ ? snd_->numLayers : kLayers, g);
        if (!patchMode_) for (int l = 0; l < kLayers; ++l) g[l] *= layerLvl_[l];
        if (padsOn_) padGains(vc, patchMode_ ? snd_->numLayers : kLayers, g);
    }

    // Pad corners: fade from the mix towards the corner's layer. The layer comes in as loud as the whole mix was,
    // whatever its own Level, so a corner changes the sound and not the volume, and a muted layer can still be played.
    void padGains(const Voice& vc, int n, float g[kLayers]) const
    {
        if (n < 2) return;                                          // a one-oscillator patch has nothing to choose
        float in[kLayers] = {}, total = 0.0f, power = 0.0f;
        for (int c = 0; c < 4; ++c) { const float w = vc.padW[c] * padAmt_; in[padLayer_[c] % n] += w; total += w; }
        if (total < 1.0e-4f) return;
        for (int l = 0; l < n; ++l) power += g[l] * g[l];
        const float level = std::sqrt(power), keep = std::fmax(0.0f, 1.0f - total);
        for (int l = 0; l < n; ++l) g[l] = g[l] * keep + in[l] * level;
    }

    // Per-note expression, every control step while the note is held.
    void readExpression(Voice& v, bool snap)
    {
        if (!v.held) return;
        const float p = !mpeOn_ ? pressure_ : std::fmax(pressure_, std::fmax(mpeIn_.pressure(v.ch), mpeIn_.masterPressure()));
        const float s = mpeOn_ ? mpeIn_.slide(v.ch) * 2.0f - 2.0f * mpc::dsp::MpeInput::kSlideNeutral : 0.0f;
        const float k = snap || !mpeOn_ ? 1.0f : 0.1f;              // about 7 ms: pressure and slide arrive as steps
        v.press += k * (p - v.press);
        v.slide += k * (s - v.slide);
        v.bend = mpeOn_ && !padsOn_ ? mpeIn_.bendSemitones(v.ch) : 0.0f;
        for (int c = 0; c < 4; ++c) v.padW[c] = pads_.weight(v.ch, c);
    }

    // Wavestation-style mix: 4 oscillators on a diamond, 2 along X (A left, B right), 1 alone.
    static void diamond(float x, float y, int n, float g[kLayers])
    {
        for (int l = 0; l < kLayers; ++l) g[l] = 0.0f;
        if (n <= 1) { g[0] = 1.6f; return; }
        if (n == 2) { g[0] = 1.0f - x; g[1] = 1.0f + x; return; }
        static const float px[4] = { -1.0f, 0.0f, 1.0f, 0.0f }, py[4] = { 0.0f, 1.0f, 0.0f, -1.0f };
        float sum = 0.0f;
        for (int l = 0; l < 4; ++l)
        {
            const float d = std::sqrt((x - px[l]) * (x - px[l]) + (y - py[l]) * (y - py[l]));
            const float w = std::fmax(0.0f, 1.5f - d);
            g[l] = w * w; sum += g[l];
        }
        for (int l = 0; l < 4; ++l) g[l] = g[l] / std::fmax(1.0e-6f, sum) * 2.0f;
    }

    // The program's vector (mix) envelope: 5 points joined by 4 timed segments, optional loop.
    static void vectorEnv(const WsSound& s, float t, float& x, float& y)
    {
        float total = 0.0f;
        for (float d : s.seg) total += d;
        if (s.vecRepeats > 0 && s.vecLoop < 4 && t > total)
        {
            float loopLen = 0.0f;
            for (int k = s.vecLoop; k < 4; ++k) loopLen += s.seg[k];
            const float into = t - total;
            const int pass = loopLen > 1.0e-4f ? (int)(into / loopLen) : 0;
            if (loopLen > 1.0e-4f && (s.vecRepeats >= 127 || pass < s.vecRepeats))
            {
                float pre = 0.0f;
                for (int k = 0; k < s.vecLoop; ++k) pre += s.seg[k];
                t = pre + std::fmod(into, loopLen);
            }
        }
        for (int k = 0; k < 4; ++k)
        {
            if (t <= s.seg[k] || k == 3)
            {
                const float f = s.seg[k] > 1.0e-5f ? clamp(t / s.seg[k], 0.0f, 1.0f) : 1.0f;
                x = s.vx[k] + (s.vx[k + 1] - s.vx[k]) * f;
                y = s.vy[k] + (s.vy[k + 1] - s.vy[k]) * f;
                return;
            }
            t -= s.seg[k];
        }
        x = s.vx[4]; y = s.vy[4];
    }

    // Patch mode: step oscillator l of a voice to the next step of its own sequence.
    void advanceLayer(Voice& v, int l)
    {
        const WsLayer& L = snd_->layer[l];
        LayerOsc& o = v.osc[l];
        if (!L.seq || L.steps.empty())
        {
            const bool first = o.head.pos < 0;
            o.head.pos = 0;
            o.next = 1.0e30;
            if (first) { o.table = L.table; o.semiOff = L.pitch; o.levelTarget = o.level = 1.0f; o.xf = 1.0f; updateOscIncs(v); }
            return;
        }
        const bool first = o.head.pos < 0;
        const StepVals& st = L.steps[(size_t)nextStep(o.head, L)];
        const double len = std::fmax(1.0 / 64.0, st.beats / syxSpeed_);
        o.next = (first ? v.seq.clock : o.next) + len;
        o.phOld = o.ph; o.incOld = o.inc; o.tableOld = o.table; o.lvlOld = o.lvl;
        o.table = st.wave;
        o.semiOff = L.pitch + st.pitch;
        o.levelTarget = st.level;
        const float stepSamples = (float)(len * 60.0 / bpm_ * kSR);
        const float xs = std::fmax(16.0f, clamp(st.xfade * (get(gXfade) * 0.02f), 0.0f, 1.0f) * stepSamples);
        o.xf = first ? 1.0f : 0.0f;
        o.xfInc = 1.0f / xs;
        if (first) o.level = st.level;
        updateOscIncs(v);
    }

    // ---- sequencing ------------------------------------------------------------------------
    int laneStep(SeqState& s, int lane)
    {
        const int len = mpc::clamp(getInt(laneLen(lane)), 1, kSteps);
        s.pos[lane] = (s.pos[lane] + 1) % len;
        const float rnd = get(laneRnd(lane)) * 0.01f;
        if (rnd > 0.0f && s.rng.uni() < rnd) return s.shown[lane] = (int)(s.rng.uni() * (float)len) % len;
        return s.shown[lane] = s.pos[lane];
    }

    // Advance a playhead by one step. 'at' = beat of this step (Song sync) for swing/next time.
    StepVals advance(SeqState& s, double at)
    {
        StepVals v;
        s.started = true;
        const int iw = laneStep(s, lWave), ip = laneStep(s, lPitch), is = laneStep(s, lShape), im = laneStep(s, lMod);
        const int it = laneStep(s, lTiming);
        v.pitch = (float)getInt(stepP(lPitch, ip));
        v.shape = get(stepP(lShape, is)) * 0.01f;
        v.mod = get(stepP(lMod, im)) * 0.01f;
        v.xfade = get(gXfade) * 0.01f;

        if (seqMode_)
        {
            const WsLayer& q = snd_->layer[0];
            const StepVals& st = q.steps[(size_t)nextStep(s.head, q)];
            v.wave = st.wave;
            v.pitch += st.pitch;
            v.level = st.level;
            v.xfade = clamp(st.xfade * (get(gXfade) * 0.02f), 0.0f, 1.0f);   // Xfade 50% = original
            v.beats = std::fmax(1.0 / 64.0, st.beats / syxSpeed_);
        }
        else
        {
            v.wave = getInt(stepP(lWave, iw));
            v.beats = kTimingBeats[mpc::clamp(getInt(stepP(lTiming, it)), 0, 9)];
        }

        // swing: steps that start on an odd 16th are pushed late; the following step is pulled early
        double len = v.beats;
        if (swing_ > 0.0f)
        {
            const double six = (at + len) * 4.0;
            const long k = (long)std::floor(six + 1.0e-6);
            if (std::fabs(six - (double)k) < 1.0e-4 && (k & 1)) len += swing_ * 0.33 * 0.25;
            const double prev = at * 4.0;
            const long kp = (long)std::floor(prev + 1.0e-6);
            if (std::fabs(prev - (double)kp) > 1.0e-4 && (kp & 1)) len -= swing_ * 0.33 * 0.25;   // undo previous push
            len = std::fmax(1.0 / 64.0, len);
        }
        s.nextBeat = at + len;
        v.beats = len;
        return v;
    }

    void applyStep(Voice& v, const StepVals& sv)
    {
        v.cur = sv;
        // crossfade: old oscillators keep running while the new step fades in
        const float stepSamples = (float)(sv.beats * 60.0 / bpm_ * kSR);
        const float xs = std::fmax(16.0f, sv.xfade * stepSamples);
        v.xf = 0.0f; v.xfInc = 1.0f / xs;
        for (int l = 0; l < kLayers; ++l)
        {
            LayerOsc& o = v.osc[l];
            o.phOld = o.ph; o.incOld = o.inc; o.tableOld = o.table; o.lvlOld = o.lvl;
            o.table = waveTableFor(sv.wave, l);
        }
        v.semisTarget = (float)v.note + sv.pitch;
        if (glideCoef_ >= 1.0f) v.semis = v.semisTarget;
        updateOscIncs(v);
        // per-step shape: retrigger and decay (0 = sustained)
        v.shapeEnv = 1.0f; v.shapeAtt = 0.0f;
        v.shapeCoef = sv.shape <= 0.001f ? 1.0f : std::exp(-1.0f / (stepSamples * (0.05f + 1.6f * (1.0f - sv.shape) * (1.0f - sv.shape))));
        v.levelTarget = sv.level;
        v.modVal = sv.mod;
        setFilter(v);
    }

    int waveTableFor(int wave, int layer) const
    {
        if (seqMode_ && wave >= wl::kNumWaves) return wave;      // user Wavestation table (index already resolved)
        return (wave + layerOff_[layer]) % wl::kNumWaves;
    }

    void updateOscIncs(Voice& v)
    {
        for (int l = 0; l < kLayers; ++l)
        {
            LayerOsc& o = v.osc[l];
            const float det = (l == 1 ? 1.0f : (l == 3 ? -1.0f : (l == 2 ? 0.5f : 0.0f))) * std::fmax(0.0f, detune_ + v.mDetune) * 0.01f;
            const float oct = patchMode_ ? 0.0f : 12.0f * (float)layerOct_[l];
            const float hz = midiToHz(clamp(v.semis + v.mSemis + oct + o.semiOff + det, -24.0f, 150.0f));
            o.inc = hz / (float)kSR;
            o.lvl = wl::WaveLibrary::levelFor(o.inc);
        }
    }

    void setFilter(Voice& v)
    {
        const float oct = modAmt_ * (v.modVal * 2.0f - 1.0f) * 4.0f;   // Mod lane: +-4 octaves around Cutoff
        const float base = (patchMode_ && !knobEnv_) ? snd_->cutoff : cutoff_;
        const float hz = clamp(base * std::exp2(oct + v.mOct + (v.vel - 0.7f) * 0.8f), 20.0f, 20000.0f);
        v.svf.set(hz, std::fmax(0.12f, resoK_ - 1.25f * v.mReso));
    }

    // ---- voices ------------------------------------------------------------------------------
    void noteOn(int note, int ch, float vel, bool songSync, double clock)
    {
        Voice* v = nullptr;
        for (auto& x : voices_) if (!x.active) { v = &x; break; }
        if (!v)
        {
            v = &voices_[0];
            for (auto& x : voices_) if (x.age < v->age) v = &x;   // steal the oldest
        }
        const bool wasActive = v->active;
        const float prevSemis = v->semis;
        *v = Voice();
        v->active = true; v->held = true; v->note = note; v->ch = ch; v->vel = vel;
        readExpression(*v, true);
        v->age = ++ageCounter_;
        v->pan = ((ageCounter_ % 2) ? 1.0f : -1.0f) * 0.25f;
        v->semis = glideCoef_ < 1.0f ? (wasActive ? prevSemis : (lastNoteSemis_ > 0.0f ? lastNoteSemis_ : (float)note)) : (float)note;
        v->seq.rng.s = 0x9E3779B9u * (uint32_t)ageCounter_ + 1u;
        v->noteRnd = v->seq.rng.uni() * 2.0f - 1.0f;
        for (int i = 0; i < 2; ++i) { v->lfoRnd[i][0] = v->seq.rng.uni() * 2.0f - 1.0f; v->lfoRnd[i][1] = v->seq.rng.uni() * 2.0f - 1.0f; }
        v->modEnv = 0.0f; v->modEnvStage = 0;
        lastNoteSemis_ = (float)note;
        if (patchMode_)
        {
            v->seq.reset(0.0);
            v->cur = StepVals(); v->cur.mod = 0.5f;
            v->shapeEnv = 1.0f; v->shapeCoef = 1.0f; v->shapeAtt = 1.0f; v->level = v->levelTarget = 1.0f; v->xf = 1.0f;
            v->semisTarget = (float)note; if (glideCoef_ >= 1.0f) v->semis = v->semisTarget;
            v->modVal = 0.5f;
            v->env = knobEnv_ ? 0.0f : snd_->l0; v->envStage = 0; v->vt = 0.0f;
            for (int l = 0; l < kLayers; ++l) { v->osc[l] = LayerOsc(); v->osc[l].level = 0.0f; }
            for (int l = 0; l < snd_->numLayers; ++l) advanceLayer(*v, l);
            setFilter(*v);
        }
        else if (songSync)
        {
            // join the running shared sequence, or start it on this note
            if (!songSeq_.started) { songSeq_.reset(clock); applyStep(*v, advanceSongNow(clock)); }
            else applyStep(*v, lastSongStep_);
        }
        else
        {
            v->seq.reset(0.0);
            const StepVals sv = advance(v->seq, 0.0);   // nextBeat = first step's length
            applyStep(*v, sv);
        }
        // first step: no crossfade from silence
        v->xf = 1.0f;
        for (auto& o : v->osc) { o.ph = 0.0; }
        anyActive_ = true;
    }

    StepVals advanceSongNow(double clock)
    {
        lastSongStep_ = advance(songSeq_, clock);
        return lastSongStep_;
    }

    void noteOff(int note, int ch)
    {
        for (auto& v : voices_)
            if (v.active && v.held && v.note == note && (!mpeOn_ || v.ch == ch)) { v.held = false; v.releasing = true; }
    }

    inline float readTable(int table, int lvl, double ph) const
    {
        const float* t = lib_.table(table).level(lvl);
        const float p = (float)ph * (float)wl::kTableSize;
        const int i0 = (int)p;
        const float f = p - (float)i0;
        return t[i0] + (t[i0 + 1] - t[i0]) * f;
    }

    // ---- mod matrix (control rate, every kCtrl samples per voice) ----------------------------------
    float lfoValue(Voice& v, int i)
    {
        double ph;
        if (lfoKey_[i]) { v.lfoPh[i] += bps_ * (double)kCtrl / lfoBeats_[i]; ph = v.lfoPh[i]; }
        else ph = vecClock_ / lfoBeats_[i];                        // Song: locked to the bar, the same for every voice
        const long cyc = (long)std::floor(ph);
        const float f = (float)(ph - (double)cyc);
        if (cyc != v.lfoCycle[i])                                 // a new cycle: roll the next random value
        {
            if (lfoKey_[i] || v.lfoCycle[i] >= 0)
            {
                v.lfoRnd[i][0] = v.lfoRnd[i][1];
                uint32_t h = lfoKey_[i] ? v.seq.rng.next() : (uint32_t)(cyc * 2654435761u + (uint32_t)i * 40503u);
                h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
                v.lfoRnd[i][1] = (float)(h & 0xFFFF) / 32767.5f - 1.0f;
            }
            v.lfoCycle[i] = cyc;
        }
        switch (lfoShape_[i])
        {
            case 0: return fastSin01(f);
            case 1: return f < 0.5f ? 4.0f * f - 1.0f : 3.0f - 4.0f * f;
            case 2: return 2.0f * f - 1.0f;
            case 3: return 1.0f - 2.0f * f;
            case 4: return f < 0.5f ? 1.0f : -1.0f;
            case 5: return v.lfoRnd[i][1];
            case 6: { const float t = 0.5f - 0.5f * std::cos(f * 3.14159265f); return v.lfoRnd[i][0] + (v.lfoRnd[i][1] - v.lfoRnd[i][0]) * t; }
            default: return (float)((int)(f * 4.0f)) / 1.5f - 1.0f;   // Arp Steps: 4 even steps up, chiptune style
        }
    }

    void runMatrix(Voice& v)
    {
        // mod envelope
        if (v.modEnvStage == 0) { v.modEnv += menvAttInc_; if (v.modEnv >= 1.0f) { v.modEnv = 1.0f; v.modEnvStage = 1; } }
        else if (v.releasing) v.modEnv *= menvDecCoef_;
        else { v.modEnv = menvSus_ + (v.modEnv - menvSus_) * menvDecCoef_; }

        float src[kNumSrc] = {};
        float depth[2] = { 1.0f, 1.0f };                         // an LFO someone controls the depth of starts at 0
        for (int k = 0; k < numSlots_; ++k)
            if (slots_[k].dst == dLfo1Depth) depth[0] = 0.0f; else if (slots_[k].dst == dLfo2Depth) depth[1] = 0.0f;
        for (int k = 0; k < numSlots_; ++k)                      // depth targets first, from non-LFO sources
            if (slots_[k].dst == dLfo1Depth || slots_[k].dst == dLfo2Depth)
            {
                const int s = slots_[k].src;
                const float val = s == sEnv ? v.modEnv : s == sVel ? v.vel : s == sWheel ? modWheel_ : s == sPressure ? v.press
                                : s == sModLane ? v.modVal : s == sRandom ? v.noteRnd : s == sKey ? clamp(((float)v.note - 60.0f) / 24.0f, -1.0f, 1.0f) : 0.0f;
                depth[slots_[k].dst == dLfo1Depth ? 0 : 1] += val * slots_[k].amt;
            }
        src[sLfo1] = lfoValue(v, 0) * clamp(depth[0], 0.0f, 2.0f);
        src[sLfo2] = lfoValue(v, 1) * clamp(depth[1], 0.0f, 2.0f);
        src[sEnv] = v.modEnv;
        src[sVel] = v.vel;
        src[sWheel] = modWheel_;
        src[sPressure] = v.press;
        src[sModLane] = v.modVal;
        src[sRandom] = v.noteRnd;
        src[sKey] = clamp(((float)v.note - 60.0f) / 24.0f, -1.0f, 1.0f);

        float d[kNumDst] = {};
        for (int k = 0; k < numSlots_; ++k) d[slots_[k].dst] += src[slots_[k].src] * slots_[k].amt;
        if (pressDst_ != dOff) d[pressDst_] += v.press * pressAmt_;
        if (slideDst_ != dOff) d[slideDst_] += v.slide * slideAmt_;

        const float semis = d[dPitch] * 12.0f + d[dVibrato] + v.bend;
        const float det = d[dDetune] * 50.0f;
        const bool pitchMoved = std::fabs(semis - v.mSemis) > 1.0e-4f || std::fabs(det - v.mDetune) > 1.0e-3f;
        v.mSemis = semis; v.mDetune = det;
        const float oct = d[dCutoff] * 4.0f, reso = clamp(d[dReso], -1.0f, 1.0f);
        const bool filterMoved = std::fabs(oct - v.mOct) > 1.0e-4f || std::fabs(reso - v.mReso) > 1.0e-4f;
        v.mOct = oct; v.mReso = reso;
        v.mVecX = d[dVecX]; v.mVecY = d[dVecY];
        v.mLevel = clamp(1.0f + d[dLevel], 0.0f, 2.0f);
        v.mPan = d[dPan];
        if (pitchMoved) updateOscIncs(v);
        if (filterMoved) setFilter(v);
    }

    void renderVoice(Voice& v, float& outL, float& outR)
    {
        // control rate: glide, vector mix
        if (v.ctr-- <= 0)
        {
            v.ctr = kCtrl - 1;
            if (glideCoef_ < 1.0f && std::fabs(v.semis - v.semisTarget) > 0.001f)
            {
                v.semis += (v.semisTarget - v.semis) * glideCoef_;
                updateOscIncs(v);
            }
            readExpression(v, false);
            if (numSlots_ > 0 || mpeOn_ || v.mSemis != 0.0f || v.mOct != 0.0f || v.mVecX != 0.0f || v.mVecY != 0.0f || v.mDetune != 0.0f || v.mReso != 0.0f)
                runMatrix(v);
            vectorGains(v, vecClock_, v.gain_);
            v.vt += (float)kCtrl / (float)kSR;
        }
        if (patchMode_) return renderPatchVoice(v, outL, outR);

        float s = 0.0f;
        const float x = v.xf;
        for (int l = 0; l < kLayers; ++l)
        {
            const float g = v.gain_[l];
            if (g <= 0.0001f) { advancePhase(v.osc[l], x); continue; }
            LayerOsc& o = v.osc[l];
            float val = readTable(o.table, o.lvl, o.ph);
            if (x < 1.0f) val = readTable(o.tableOld, o.lvlOld, o.phOld) * (1.0f - x) + val * x;
            s += g * val;
            advancePhase(o, x);
        }
        if (v.xf < 1.0f) v.xf = std::fmin(1.0f, v.xf + v.xfInc);

        // step shape
        if (v.shapeAtt < 1.0f) v.shapeAtt = std::fmin(1.0f, v.shapeAtt + 0.02f);   // ~1 ms declick
        v.shapeEnv *= v.shapeCoef;
        v.level += 0.01f * (v.levelTarget - v.level);

        float y = v.svf.lp(s * 0.875f) * v.shapeEnv * v.shapeAtt * v.level;

        // amp envelope
        if (v.releasing)
        {
            v.amp *= releaseCoef_;
            if (v.amp < 1.0e-4f) { v.active = false; outL = outR = 0.0f; return; }
        }
        else if (v.amp < 1.0f) v.amp = std::fmin(1.0f, v.amp + attackInc_);
        y *= v.amp * (0.35f + 0.65f * v.vel) * v.mLevel;

        const float pan = clamp(v.pan + v.mPan, -1.0f, 1.0f);
        outL = y * (1.0f - pan);
        outR = y * (1.0f + pan);
    }

    // Patch mode voice: per-oscillator crossfades and levels, the program's (or the knobs') envelope.
    void renderPatchVoice(Voice& v, float& outL, float& outR)
    {
        float s = 0.0f;
        for (int l = 0; l < snd_->numLayers; ++l)
        {
            LayerOsc& o = v.osc[l];
            const float x = o.xf;
            o.level += 0.002f * (o.levelTarget - o.level);
            const float g = v.gain_[l] * o.level;
            if (g > 0.0001f)
            {
                float val = readTable(o.table, o.lvl, o.ph);
                if (x < 1.0f) val = readTable(o.tableOld, o.lvlOld, o.phOld) * (1.0f - x) + val * x;
                s += g * val;
            }
            advancePhase(o, x);
            if (x < 1.0f) o.xf = std::fmin(1.0f, x + o.xfInc);
        }
        float y = v.svf.lp(s * 0.875f);

        if (knobEnv_)
        {
            if (v.releasing) { v.amp *= releaseCoef_; if (v.amp < 1.0e-4f) { v.active = false; outL = outR = 0.0f; return; } }
            else if (v.amp < 1.0f) v.amp = std::fmin(1.0f, v.amp + attackInc_);
            y *= v.amp;
        }
        else
        {
            if (v.releasing)
            {
                v.env *= pRelCoef_;
                if (v.env < 1.0e-4f) { v.active = false; outL = outR = 0.0f; return; }
            }
            else if (v.envStage < 3)
            {
                const float target = v.envStage == 0 ? snd_->l1 : v.envStage == 1 ? snd_->l2 : snd_->l3;
                const float inc = v.envStage == 0 ? pAttInc_ : v.envStage == 1 ? pD1Inc_ : pD2Inc_;
                if (v.env < target) { v.env += inc; if (v.env >= target) { v.env = target; ++v.envStage; } }
                else { v.env -= inc; if (v.env <= target) { v.env = target; ++v.envStage; } }
            }
            y *= v.env;
        }
        y *= (0.35f + 0.65f * v.vel) * 0.2f * v.mLevel;  // level-matched to the lane presets (~-20 dB RMS)
        const float pan = clamp(v.pan + v.mPan, -1.0f, 1.0f);
        outL = y * (1.0f - pan);
        outR = y * (1.0f + pan);
    }

    static inline void advancePhase(LayerOsc& o, float x)
    {
        o.ph += o.inc; if (o.ph >= 1.0) o.ph -= 1.0;
        if (x < 1.0f) { o.phOld += o.incOld; if (o.phOld >= 1.0) o.phOld -= 1.0; }
    }

    // ---- Wavestation banks (parameter thread only) ---------------------------------------------
    static int wrap(int i, int n) { return n <= 0 ? 0 : ((i % n) + n) % n; }
    static std::string baseName(const std::string& p) { const size_t i = p.find_last_of('/'); return i == std::string::npos ? p : p.substr(i + 1); }
    static std::string parentDir(const std::string& p) { const size_t i = p.find_last_of('/'); return (i == std::string::npos || i == 0) ? std::string() : p.substr(0, i); }
    static std::string stem(const std::string& p) { std::string b = baseName(p); const size_t d = b.find_last_of('.'); return d == std::string::npos ? b : b.substr(0, d); }
    static std::string relName(const std::string& p) { return baseName(parentDir(p)) + "/" + baseName(p); }

    // "<drive>/VST2 Plugins/<plugin folder>" -> "<drive>"
    static std::string driveRoot()
    {
        const std::string vst = parentDir(mpc::pluginFolder());
        return baseName(vst) == "VST2 Plugins" ? parentDir(vst) : std::string();
    }

    static void findFiles(const std::string& dir, std::vector<std::string>& out, int depth = 0)
    {
        if (depth > 4 || (int)out.size() >= kMaxFiles) return;
        DIR* d = opendir(dir.c_str());
        if (!d) return;
        std::vector<std::string> found, dirs;
        while (dirent* e = readdir(d))
        {
            const std::string n = e->d_name;
            if (n.empty() || n[0] == '.' || n == "__MACOSX") continue;       // also skips macOS "._" files
            const std::string full = dir + "/" + n;
            struct stat st {};
            if (stat(full.c_str(), &st) != 0) continue;
            if (S_ISDIR(st.st_mode)) { dirs.push_back(full); continue; }
            std::string ext = n.substr(n.find_last_of('.') == std::string::npos ? n.size() : n.find_last_of('.'));
            for (auto& c : ext) c = (char)std::tolower((unsigned char)c);
            if (ext == ".syx" || ext == ".wsram" || ext == ".fxb") found.push_back(full);
        }
        closedir(d);
        auto ci = [](const std::string& x, const std::string& y) {
            for (size_t i = 0; i < x.size() && i < y.size(); ++i)
            {
                const int a = std::tolower((unsigned char)x[i]), b = std::tolower((unsigned char)y[i]);
                if (a != b) return a < b;
            }
            return x.size() < y.size();
        };
        std::sort(found.begin(), found.end(), ci);
        std::sort(dirs.begin(), dirs.end(), ci);
        for (auto& f : found) if ((int)out.size() < kMaxFiles) out.push_back(f);
        for (auto& sub : dirs) findFiles(sub, out, depth + 1);
    }

    void scanFiles()
    {
        findFiles(mpc::contentPath("SysEx"), files_);
        const std::string drive = driveRoot();
        if (!drive.empty())
        {
            findFiles(drive + "/Wave Lanes/SysEx", files_);
            findFiles(drive + "/Wavestation", files_);
        }
        mpc::log(("WaveLanes: " + std::to_string(files_.size()) + " Wavestation files").c_str());
    }

    void loadBank(int f, bool setLabel = true)
    {
        ws::ImportResult r = ws::importFile(files_[(size_t)f]);
        borrowSiblingSeqs(f, r);
        std::vector<std::pair<int, int>> patches, seqs;
        std::vector<std::string> patchNames, seqNames;
        const bool many = r.banks.size() > 1;
        for (int b = 0; b < (int)r.banks.size(); ++b)
        {
            const ws::Bank& bank = r.banks[(size_t)b];
            const std::string tag = many ? ("R" + std::to_string(b + 1) + " ") : std::string();
            for (int i = 0; i < (int)bank.programs.size() && (int)patches.size() < kMaxPatches; ++i)
            {
                patches.push_back({ b, i });
                patchNames.push_back(tag + (bank.programs[(size_t)i].name.empty() ? "Prog " + std::to_string(i + 1) : bank.programs[(size_t)i].name));
            }
            for (int i = 0; i < (int)bank.waveSeqs.size() && (int)seqs.size() < kMaxSyx; ++i)
            {
                seqs.push_back({ b, i });
                seqNames.push_back(tag + bank.waveSeqs[(size_t)i].name);
            }
        }
        for (const auto& w : r.warnings) mpc::log(("WaveLanes: " + w).c_str());
        {
            std::lock_guard<std::mutex> lock(bankMutex_);
            bank_ = std::move(r);
            patchList_ = std::move(patches); seqList_ = std::move(seqs);
            patchNames_ = std::move(patchNames); seqNames_ = std::move(seqNames);
            bankFile_ = f;
        }
        mpc::log(("WaveLanes: " + baseName(files_[(size_t)f]) + ": " + std::to_string(patchList_.size()) + " programs, "
                  + std::to_string(seqList_.size()) + " wave sequences").c_str());
        rebuildSound(setLabel);
    }

    // Banks saved as three files ("Name patch.syx", "Name seq.syx", "Name perf.syx", as librarians and
    // many sound sets do): programs in the patch file play the wave sequences from its seq file.
    void borrowSiblingSeqs(int f, ws::ImportResult& r)
    {
        bool need = false;
        for (const auto& b : r.banks) if (!b.programs.empty() && b.waveSeqs.empty()) need = true;
        if (!need) return;
        auto lowerStem = [](const std::string& path)
        {
            std::string n = baseName(path);
            const size_t dot = n.find_last_of('.');
            if (dot != std::string::npos) n = n.substr(0, dot);
            for (auto& c : n) c = (char)std::tolower((unsigned char)c);
            return n;
        };
        auto dirOf = [](const std::string& path) { const size_t sl = path.find_last_of('/'); return sl == std::string::npos ? std::string() : path.substr(0, sl); };
        std::string stem = lowerStem(files_[(size_t)f]);
        std::string base;
        for (const char* suf : { " patch", "_patch", "-patch", "patch", " prog", " programs" })
        {
            const size_t n = std::strlen(suf);
            if (stem.size() > n && stem.compare(stem.size() - n, n, suf) == 0) { base = stem.substr(0, stem.size() - n); break; }
        }
        if (base.empty()) return;
        const std::string dir = dirOf(files_[(size_t)f]);
        for (size_t i = 0; i < files_.size(); ++i)
        {
            if ((int)i == f || dirOf(files_[i]) != dir) continue;
            const std::string other = lowerStem(files_[i]);
            bool match = false;
            for (const char* suf : { " seq", "_seq", "-seq", "seq", " seqs", " wave seq", " waveseq" }) if (other == base + suf) match = true;
            if (!match) continue;
            ws::ImportResult q = ws::importFile(files_[i]);
            for (const auto& qb : q.banks)
                if (!qb.waveSeqs.empty())
                {
                    for (auto& b : r.banks) if (!b.programs.empty() && b.waveSeqs.empty()) b.waveSeqs = qb.waveSeqs;
                    mpc::log(("WaveLanes: wave sequences for " + baseName(files_[(size_t)f]) + " from " + baseName(files_[i])).c_str());
                    return;
                }
        }
    }

    // A Wavestation wave number -> table: the user's own WAV if there is one, else a built-in stand-in
    int tableFor(int wsWave)
    {
        for (const auto& u : userWaves_) if (u.first == wsWave) return u.second >= 0 ? u.second : substituteWave(wsWave);
        int t = -1;
        if ((int)userWaves_.size() < 512)
        {
            std::vector<std::string> paths { mpc::contentPath("Wavestation/" + std::to_string(wsWave) + ".wav") };
            const std::string drive = driveRoot();
            if (!drive.empty()) paths.push_back(drive + "/Wave Lanes/Wavestation/" + std::to_string(wsWave) + ".wav");
            for (const auto& path : paths)
            {
                dsp::WavData w;
                if (dsp::loadWav(path, w) && !w.channels.empty()) { t = lib_.addFromSamples(w.channels[0]); if (t >= 0) break; }
            }
            userWaves_.push_back({ wsWave, t });
        }
        return t >= 0 ? t : substituteWave(wsWave);
    }

    // Stand-in for a Wavestation ROM wave number: the built-in wave of the same family (EP, organ, voice,
    // bell, pulse, digital...). Wave numbers past the ROM list (PCM cards) get a spread-out pick.
    static int substituteWave(int wsWave)
    {
        if (wsWave >= 0 && wsWave < wsw::kNumRomWaves) return wsw::kStandIn[wsWave];
        return (int)(((uint32_t)wsWave * 2654435761u) >> 16) % wl::kNumWaves;
    }

    void resolveSeq(const ws::WaveSeq& q, WsLayer& L, bool fit16)
    {
        L.seq = true;
        L.loopStart = q.loopStart; L.loopEnd = q.loopEnd; L.loopCount = q.loopCount; L.backForth = q.backForth;
        int unit = 6;                                    // MIDI clock: 24 ticks per quarter note
        if (fit16)
        {
            int best = 0;
            for (const auto& a : q.steps)
            {
                int c = 0;
                for (const auto& b : q.steps) if (b.duration == a.duration) ++c;
                if (c > best || (c == best && a.duration < unit)) { best = c; unit = std::max(1, a.duration); }
            }
        }
        L.steps.clear();
        for (const auto& st : q.steps)
        {
            StepVals v;
            v.wave = tableFor(st.wave);
            v.pitch = (float)st.coarse + (float)st.fine * 0.01f;
            v.level = (float)st.level / 99.0f;
            v.beats = 0.25 * (double)std::max(1, st.duration) / (double)unit;
            v.xfade = clamp((float)st.xfade / (float)std::max(1, st.duration), 0.0f, 1.0f);
            L.steps.push_back(v);
        }
    }

    void rebuildSound(bool setLabel = true)
    {
        auto snd = std::make_unique<WsSound>();
        std::string info;
        bool any = false;
        const bool fit16 = getInt(extraP(xSyxClock)) == 1;
        {
            std::lock_guard<std::mutex> lock(bankMutex_);
            const int pi = getInt(extraP(xPatch)), si = getInt(gSyxSeq);
            if (pi > 0 && pi <= (int)patchList_.size())
            {
                const ws::Bank& bank = bank_.banks[(size_t)patchList_[(size_t)pi - 1].first];
                const ws::Program& p = bank.programs[(size_t)patchList_[(size_t)pi - 1].second];
                snd->patch = true;
                snd->numLayers = mpc::clamp(p.numWaves, 1, 4);
                info = snd->numLayers == 1 ? "Single" : snd->numLayers == 2 ? "Double" : "Quad";
                for (int k = 0; k < snd->numLayers; ++k)
                {
                    const ws::Osc& o = p.osc[k];
                    WsLayer& L = snd->layer[k];
                    L.pitch = (float)o.coarse + (float)o.fine * 0.01f;
                    const ws::WaveSeq* q = ws::seqFor(bank, o);
                    std::string tag;
                    if (q && !q->steps.empty()) { resolveSeq(*q, L, fit16); tag = "Seq"; }
                    else if (o.isWaveSeq()) { L.table = substituteWave(1000 + o.seqIndex()); tag = "ROMseq"; }
                    else { L.table = tableFor(o.romWave()); tag = o.romWave() >= 0 && o.romWave() < wsw::kNumRomWaves ? std::string(wsw::kName[o.romWave()]) : "W" + std::to_string(o.romWave()); }
                    info += std::string(" ") + "ABCD"[k] + ":" + tag;
                }
                const ws::Envelope& e = p.osc[0].ampEnv;
                snd->att = ws::rateToSeconds(e.rate[0]); snd->d1 = ws::rateToSeconds(e.rate[1]);
                snd->d2 = ws::rateToSeconds(e.rate[2]); snd->rel = ws::rateToSeconds(e.rate[3]);
                snd->l0 = e.level[0] / 99.0f; snd->l1 = e.level[1] / 99.0f; snd->l2 = e.level[2] / 99.0f; snd->l3 = e.level[3] / 99.0f;
                if (std::fmax(snd->l1, std::fmax(snd->l2, snd->l3)) < 0.05f) snd->l1 = snd->l2 = snd->l3 = 1.0f;
                snd->cutoff = 80.0f * std::exp2((float)mpc::clamp(p.osc[0].cutoff, 0, 99) / 99.0f * 8.0f);
                for (int k = 0; k < 5; ++k)
                {
                    snd->vx[k] = clamp(((float)p.mixX[k] - 127.5f) / 127.5f, -1.0f, 1.0f);
                    snd->vy[k] = clamp(((float)p.mixY[k] - 127.5f) / 127.5f, -1.0f, 1.0f);
                }
                for (int k = 0; k < 4; ++k) snd->seg[k] = ws::rateToSeconds(p.mixRate[k]);
                snd->vecLoop = mpc::clamp(p.mixLoop, 0, 4);
                snd->vecRepeats = p.mixRepeats;
                snd->vecEnv = snd->numLayers > 1;
                any = true;
            }
            else if (si > 0 && si <= (int)seqList_.size())
            {
                const ws::WaveSeq& q = bank_.banks[(size_t)seqList_[(size_t)si - 1].first].waveSeqs[(size_t)seqList_[(size_t)si - 1].second];
                resolveSeq(q, snd->layer[0], fit16);
                info = "Seq " + std::to_string(q.steps.size()) + " steps";
                if (q.loopCount != 0) info += " loop " + std::to_string(q.loopStart + 1) + "-" + std::to_string(q.loopEnd + 1);
                any = !snd->layer[0].steps.empty();
            }
            else info = files_.empty() ? "No Wavestation files" : "Lanes";
            if (info.size() > 31) info.resize(31);
            info_ = info;
        }
        if (setLabel) set(extraP(xInfo), (float)(labelHash(info) % 1000u));
        const WsSound* publishNow = any ? snd.get() : nullptr;
        if (any)
        {
            soundPool_.push_back(std::move(snd));
            if (soundPool_.size() > 16) soundPool_.erase(soundPool_.begin());   // far older than any block in flight
        }
        sound_.store(publishNow, std::memory_order_release);
    }

    static uint32_t labelHash(const std::string& t) { uint32_t h = 2166136261u; for (unsigned char c : t) h = (h ^ c) * 16777619u; return h; }

    // ---- presets -----------------------------------------------------------------------------
    struct Patch
    {
        std::vector<float> v;
        void lane(int ln, std::initializer_list<int> steps, int len)
        {
            int s = 0;
            for (int x : steps) { if (s < kSteps) v[(size_t)stepP(ln, s++)] = (float)x; }
            for (; s < kSteps; ++s) v[(size_t)stepP(ln, s)] = v[(size_t)stepP(ln, s % std::max(1, (int)steps.size()))];
            v[(size_t)laneLen(ln)] = (float)std::min(len, kSteps);
        }
        void layer(int l, int wave, int oct, float db) { v[(size_t)layerP(l, 0)] = (float)wave; v[(size_t)layerP(l, 1)] = (float)oct; v[(size_t)layerP(l, 2)] = db; }
        void rnd(int ln, float pct) { v[(size_t)laneRnd(ln)] = pct; }
        float& operator[](int i) { return v[(size_t)i]; }
    };

    void addPrograms()
    {
        auto base = [this]() { Patch p; p.v.resize((size_t)numParams()); for (int i = 0; i < numParams(); ++i) p.v[(size_t)i] = param(i).def; return p; };

        addProgram("Init Lanes", base().v);

        { Patch p = base();   // hyperpop: bright, octave-jumping, short chops
          p[gCutoff] = 14000; p[gReso] = 25; p[gDrive] = 45; p[gXfade] = 0; p[gGlide] = 25; p[gDelayMix] = 25; p[gDelayTime] = 0; p[gReverbMix] = 15; p[gModAmt] = 30;
          p.layer(0, 8, 0, 0); p.layer(1, 4, 1, -6); p.layer(2, 27, 0, -9); p.layer(3, 36, 2, -14);
          p.lane(lTiming, { T16, T32, T32, T16, T16, T32, T32, T16 }, 6);
          p.lane(lWave, { 0, 12, 35, 8, 37, 12 }, 5);
          p.lane(lPitch, { 0, 12, 24, 12, 7, 19, 12, 0 }, 7);
          p.lane(lShape, { 75, 90, 85, 60, 90 }, 5);
          p.lane(lMod, { 90, 40, 70, 20, 100, 50 }, 6);
          p.rnd(lPitch, 15); p.rnd(lWave, 20);
          p[gOutput] = -0.7f; addProgram("Hyperpop Glitch", p.v); }

        { Patch p = base();   // hyperpop vocal chops: formant waves, bright stepping
          p[gCutoff] = 12000; p[gDrive] = 25; p[gXfade] = 15; p[gGlide] = 40; p[gDelayMix] = 20; p[gReverbMix] = 20; p[gDetune] = 12;
          p.layer(0, 10, 0, 0); p.layer(1, 12, 1, -8); p.layer(2, 15, 0, -6); p.layer(3, 0, 0, -18);
          p.lane(lTiming, { T16 }, 16);
          p.lane(lWave, { 0, 1, 2, 3, 4, 5, 2, 1 }, 6);
          p.lane(lPitch, { 0, 7, 12, 15, 12, 7, 19, 12 }, 8);
          p.lane(lShape, { 60, 40, 70, 50 }, 4);
          p.lane(lMod, { 60, 90, 40, 80, 50 }, 5);
          p[gOutput] = -2.1f; addProgram("Hyperpop Vox Chop", p.v); }

        { Patch p = base();   // slushwave: hazy pads, long crossfades, drifting vector, lots of space
          p[gCutoff] = 3200; p[gReso] = 10; p[gXfade] = 90; p[gGlide] = 120; p[gAttack] = 120; p[gRelease] = 1800;
          p[gVecLfo] = 4; p[gVecDepth] = 75; p[gReverbMix] = 60; p[gDelayMix] = 35; p[gDelayTime] = 2; p[gModAmt] = 20; p[gDetune] = 18;
          p.layer(0, 40, 0, 0); p.layer(1, 43, 1, -6); p.layer(2, 41, 0, -4); p.layer(3, 44, -1, -8);
          p.lane(lTiming, { T8D, T8D, T8 }, 3);
          p.lane(lWave, { 0, 2, 1, 4 }, 4);
          p.lane(lPitch, { 0, 7, 12, 5, 10 }, 5);
          p.lane(lShape, { 0, 10, 0, 20 }, 4);
          p.lane(lMod, { 40, 60, 50, 70, 30 }, 5);
          p[gOutput] = -12.1f; addProgram("Slushwave Haze", p.v); }

        { Patch p = base();   // slushwave: slow gliding lead with chorus-like detune
          p[gCutoff] = 2600; p[gXfade] = 70; p[gGlide] = 260; p[gAttack] = 40; p[gRelease] = 1200; p[gLaneSync] = 1;
          p[gVecLfo] = 3; p[gVecDepth] = 50; p[gReverbMix] = 50; p[gDelayMix] = 40; p[gDelayTime] = 3; p[gDetune] = 25;
          p.layer(0, 42, 0, 0); p.layer(1, 5, 1, -10); p.layer(2, 43, 0, -5); p.layer(3, 40, 1, -12);
          p.lane(lTiming, { T4, T8, T8, T4, T8 }, 4);
          p.lane(lWave, { 0 }, 1);
          p.lane(lPitch, { 0, 3, 7, 10, 12, 10, 7, 3 }, 8);
          p.lane(lShape, { 0 }, 1);
          p.lane(lMod, { 30, 50, 70, 50 }, 4);
          p[gOutput] = -9.0f; addProgram("Slushwave Drift", p.v); }

        { Patch p = base();   // plugg / PlugnB bells: FM bells + kalimba, pentatonic, bouncy
          p[gCutoff] = 9000; p[gXfade] = 5; p[gSwing] = 20; p[gDelayMix] = 25; p[gDelayTime] = 2; p[gReverbMix] = 35; p[gRelease] = 600;
          p.layer(0, 16, 0, 0); p.layer(1, 45, 1, -8); p.layer(2, 46, 0, -6); p.layer(3, 19, 1, -14);
          p.lane(lTiming, { T16, T16, T16T, T16T, T16T, T16, T8 }, 7);
          p.lane(lWave, { 0, 0, 29, 30 }, 4);
          p.lane(lPitch, { 0, 3, 7, 10, 12, 15, 10, 7 }, 6);
          p.lane(lShape, { 55, 65, 55, 75, 45 }, 5);
          p.lane(lMod, { 60, 40, 70 }, 3);
          p.rnd(lPitch, 10);
          p[gOutput] = 1.7f; addProgram("PlugnB Bells", p.v); }

        { Patch p = base();   // PlugnB airy keys: FM EP + airy layer, maj9 shapes
          p[gCutoff] = 6500; p[gXfade] = 20; p[gSwing] = 25; p[gDelayMix] = 20; p[gReverbMix] = 40; p[gRelease] = 900; p[gAttack] = 8;
          p.layer(0, 17, 0, 0); p.layer(1, 44, 1, -10); p.layer(2, 5, -1, -6); p.layer(3, 40, 1, -12);
          p.lane(lTiming, { T8, T8, T16, T16, T8D }, 5);
          p.lane(lWave, { 0 }, 1);
          p.lane(lPitch, { 0, 4, 7, 11, 14, 11, 7, 4 }, 5);
          p.lane(lShape, { 35, 45, 30 }, 3);
          p.lane(lMod, { 50, 70, 40, 60 }, 4);
          p[gOutput] = -3.8f; addProgram("PlugnB Airy Keys", p.v); }

        { Patch p = base();   // future R&B: wobbly FM EP, filter movement, swung 8ths/triplets
          p[gCutoff] = 2400; p[gReso] = 35; p[gModAmt] = 70; p[gXfade] = 30; p[gGlide] = 80; p[gSwing] = 35; p[gDrive] = 20; p[gReverbMix] = 30; p[gDelayMix] = 15;
          p.layer(0, 17, 0, 0); p.layer(1, 7, 0, -8); p.layer(2, 43, -1, -4); p.layer(3, 22, 0, -12);
          p.lane(lTiming, { T8, T8T, T8T, T8T, T8, T4 }, 6);
          p.lane(lWave, { 0, 0, 26 }, 3);
          p.lane(lPitch, { 0, 10, 7, 3, 12, 10 }, 4);
          p.lane(lShape, { 20, 40, 30, 10 }, 4);
          p.lane(lMod, { 10, 90, 30, 70, 50 }, 5);
          p[gOutput] = -9.9f; addProgram("Future RnB Wobble", p.v); }

        { Patch p = base();   // future R&B pluck: triplet plucks, wide
          p[gCutoff] = 7000; p[gReso] = 20; p[gXfade] = 0; p[gSwing] = 15; p[gReverbMix] = 30; p[gDelayMix] = 25; p[gDelayTime] = 4; p[gDetune] = 15;
          p.layer(0, 21, 0, 0); p.layer(1, 6, 1, -8); p.layer(2, 45, 0, -7); p.layer(3, 18, -1, -10);
          p.lane(lTiming, { T16T }, 12);
          p.lane(lWave, { 0, 0, 3 }, 3);
          p.lane(lPitch, { 0, 7, 12, 3, 10, 15 }, 6);
          p.lane(lShape, { 70, 80, 60, 85 }, 4);
          p.lane(lMod, { 70, 30, 90 }, 3);
          p[gOutput] = 3.0f; addProgram("Future RnB Pluck", p.v); }

        { Patch p = base();   // K-pop arp: square/pulse/chip, major arp, bright and tight
          p[gCutoff] = 15000; p[gReso] = 10; p[gXfade] = 0; p[gDelayMix] = 20; p[gDelayTime] = 2; p[gReverbMix] = 20; p[gRelease] = 200;
          p.layer(0, 1, 0, 0); p.layer(1, 2, 1, -9); p.layer(2, 35, 0, -6); p.layer(3, 8, -1, -12);
          p.lane(lTiming, { T16 }, 16);
          p.lane(lWave, { 0, 0, 34, 0, 1 }, 5);
          p.lane(lPitch, { 0, 4, 7, 12, 16, 12, 7, 4 }, 8);
          p.lane(lShape, { 50, 65, 55, 70 }, 4);
          p.lane(lMod, { 70, 50, 90, 60 }, 4);
          p[gOutput] = -0.9f; addProgram("Kpop Arp", p.v); }

        { Patch p = base();   // K-pop synth stab: saw/sync stabs in a syncopated rhythm
          p[gCutoff] = 11000; p[gReso] = 20; p[gDrive] = 30; p[gXfade] = 0; p[gReverbMix] = 18; p[gDelayMix] = 12; p[gDetune] = 20;
          p.layer(0, 8, 0, 0); p.layer(1, 38, 0, -6); p.layer(2, 0, 1, -8); p.layer(3, 1, -1, -10);
          p.lane(lTiming, { T8, T16, T16, T8D, T16, T8, T8 }, 7);
          p.lane(lWave, { 0, 30, 0, 29 }, 4);
          p.lane(lPitch, { 0, 0, 12, 0, 7, 0, 12, 10 }, 8);
          p.lane(lShape, { 40, 60, 60, 30, 70, 40, 50 }, 7);
          p.lane(lMod, { 80, 40, 60 }, 3);
          p[gOutput] = -8.6f; addProgram("Kpop Synth Stab", p.v); }

        // ---- 1.2: video-game / chiptune arps and more rhythmic sequences ----------------------
        { Patch p = base();   // chip arp: square + pulse, fast major arpeggio, Song sync so chords stay locked
          p[gCutoff] = 16000; p[gXfade] = 0; p[gGlide] = 0; p[gLaneSync] = 1; p[gDelayMix] = 18; p[gDelayTime] = 1; p[gReverbMix] = 12; p[gRelease] = 120;
          p.layer(0, 1, 0, 0); p.layer(1, 3, 1, -10); p.layer(2, 35, -1, -7); p.layer(3, 2, 0, -14);
          p.lane(lTiming, { T32 }, 8);
          p.lane(lWave, { 0, 2, 0, 1 }, 4);
          p.lane(lPitch, { 0, 4, 7, 12, 16, 19, 24, 19 }, 8);
          p.lane(lShape, { 35, 45, 35, 55 }, 4);
          p.lane(lMod, { 80, 60 }, 2);
          p[gOutput] = -6.7f; addProgram("Chip Arp Major", p.v); }

        { Patch p = base();   // 8-bit minor arp: bit saw + pulse, 16ths with an octave turnaround
          p[gCutoff] = 12000; p[gXfade] = 0; p[gLaneSync] = 1; p[gDelayMix] = 22; p[gDelayTime] = 2; p[gReverbMix] = 15; p[gRelease] = 150;
          p.layer(0, 36, 0, 0); p.layer(1, 3, 1, -9); p.layer(2, 35, 0, -6); p.layer(3, 1, -1, -12);
          p.lane(lTiming, { T16 }, 8);
          p.lane(lWave, { 0, 0, 2 }, 3);
          p.lane(lPitch, { 0, 3, 7, 12, 15, 12, 7, 3 }, 8);
          p.lane(lShape, { 50, 60 }, 2);
          p.lane(lMod, { 70, 40, 90 }, 3);
          p[gOutput] = -2.7f; addProgram("Chip Arp Minor", p.v); }

        { Patch p = base();   // handheld-console bass: pulse octave bass line
          p[gCutoff] = 5000; p[gReso] = 15; p[gXfade] = 0; p[gReverbMix] = 5; p[gDelayMix] = 0; p[gRelease] = 90;
          p.layer(0, 2, -1, 0); p.layer(1, 35, -1, -4); p.layer(2, 1, 0, -14); p.layer(3, 3, -2, -10);
          p.lane(lTiming, { T16 }, 8);
          p.lane(lWave, { 0 }, 1);
          p.lane(lPitch, { 0, 0, 12, 0, 7, 0, 10, 12 }, 8);
          p.lane(lShape, { 45, 70, 45, 70, 45, 70, 60, 50 }, 8);
          p.lane(lMod, { 50 }, 1);
          p[gOutput] = -2.9f; addProgram("Handheld Bass Seq", p.v); }

        { Patch p = base();   // dungeon arpeggio: minor triplets, pulse 25 + triangle
          p[gCutoff] = 9000; p[gXfade] = 0; p[gLaneSync] = 1; p[gDelayMix] = 30; p[gDelayTime] = 4; p[gReverbMix] = 25; p[gRelease] = 250;
          p.layer(0, 2, 0, 0); p.layer(1, 35, -1, -5); p.layer(2, 4, 1, -12); p.layer(3, 3, 0, -14);
          p.lane(lTiming, { T16T }, 6);
          p.lane(lWave, { 0, 1 }, 2);
          p.lane(lPitch, { 0, 3, 7, 10, 12, 7 }, 6);
          p.lane(lShape, { 40, 55, 50 }, 3);
          p.lane(lMod, { 60, 30, 80, 40, 70, 50 }, 6);
          p[gOutput] = -3.2f; addProgram("Dungeon Arp", p.v); }

        { Patch p = base();   // level up: rising 1/32 run over two octaves
          p[gCutoff] = 15000; p[gXfade] = 0; p[gLaneSync] = 1; p[gDelayMix] = 25; p[gDelayTime] = 0; p[gReverbMix] = 20; p[gRelease] = 200;
          p.layer(0, 1, 0, 0); p.layer(1, 35, 1, -6); p.layer(2, 3, 0, -10); p.layer(3, 47, 0, -26);
          p.lane(lTiming, { T32 }, 8);
          p.lane(lWave, { 0, 0, 0, 2 }, 4);
          p.lane(lPitch, { 0, 4, 7, 12, 16, 19, 24, 28 }, 8);
          p.lane(lShape, { 70 }, 1);
          p.lane(lMod, { 40, 50, 60, 70, 80, 90, 100, 100 }, 8);
          p[gOutput] = -2.3f; addProgram("Level Up", p.v); }

        { Patch p = base();   // pixel bells: chip triangle + FM glass, pentatonic with a little chance
          p[gCutoff] = 11000; p[gXfade] = 5; p[gSwing] = 10; p[gDelayMix] = 30; p[gDelayTime] = 2; p[gReverbMix] = 35; p[gRelease] = 500;
          p.layer(0, 35, 0, 0); p.layer(1, 19, 1, -9); p.layer(2, 45, 0, -7); p.layer(3, 16, 2, -16);
          p.lane(lTiming, { T16, T16, T8, T16, T16, T16, T8 }, 7);
          p.lane(lWave, { 0, 0, 10 }, 3);
          p.lane(lPitch, { 0, 2, 4, 7, 9, 12, 9, 7 }, 8);
          p.lane(lShape, { 60, 75, 50, 80, 65 }, 5);
          p.lane(lMod, { 70, 50 }, 2);
          p.rnd(lPitch, 20);
          p[gOutput] = 0.2f; addProgram("Pixel Bells", p.v); }

        { Patch p = base();   // hyperpop chip rush: bit saw + square, octave jumps, drive
          p[gCutoff] = 15000; p[gReso] = 20; p[gDrive] = 50; p[gXfade] = 0; p[gGlide] = 15; p[gDelayMix] = 20; p[gDelayTime] = 0; p[gReverbMix] = 12; p[gDetune] = 14;
          p.layer(0, 36, 0, 0); p.layer(1, 1, 1, -7); p.layer(2, 37, 0, -9); p.layer(3, 35, 2, -15);
          p.lane(lTiming, { T32, T32, T16, T32, T32, T16, T16 }, 7);
          p.lane(lWave, { 0, 1, 0, 2, 3 }, 5);
          p.lane(lPitch, { 0, 12, 0, 24, 7, 19, 12, 31 }, 8);
          p.lane(lShape, { 70, 85, 60, 90 }, 4);
          p.lane(lMod, { 100, 30, 70, 50, 90 }, 5);
          p.rnd(lPitch, 12);
          p[gOutput] = -1.0f; addProgram("Hyperpop Chip Rush", p.v); }

        { Patch p = base();   // slushwave tape arp: warm waves, triplet 8ths, glide and long echoes
          p[gCutoff] = 2800; p[gXfade] = 45; p[gGlide] = 90; p[gLaneSync] = 1; p[gVecLfo] = 3; p[gVecDepth] = 40; p[gDelayMix] = 40; p[gDelayTime] = 2; p[gReverbMix] = 55; p[gRelease] = 900; p[gDetune] = 22;
          p.layer(0, 43, 0, 0); p.layer(1, 42, 1, -8); p.layer(2, 5, 0, -6); p.layer(3, 44, -1, -10);
          p.lane(lTiming, { T8T }, 6);
          p.lane(lWave, { 0, 0, 1 }, 3);
          p.lane(lPitch, { 0, 7, 11, 14, 11, 7 }, 6);
          p.lane(lShape, { 20, 35 }, 2);
          p.lane(lMod, { 30, 50, 40 }, 3);
          p[gOutput] = -9.5f; addProgram("Slushwave Tape Arp", p.v); }

        { Patch p = base();   // PlugnB pluck sequence: kalimba + marimba, swung 16ths
          p[gCutoff] = 8000; p[gXfade] = 0; p[gSwing] = 30; p[gDelayMix] = 28; p[gDelayTime] = 2; p[gReverbMix] = 30; p[gRelease] = 400;
          p.layer(0, 45, 0, 0); p.layer(1, 46, 1, -8); p.layer(2, 16, 0, -10); p.layer(3, 5, -1, -9);
          p.lane(lTiming, { T16, T16, T16, T8, T16, T16T, T16T, T16T }, 8);
          p.lane(lWave, { 0, 1, 0, 0, 1 }, 5);
          p.lane(lPitch, { 0, 7, 10, 12, 15, 12, 10, 7 }, 8);
          p.lane(lShape, { 65, 75, 60, 80 }, 4);
          p.lane(lMod, { 50, 70, 40 }, 3);
          p[gOutput] = 0.8f; addProgram("PlugnB Pluck Seq", p.v); }

        { Patch p = base();   // K-pop chord pulse: sync saws gated in a 16th rhythm
          p[gCutoff] = 9000; p[gReso] = 15; p[gDrive] = 20; p[gXfade] = 0; p[gLaneSync] = 1; p[gReverbMix] = 20; p[gDelayMix] = 10; p[gDetune] = 18;
          p.layer(0, 38, 0, 0); p.layer(1, 8, 0, -5); p.layer(2, 0, 1, -9); p.layer(3, 1, -1, -11);
          p.lane(lTiming, { T16 }, 8);
          p.lane(lWave, { 0 }, 1);
          p.lane(lPitch, { 0 }, 1);
          p.lane(lShape, { 30, 90, 60, 30, 90, 30, 60, 90 }, 8);
          p.lane(lMod, { 90, 40, 70, 90, 40, 80, 60, 40 }, 8);
          p[gOutput] = -3.9f; addProgram("Kpop Chord Pulse", p.v); }

        { Patch p = base();   // vox gate: formant waves gated in 16ths
          p[gCutoff] = 10000; p[gXfade] = 10; p[gLaneSync] = 1; p[gReverbMix] = 30; p[gDelayMix] = 20; p[gDelayTime] = 1; p[gDetune] = 10;
          p.layer(0, 10, 0, 0); p.layer(1, 15, 0, -6); p.layer(2, 12, 1, -10); p.layer(3, 40, 0, -10);
          p.lane(lTiming, { T16 }, 8);
          p.lane(lWave, { 0, 1, 2, 3, 4 }, 5);
          p.lane(lPitch, { 0 }, 1);
          p.lane(lShape, { 40, 80, 60, 85, 40, 80, 50, 90 }, 8);
          p.lane(lMod, { 60, 80 }, 2);
          p[gOutput] = -0.9f; addProgram("Vox Gate 16ths", p.v); }

        { Patch p = base();   // digi bounce: PPG-style digital waves stepping, dotted rhythm
          p[gCutoff] = 7000; p[gReso] = 30; p[gModAmt] = 55; p[gXfade] = 20; p[gLaneSync] = 1; p[gDelayMix] = 25; p[gDelayTime] = 2; p[gReverbMix] = 25;
          p.layer(0, 24, 0, 0); p.layer(1, 28, 1, -8); p.layer(2, 31, 0, -10); p.layer(3, 26, -1, -9);
          p.lane(lTiming, { T16D, T16D, T8 }, 3);
          p.lane(lWave, { 0, 1, 2, 3, 4, 5, 6 }, 7);
          p.lane(lPitch, { 0, 0, 7, 0, 5 }, 5);
          p.lane(lShape, { 30, 50, 20 }, 3);
          p.lane(lMod, { 20, 60, 90, 40 }, 4);
          p[gOutput] = -0.8f; addProgram("Digi Bounce", p.v); }

        { Patch p = base();   // classic wave-sequence pad (uses the first .syx sequence when one is loaded)
          p[gCutoff] = 5000; p[gXfade] = 50; p[gAttack] = 60; p[gRelease] = 1500; p[gReverbMix] = 45; p[gDelayMix] = 20; p[gVecLfo] = 4; p[gVecDepth] = 50;
          p[gSyxSeq] = 1;
          p.lane(lTiming, { T8 }, 16); p.lane(lShape, { 0 }, 1); p.lane(lPitch, { 0 }, 1); p.lane(lMod, { 50 }, 1);
          p[gOutput] = -12.5f; addProgram("Wavestation Seq", p.v); }

        { Patch p = base();   // plays the first program of the selected WS Bank
          p[extraP(xPatch)] = 1; p[gReverbMix] = 30; p[gDelayMix] = 15; p[gXfade] = 50;
          p[gOutput] = -6.0f; addProgram("Wavestation Patch", p.v); }

        // 1.3: presets that show off the mod matrix
        auto mod = [](Patch& p, int slot, int src, int dst, float amt)
        { p[slotP(slot, 0)] = (float)src; p[slotP(slot, 1)] = (float)dst; p[slotP(slot, 2)] = amt; };
        auto lfo = [](Patch& p, int i, int shape, int rate, bool key)
        { p[modP(i == 0 ? mLfo1Shape : mLfo2Shape)] = (float)shape; p[modP(i == 0 ? mLfo1Rate : mLfo2Rate)] = (float)rate; p[modP(i == 0 ? mLfo1Sync : mLfo2Sync)] = key ? 1.0f : 0.0f; };

        { Patch p = base();   // chiptune arp: push the mod wheel for vibrato, the env opens each note
          p[gCutoff] = 6500; p[gReso] = 20; p[gXfade] = 0; p[gDelayMix] = 20; p[gDelayTime] = 0; p[gReverbMix] = 12;
          p.layer(0, 4, 0, 0); p.layer(1, 4, 1, -12); p.layer(2, 8, 0, -48); p.layer(3, 8, 0, -48);
          p.lane(lTiming, { T16 }, 1);
          p.lane(lWave, { 0 }, 1);
          p.lane(lPitch, { 0, 4, 7, 12, 7, 4 }, 6);
          p.lane(lShape, { 70 }, 1);
          p.lane(lMod, { 50 }, 1);
          lfo(p, 0, 0, 2, true);                                    // sine, 1/16
          mod(p, 0, sWheel, dLfo1Depth, 100); mod(p, 1, sLfo1, dVibrato, 50);
          mod(p, 2, sEnv, dCutoff, 45);
          p[modP(mEnvA)] = 0; p[modP(mEnvD)] = 180; p[modP(mEnvS)] = 10;
          p[gOutput] = 1.5f; addProgram("Mod Wheel Chip Vibrato", p.v); }

        { Patch p = base();   // wobble: saw LFO on the filter, random pan per 16th
          p[gCutoff] = 1800; p[gReso] = 55; p[gDrive] = 30; p[gXfade] = 10; p[gReverbMix] = 18; p[gModAmt] = 10;
          p.layer(0, 2, -1, 0); p.layer(1, 2, 0, -6); p.layer(2, 12, -1, -10); p.layer(3, 8, 0, -48);
          p.lane(lTiming, { T8, T8, T16, T16, T8 }, 5);
          p.lane(lWave, { 0 }, 1);
          p.lane(lPitch, { 0, 0, 12, 0, 7 }, 5);
          p.lane(lShape, { 0 }, 1);
          p.lane(lMod, { 50 }, 1);
          lfo(p, 0, 3, 4, false);                                   // saw down, 1/8, locked to the song
          lfo(p, 1, 5, 2, false);                                   // S&H, 1/16
          mod(p, 0, sLfo1, dCutoff, 65); mod(p, 1, sLfo2, dPan, 45); mod(p, 2, sVel, dLevel, 30);
          p[gOutput] = -9.5f; addProgram("Matrix Wobble", p.v); }

        { Patch p = base();   // drifting pad: two slow LFOs steer the vector joystick
          p[gCutoff] = 4200; p[gReso] = 10; p[gXfade] = 60; p[gAttack] = 400; p[gRelease] = 2500; p[gReverbMix] = 55; p[gDelayMix] = 20; p[gDetune] = 14;
          p.layer(0, 14, 0, 0); p.layer(1, 22, 0, 0); p.layer(2, 30, 1, -4); p.layer(3, 6, -1, -2);
          p.lane(lTiming, { T1 }, 1);
          p.lane(lWave, { 0, 3, 1 }, 3);
          p.lane(lPitch, { 0 }, 1);
          p.lane(lShape, { 0 }, 1);
          p.lane(lMod, { 50 }, 1);
          lfo(p, 0, 1, 11, false);                                  // triangle, 4 bars
          lfo(p, 1, 6, 10, false);                                  // smooth random, 2 bars
          mod(p, 0, sLfo1, dVecX, 70); mod(p, 1, sLfo2, dVecY, 60); mod(p, 2, sLfo2, dCutoff, 25); mod(p, 3, sRandom, dDetune, 20);
          p[gOutput] = -12.0f; addProgram("Vector Drift Pad", p.v); }

        { Patch p = base();   // pluck: the mod envelope sweeps the filter and drops the pitch in
          p[gCutoff] = 900; p[gReso] = 35; p[gXfade] = 0; p[gDelayMix] = 25; p[gDelayTime] = 2; p[gReverbMix] = 20; p[gRelease] = 350;
          p.layer(0, 0, 0, 0); p.layer(1, 4, 1, -9); p.layer(2, 8, 0, -48); p.layer(3, 8, 0, -48);
          p.lane(lTiming, { T8, T16, T16, T8, T8 }, 5);
          p.lane(lWave, { 0 }, 1);
          p.lane(lPitch, { 0, 7, 12, 3, 10 }, 5);
          p.lane(lShape, { 60 }, 1);
          p.lane(lMod, { 50 }, 1);
          mod(p, 0, sEnv, dCutoff, 85); mod(p, 1, sEnv, dPitch, 4); mod(p, 2, sVel, dCutoff, 30); mod(p, 3, sKey, dCutoff, 25);
          p[modP(mEnvA)] = 0; p[modP(mEnvD)] = 220; p[modP(mEnvS)] = 0;
          p[gOutput] = 0.5f; addProgram("Env Sweep Pluck", p.v); }

        { Patch p = base();   // chip arp whose LFO climbs in 4 steps across the bar, like a game bonus jingle
          p[gCutoff] = 9000; p[gReso] = 15; p[gXfade] = 0; p[gDelayMix] = 22; p[gDelayTime] = 0; p[gReverbMix] = 10;
          p.layer(0, 5, 0, 0); p.layer(1, 4, 1, -10); p.layer(2, 8, 0, -48); p.layer(3, 8, 0, -48);
          p.lane(lTiming, { T16 }, 1);
          p.lane(lWave, { 0 }, 1);
          p.lane(lPitch, { 0, 12, 7, 12 }, 4);
          p.lane(lShape, { 80 }, 1);
          p.lane(lMod, { 50 }, 1);
          lfo(p, 0, 7, 9, false);                                   // Arp Steps, 1 bar
          lfo(p, 1, 4, 3, false);                                   // square, 1/8T
          mod(p, 0, sLfo1, dPitch, 42); mod(p, 1, sLfo2, dLevel, 25);
          p[gOutput] = 2.0f; addProgram("Bonus Stage Climb", p.v); }
    }

    // ---- state -------------------------------------------------------------------------------
    static constexpr char kUid[5] = "EYdV";

    wl::WaveLibrary lib_;
    // Wavestation banks: owned by the parameter thread; the audio thread only sees sound_
    std::vector<std::string> files_;
    int bankFile_ = -1;
    ws::ImportResult bank_;
    std::vector<std::pair<int, int>> patchList_, seqList_, userWaves_;
    std::vector<std::string> patchNames_, seqNames_;
    std::string info_;
    std::mutex bankMutex_;
    std::atomic<const WsSound*> sound_ { nullptr };
    std::vector<std::unique_ptr<WsSound>> soundPool_;
    const WsSound* snd_ = nullptr;
    bool patchMode_ = false, seqMode_ = false, knobEnv_ = false;
    float pAttInc_ = 1.0f, pD1Inc_ = 1.0f, pD2Inc_ = 1.0f, pRelCoef_ = 0.999f;
    Voice voices_[kVoices];
    SeqState songSeq_;
    StepVals lastSongStep_;
    uint32_t ageCounter_ = 0;
    float lastNoteSemis_ = -1.0f;
    bool anyActive_ = false;
    int viewShown_[kNumViews];
    bool adoptView_ = false;

    double bpm_ = 120.0, freeClock_ = 0.0, lastPpq_ = 0.0, syxSpeed_ = 1.0;
    double vecClock_ = 0.0;
    bool wasPlaying_ = false;
    float swing_ = 0.0f;
    // 1.3 modulation
    struct Slot { int src = 0, dst = 0; float amt = 0.0f; };
    Slot slots_[kModSlots];
    int numSlots_ = 0;
    int lfoShape_[2] = { 0, 1 };
    double lfoBeats_[2] = { 1.0, 4.0 };
    bool lfoKey_[2] = { false, false };
    float menvAttInc_ = 1.0f, menvDecCoef_ = 0.9f, menvSus_ = 0.0f;
    float modWheel_ = 0.0f, pressure_ = 0.0f;
    // 1.4 pads and MPE
    int pad_ = 0, padTick_ = 0, padLayer_[4] = { 0, 1, 3, 2 }, pressDst_ = 0, slideDst_ = 0;
    bool padsOn_ = false, mpeOn_ = false;
    float padAmt_ = 1.0f, pressAmt_ = 0.0f, slideAmt_ = 0.0f;
    MpcePads pads_;
    mpc::dsp::MpeInput mpeIn_;
    std::atomic<int> shCorner_ { -1 }, shWave_[4] = { { -1 }, { -1 }, { -1 }, { -1 } };   // for the PADS page
    std::atomic<float> shX_ { 0.0f }, shY_ { 0.0f }, shPress_ { 0.0f };
    std::atomic<bool> quit_ { false };
    std::thread worker_;
    double bps_ = 120.0 / (60.0 * 44100.0);

    float outTarget_ = 1.0f, outGain_ = 1.0f, smooth_ = 0.01f;
    float drive_ = 0.0f, driveGain_ = 1.0f, driveComp_ = 1.0f;
    float delayMix_ = 0.0f, reverbMix_ = 0.0f;
    int   delaySamples_ = 11025, delayW_ = 0, verbTail_ = 0;
    float attackInc_ = 1.0f, releaseCoef_ = 0.999f, glideCoef_ = 1.0f;
    float cutoff_ = 9000.0f, resoK_ = 1.2f, modAmt_ = 0.4f, detune_ = 0.0f;
    int   layerOff_[kLayers] = {}, layerOct_[kLayers] = {};
    float layerLvl_[kLayers] = { 1, 1, 1, 1 };

    std::vector<float> delayL_, delayR_;
    Comb combL_[4], combR_[4];
    Allpass apL_[2], apR_[2];
};

MPC_PLUGIN_ENTRY(WaveLanes)
