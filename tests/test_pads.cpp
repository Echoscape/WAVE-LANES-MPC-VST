// Pad corners, MPE and the matrix. Build and run from the project folder:
//   g++ -std=c++17 -O2 -pthread -I../../framework -Isrc tests/test_pads.cpp -o build/dev/test_pads && build/dev/test_pads [state saved by 1.3]
#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include "mpc_plugin.h"
#include "dsp/math.h"
#include "dsp/wav.h"
#include "dsp/mpe.h"
#define private public
#include "../src/WaveLanes.cpp"
#undef private

static int fails = 0;
#define CHECK(c, ...) do { bool ok_ = (c); if (!ok_) ++fails; std::printf(ok_ ? "ok    " : "FAIL  "); std::printf(__VA_ARGS__); std::printf("\n"); } while (0)
using Buf = std::vector<float>;
static double rms(const Buf& b, size_t from = 0) { double e = 0; for (size_t i = from; i < b.size(); ++i) e += b[i] * b[i]; return std::sqrt(e / (double)std::max<size_t>(1, b.size() - from) + 1e-20); }
static double db(double x) { return 20.0 * std::log10(x + 1e-10); }

struct Rig
{
    WaveLanes p; std::vector<mpc::MidiEvent> q; double beat = 0;
    Rig() { p.internalSetSampleRate(44100.0); p.internalSetBlockSize(128); p.internalResume(); }
    int id(const char* n) { for (int i = 0; i < p.numParams(); ++i) if (p.param(i).name == n) return i; std::printf("no parameter %s\n", n); ++fails; return 0; }
    void set(const char* n, float v) { p.set(id(n), v); }
    void ev(int s, int ch, int a, int b = 0) { mpc::MidiEvent e; e.data[0] = (uint8_t)(s | ch); e.data[1] = (uint8_t)a; e.data[2] = (uint8_t)b; e.sampleOffset = 0; q.push_back(e); }
    void pos(int ch, float x, float y)                             // what the MPC sends for a finger at x, y (-1..1)
    { const int b = std::min(16383, std::max(0, (int)(8192 + x * 170))); ev(0xE0, ch, b & 127, b >> 7); ev(0xB0, ch, 74, std::min(127, std::max(0, (int)(64 + y * 63)))); }
    void on(int n, int ch) { ev(0x90, ch, n, 100); }
    void off(int n, int ch) { ev(0x80, ch, n, 0); }
    Buf run(double secs)
    {
        Buf out; int n = (int)(secs * 44100);
        while (n > 0)
        {
            const int k = std::min(128, n); float L[128] = {}, R[128] = {}; float* o[2] = { L, R };
            mpc::ProcessContext c; c.outputs = o; c.numOutputs = 2; c.numFrames = k; c.midi = q.data(); c.numMidiEvents = (int)q.size(); c.sampleRate = 44100;
            c.transport.valid = c.transport.tempoValid = true; c.transport.bpm = 120;
            p.process(c); q.clear(); for (int i = 0; i < k; ++i) out.push_back(0.5f * (L[i] + R[i])); n -= k;
        }
        return out;
    }
    Voice* voice(int ch) { for (auto& v : p.voices_) if (v.active && v.ch == ch) return &v; return nullptr; }
    void plain()                                                   // one long step, a different wave on every layer, no effects
    {
        set("Delay Mix", 0); set("Reverb Mix", 0); set("Xfade", 0); set("Mod Amount", 0); set("Cutoff", 18000); set("Detune", 0);
        set("Time Length", 1); set("Time 1", 9); set("Pitch Length", 1); set("Pitch 1", 0); set("Shape Length", 1); set("Shape 1", 0); set("Wave Length", 1);
        p.reset();
    }
};
static int waveFrameOf(Rig& r) { return WaveLanes::waveFrame(r.voice(1)->osc[2].table); }
static const float CX[4] = { -1, 1, -1, 1 }, CY[4] = { 1, 1, -1, -1 };
static const int CLOCKWISE[4] = { 0, 1, 3, 2 };

int main(int argc, char** argv)
{
    {   Rig r; CHECK(r.p.numParams() > kNumParams && r.id("MPE On") >= kNumParams && r.id("MPCe Pads") > r.id("MPE Slide Depth"), "new parameters come after every 1.3 parameter");
        CHECK(!r.p.getBool(r.p.pad_ + ppOn), "pads are off to begin with"); }

    for (int style = 0; style < 2; ++style)                        // every corner brings its own layer forward
        for (int c = 0; c < 4; ++c)
        {
            Rig r; r.plain(); r.set("MPCe Pads", 1); r.set("Pad Style", (float)style); r.run(0.01);
            r.pos(1, CX[c], CY[c]); r.on(60, 1); r.run(0.2);
            Voice* v = r.voice(1); const int want = CLOCKWISE[c]; float other = 0; if (v) for (int l = 0; l < 4; ++l) if (l != want) other = std::max(other, v->gain_[l]);
            CHECK(v && v->gain_[want] > 0.3f && other < 0.03f, "%s, corner %d plays layer %c alone (%.2f against %.3f)", style ? "Slide" : "Hit", c, "ABCD"[want], v ? v->gain_[want] : 0.0f, other);
        }
    {   // loudness stays put, also for a layer that is turned all the way down
        double lv[5];
        for (int c = -1; c < 4; ++c) { Rig r; r.plain(); for (int l = 0; l < 4; ++l) r.p.set(layerP(l, 0), 0), r.p.set(layerP(l, 1), 0); r.set("D Level", -48); r.set("MPCe Pads", 1); r.run(0.01); if (c >= 0) r.pos(1, CX[c], CY[c]); r.on(60, 1); r.run(0.1); r.run(0.2); Voice* v = r.voice(1); double e = 0; for (int l = 0; l < 4; ++l) e += v->gain_[l] * v->gain_[l]; lv[c + 1] = db(std::sqrt(e)); }
        bool ok = true; for (int k = 1; k < 5; ++k) ok = ok && std::fabs(lv[k] - lv[0]) < 0.3; CHECK(ok, "corners keep the mix's power (%.1f dB; corners %.1f %.1f %.1f %.1f)", lv[0], lv[1], lv[2], lv[3], lv[4]); }
    {   // no position, or pads off: untouched
        auto play = [](bool pads, bool move) { Rig r; r.set("MPCe Pads", pads); r.run(0.01); if (move) r.pos(3, 1, 1); r.on(60, 3); r.on(67, 4); return r.run(1.5); };
        CHECK(play(false, false) == play(true, false), "pads on without a position sounds exactly like pads off");
        CHECK(play(false, false) != play(true, true), "a corner changes the sound");
        CHECK(play(false, false) == play(false, true), "pads off ignores the position"); }
    {   // chord: each note has its own corner; a released note keeps it when its channel is used again
        Rig r; r.plain(); r.set("Release", 2000); r.set("MPCe Pads", 1); r.run(0.01);
        r.pos(1, -1, 1); r.on(60, 1); r.pos(2, 1, -1); r.on(64, 2); r.run(0.1);
        CHECK(r.voice(1)->gain_[0] > 0.3f && r.voice(1)->gain_[2] < 0.03f && r.voice(2)->gain_[2] > 0.3f && r.voice(2)->gain_[0] < 0.03f, "two pads, two corners, two layers at once");
        Voice* old = r.voice(1); r.off(60, 1); r.run(0.05); r.pos(1, 1, 1); r.on(72, 1); r.run(0.1);
        CHECK(old->active && old->releasing && old->gain_[0] > 0.3f && old->gain_[1] < 0.03f, "the released note keeps its corner while the next note uses another"); }
    {   // Hit latches, Slide follows
        for (int style = 0; style < 2; ++style) { Rig r; r.plain(); r.set("MPCe Pads", 1); r.set("Pad Style", (float)style); r.run(0.01); r.pos(1, -1, 1); r.on(60, 1); r.run(0.1); r.pos(1, 1, 1); r.run(0.2); Voice* v = r.voice(1);
            CHECK(style ? v->gain_[1] > 0.3f && v->gain_[0] < 0.05f : v->gain_[0] > 0.3f && v->gain_[1] < 0.05f, style ? "Slide: the finger moves the sound from A to B" : "Hit: moving afterwards changes nothing"); }
        Rig r; r.plain(); r.set("MPCe Pads", 1); r.set("Pad Style", 1); r.run(0.01); r.pos(1, -1, 1); r.on(48, 1); r.run(0.2); float big = 0, last = 0; bool first = true; float still = 0;
        { Buf b = r.run(0.3); for (float x : b) { if (!first) still = std::max(still, std::fabs(x - last)); last = x; first = false; } }
        for (int i = 0; i <= 40; ++i) { r.pos(1, -1 + i / 20.0f, 1); Buf b = r.run(0.01); for (float x : b) { big = std::max(big, std::fabs(x - last)); last = x; } }
        CHECK(big < still * 1.6f + 0.02f, "sliding adds no clicks (largest step %.3f, held still %.3f)", big, still); }
    {   // corners can be rearranged, amount scales
        Rig r; r.plain(); r.set("Top Left", 3); r.set("MPCe Pads", 1); r.run(0.01); r.pos(1, -1, 1); r.on(60, 1); r.run(0.1); CHECK(r.voice(1)->gain_[3] > 0.3f && r.voice(1)->gain_[0] < 0.03f, "Top Left set to D plays D");
        Rig a; a.plain(); a.set("Pad Amount", 0); a.set("MPCe Pads", 1); a.run(0.01); a.pos(1, -1, 1); a.on(60, 1); a.run(0.1); CHECK(a.voice(1)->gain_[2] > 0.1f, "Amount 0 leaves the mix alone"); }
    {   // MPE with the pads off: bend, press and slide per note
        Rig r; r.plain(); r.set("MPE On", 1); r.run(0.01); r.ev(0xE0, 1, 0, 64 + 16); r.on(60, 1); r.on(60, 2); r.run(0.1);
        CHECK(std::fabs(r.voice(1)->mSemis - 12) < 0.02f && std::fabs(r.voice(2)->mSemis) < 0.001f, "a quarter of 48 semitones bends one note an octave, the other stays");
        r.ev(0xD0, 2, 127); r.ev(0xB0, 2, 74, 127); r.run(0.2); CHECK(std::fabs(r.voice(2)->mOct - 1.6f) < 0.05f && r.voice(2)->mVecY > 0.5f && std::fabs(r.voice(1)->mOct) < 0.01f, "press opens that note's filter, slide moves its vector");
        r.off(60, 1); r.run(0.01); CHECK(r.voice(1)->releasing && r.voice(2)->held, "the same key on two channels releases separately");
        Rig b; b.plain(); b.set("MPCe Pads", 1); b.run(0.01); b.pos(1, 1, 1); b.on(60, 1); b.run(0.1); CHECK(std::fabs(b.voice(1)->mSemis) < 0.001f, "with the pads on, left-right never bends the pitch"); }
    {   // what is left a second after the note-offs is delay and reverb, not a stuck voice
        Rig r; r.set("MPE On", 1); r.run(0.01); for (int c = 1; c < 4; ++c) r.on(57 + 3 * c, c); r.run(0.3); for (int c = 1; c < 4; ++c) r.off(57 + 3 * c, c); r.run(1.0); int left = 0; for (auto& v : r.p.voices_) left += v.active; CHECK(left == 0, "every MPE note stops on its note-off"); }
    {   // plain MIDI still drives the matrix
        Rig r; r.plain(); r.p.set(slotP(0, 0), (float)sPressure); r.p.set(slotP(0, 1), (float)dCutoff); r.p.set(slotP(0, 2), 50); r.run(0.01); r.on(60, 0); r.ev(0xD0, 0, 127); r.run(0.05); CHECK(std::fabs(r.voice(0)->mOct - 2) < 0.02f, "aftertouch cable without MPE works as in 1.3"); }
    for (int n : { 1, 2, 4 })                                       // Wavestation programs with 1, 2 and 4 oscillators
    {   Rig r; r.plain(); WsSound s; s.patch = true; s.numLayers = n; for (int l = 0; l < 4; ++l) s.layer[l].table = l * 3; r.set("MPCe Pads", 1); r.p.sound_.store(&s); r.run(0.01);
        r.pos(1, 1, 1); r.on(60, 1); const double lv = rms(r.run(0.4), 4000); Voice* v = r.voice(1); r.p.publishPads();
        CHECK(v && lv > 0.0005 && std::isfinite(lv) && (n == 1 ? v->gain_[0] == 1.6f : v->gain_[1] > 0.5f && v->gain_[0] < 0.03f) && r.p.shWave_[1] == (n == 1 ? 0 : 3), "%d-oscillator Wavestation program: top right %s", n, n == 1 ? "leaves its only oscillator alone" : "plays oscillator B"); r.p.sound_.store(nullptr); r.p.reset(); }
    {   // readouts for the PADS page
        Rig r; r.set("MPCe Pads", 1); r.run(0.01); r.pos(1, 1, -1); r.on(60, 1); r.ev(0xD0, 1, 100); r.run(0.05); std::this_thread::sleep_for(std::chrono::milliseconds(120));
        CHECK(r.p.getInt(r.id("Pad Corner")) == 5 && r.p.get(r.id("Pad X")) > 90 && r.p.get(r.id("Pad Y")) < -90 && r.p.get(r.id("Pad Press")) > 70, "the page shows the corner, position and pressure");
        CHECK(r.p.getInt(r.id("Low Right Scope")) == waveFrameOf(r), "the corner's scope shows its layer's wave");
        r.off(60, 1); r.run(0.05); std::this_thread::sleep_for(std::chrono::milliseconds(120)); CHECK(r.p.getInt(r.id("Pad Corner")) == 1, "released: the page says Ready");
        r.set("MPCe Pads", 0); r.run(0.01); std::this_thread::sleep_for(std::chrono::milliseconds(120)); CHECK(r.p.getInt(r.id("Pad Corner")) == 0, "off: the page says Off"); }
    {   // programs leave the pads alone; state round trip
        Rig r; r.set("MPCe Pads", 1); r.p.setProgram(5); CHECK(r.p.getBool(r.p.pad_), "changing the program keeps the pads on");
        r.set("Low Left", 0); const std::vector<uint8_t> s = r.p.internalSaveState(); Rig t; t.p.internalLoadState(s.data(), s.size()); CHECK(t.p.getBool(t.p.pad_) && t.p.getInt(t.id("Low Left")) == 0, "a saved project brings the pads back"); }
    if (argc > 1)
    {   std::ifstream f(argv[1], std::ios::binary); std::string s((std::istreambuf_iterator<char>(f)), {}); Rig r;
        CHECK(!s.empty() && r.p.internalLoadState((const uint8_t*)s.data(), s.size()) && std::fabs(r.p.get(gCutoff) - 1234) < 1 && r.p.getInt(slotP(2, 0)) == sKey && !r.p.getBool(r.p.pad_), "a project saved by 1.3 opens with its values, pads off"); }
    {   // a storm of random input on every program
        Rig r; uint32_t z = 7; auto rnd = [&](int n) { z = z * 1664525u + 1013904223u; return (int)((z >> 8) % (uint32_t)n); }; bool bad = false; float peak = 0;
        for (int k = 0; k < r.p.numPrograms(); ++k) { r.p.setProgram(k); for (int i = 0; i < 120; ++i) { if (rnd(9) == 0) r.set("MPCe Pads", (float)rnd(2)); if (rnd(9) == 0) r.set("Pad Style", (float)rnd(2)); if (rnd(15) == 0) r.set("MPE On", (float)rnd(2));
            const int ch = rnd(16); r.pos(ch, rnd(200) / 100.0f - 1, rnd(200) / 100.0f - 1); r.ev(0xD0, ch, rnd(128)); if (rnd(2)) r.on(36 + rnd(48), ch); else r.off(36 + rnd(48), ch); for (float x : r.run(0.012)) { if (!std::isfinite(x)) bad = true; peak = std::max(peak, std::fabs(x)); } } }
        CHECK(!bad && peak <= 1.0f, "random pads, switches and programs: no bad samples, peak %.2f", peak); }
    std::printf(fails ? "%d FAILED\n" : "ALL PASSED (%d failures)\n", fails);
    return fails ? 1 : 0;
}
