// Wave Lanes - built-in wave library (all generated at load, no samples).
// SPDX-License-Identifier: MIT
//
// 48 single-cycle waves, each stored as 10 band-limited mip levels so high notes don't alias.
// Waves are designed in the time domain or as harmonic spectra, then band-limited with an FFT.
#pragma once

#include <cmath>
#include <complex>
#include <cstdint>
#include <string>
#include <vector>

namespace wl {

constexpr int   kTableSize = 1024;
constexpr int   kMipLevels = 10;      // level l keeps at most 512 >> l harmonics
constexpr int   kNumWaves  = 48;
constexpr float kPiF = 3.14159265358979f;

static const char* const kWaveNames[kNumWaves] = {
    "Saw", "Square", "Pulse 25", "Pulse 12", "Triangle", "Sine", "Sine+Oct", "Organ",
    "Brite Saw", "Hollow", "Vox Ah", "Vox Eh", "Vox Ee", "Vox Oh", "Vox Oo", "Choir",
    "FM Bell", "FM EP", "FM Bass", "FM Glass", "FM Metal", "FM Pluck", "FM Brass", "FM Wood",
    "Digi 4", "Digi 6", "Digi 8", "Digi 12", "Digi 16", "Digi 24", "Digi 32", "Grit",
    "Fold 1", "Fold 2", "Fold 3", "Chip Tri", "Bit Saw", "Sync 2", "Sync 3", "Sync 5",
    "Glass Pad", "String", "Flute", "Warm", "Airy", "Kalimba", "Marimba", "Noise Cyc",
};

// ---- minimal radix-2 FFT ---------------------------------------------------------------------
inline void fft(std::vector<std::complex<float>>& a, bool inverse)
{
    const int n = (int)a.size();
    for (int i = 1, j = 0; i < n; ++i)
    {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[(size_t)i], a[(size_t)j]);
    }
    for (int len = 2; len <= n; len <<= 1)
    {
        const float ang = 2.0f * kPiF / (float)len * (inverse ? 1.0f : -1.0f);
        const std::complex<float> wl(std::cos(ang), std::sin(ang));
        for (int i = 0; i < n; i += len)
        {
            std::complex<float> w(1.0f, 0.0f);
            for (int j = 0; j < len / 2; ++j)
            {
                const auto u = a[(size_t)(i + j)], v = a[(size_t)(i + j + len / 2)] * w;
                a[(size_t)(i + j)] = u + v;
                a[(size_t)(i + j + len / 2)] = u - v;
                w *= wl;
            }
        }
    }
    if (inverse) for (auto& x : a) x /= (float)n;
}

struct WaveTable
{
    std::vector<float> data;   // kMipLevels * (kTableSize + 1), +1 guard sample for interpolation
    const float* level(int l) const { return data.data() + (size_t)l * (kTableSize + 1); }
};

class WaveLibrary
{
public:
    static constexpr int kMaxUser = 484;    // single-cycle WAVs for Wavestation wave numbers (the 1.2 pack has 442)

    void build()
    {
        tables_.reserve(kNumWaves + kMaxUser);  // never reallocates: the audio thread may be reading
        tables_.resize(kNumWaves);
        std::vector<float> cyc(kTableSize);
        for (int w = 0; w < kNumWaves; ++w)
        {
            design(w, cyc);
            bandLimit(cyc, tables_[(size_t)w]);
        }
    }

    // Build an extra table from a user single-cycle (resampled to kTableSize).
    int addFromSamples(const std::vector<float>& src)
    {
        if (src.size() < 8 || (int)tables_.size() >= kNumWaves + kMaxUser) return -1;
        std::vector<float> cyc(kTableSize);
        for (int i = 0; i < kTableSize; ++i)
        {
            const float p = (float)i * (float)src.size() / (float)kTableSize;
            const int i0 = (int)p; const float f = p - (float)i0;
            cyc[(size_t)i] = src[(size_t)i0 % src.size()] * (1.0f - f) + src[(size_t)(i0 + 1) % src.size()] * f;
        }
        tables_.emplace_back();
        bandLimit(cyc, tables_.back());
        return (int)tables_.size() - 1;
    }

    int size() const { return (int)tables_.size(); }
    const WaveTable& table(int i) const { return tables_[(size_t)i]; }

    // Mip level for a phase increment (cycles per sample)
    static int levelFor(float inc)
    {
        // keep harmonics below ~0.45 * fs: harmonics allowed = 0.45 / inc
        const float allowed = 0.45f / (inc > 1.0e-7f ? inc : 1.0e-7f);
        int l = 0;
        while (l < kMipLevels - 1 && (float)(512 >> l) > allowed) ++l;
        return l;
    }

private:
    std::vector<WaveTable> tables_;

    static void bandLimit(const std::vector<float>& cyc, WaveTable& out)
    {
        std::vector<std::complex<float>> spec((size_t)kTableSize);
        float mean = 0.0f;
        for (float v : cyc) mean += v;
        mean /= (float)kTableSize;
        for (int i = 0; i < kTableSize; ++i) spec[(size_t)i] = cyc[(size_t)i] - mean;
        fft(spec, false);

        out.data.assign((size_t)kMipLevels * (kTableSize + 1), 0.0f);
        float norm = 0.0f;
        std::vector<std::complex<float>> tmp((size_t)kTableSize);
        for (int l = 0; l < kMipLevels; ++l)
        {
            const int maxH = 512 >> l;
            for (int k = 0; k < kTableSize; ++k)
            {
                const int h = k <= kTableSize / 2 ? k : kTableSize - k;
                tmp[(size_t)k] = (h >= 1 && h <= maxH && h < kTableSize / 2) ? spec[(size_t)k] : std::complex<float>(0.0f, 0.0f);
            }
            fft(tmp, true);
            float* dst = out.data.data() + (size_t)l * (kTableSize + 1);
            for (int i = 0; i < kTableSize; ++i) dst[i] = tmp[(size_t)i].real();
            dst[kTableSize] = dst[0];
            if (l == 0) for (int i = 0; i < kTableSize; ++i) norm = std::fmax(norm, std::fabs(dst[i]));
        }
        // normalise every level with the full-band peak so loudness is consistent across the keyboard
        const float g = norm > 1.0e-6f ? 0.9f / norm : 1.0f;
        for (float& v : out.data) v *= g;
    }

    static float additive(float ph, const float* amps, int n)
    {
        float s = 0.0f;
        for (int h = 1; h <= n; ++h) if (amps[h - 1] != 0.0f) s += amps[h - 1] * std::sin(2.0f * kPiF * (float)h * ph);
        return s;
    }

    // formant wave: harmonics weighted by resonant peaks (Hz relative to a 220 Hz fundamental)
    static void formant(std::vector<float>& c, float f1, float f2, float f3)
    {
        float amps[64];
        for (int h = 1; h <= 64; ++h)
        {
            const float f = 220.0f * (float)h;
            auto peak = [&](float fc, float bw, float g) { const float d = (f - fc) / bw; return g / (1.0f + d * d); };
            amps[h - 1] = (peak(f1, 90.0f, 1.0f) + peak(f2, 120.0f, 0.6f) + peak(f3, 160.0f, 0.3f)) / std::sqrt((float)h);
        }
        for (int i = 0; i < kTableSize; ++i) c[(size_t)i] = additive((float)i / kTableSize, amps, 64);
    }

    static void fm(std::vector<float>& c, float ratio, float index, float fb = 0.0f)
    {
        float prev = 0.0f;
        for (int i = 0; i < kTableSize; ++i)
        {
            const float ph = (float)i / kTableSize;
            const float mod = std::sin(2.0f * kPiF * ratio * ph + fb * prev);
            prev = mod;
            c[(size_t)i] = std::sin(2.0f * kPiF * ph + index * mod);
        }
    }

    static void digital(std::vector<float>& c, int peakH)
    {
        float amps[64];
        for (int h = 1; h <= 64; ++h)
        {
            const float d = (float)(h - peakH) / 1.5f;
            amps[h - 1] = 0.25f / (float)h + 1.0f / (1.0f + d * d);
        }
        for (int i = 0; i < kTableSize; ++i) c[(size_t)i] = additive((float)i / kTableSize, amps, 64);
    }

    static void design(int w, std::vector<float>& c)
    {
        const int N = kTableSize;
        auto ph = [](int i) { return (float)i / (float)N; };
        uint32_t rng = 0x1234567u;
        switch (w)
        {
        case 0: for (int i = 0; i < N; ++i) c[i] = 2.0f * ph(i) - 1.0f; break;                             // Saw
        case 1: for (int i = 0; i < N; ++i) c[i] = ph(i) < 0.5f ? 1.0f : -1.0f; break;                     // Square
        case 2: for (int i = 0; i < N; ++i) c[i] = ph(i) < 0.25f ? 1.0f : -1.0f; break;
        case 3: for (int i = 0; i < N; ++i) c[i] = ph(i) < 0.125f ? 1.0f : -1.0f; break;
        case 4: for (int i = 0; i < N; ++i) { const float p = ph(i); c[i] = p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p; } break;
        case 5: for (int i = 0; i < N; ++i) c[i] = std::sin(2.0f * kPiF * ph(i)); break;
        case 6: for (int i = 0; i < N; ++i) c[i] = std::sin(2.0f * kPiF * ph(i)) + 0.5f * std::sin(4.0f * kPiF * ph(i)); break;
        case 7: { const float a[16] = { 1, .8f, .6f, .7f, 0, .4f, 0, .5f, 0, 0, 0, .3f, 0, 0, 0, .25f }; for (int i = 0; i < N; ++i) c[i] = additive(ph(i), a, 16); } break;
        case 8: for (int i = 0; i < N; ++i) { const float p = ph(i); c[i] = (2.0f * p - 1.0f) + 0.6f * (2.0f * std::fmod(2.0f * p, 1.0f) - 1.0f); } break;
        case 9: { float a[32]; for (int h = 1; h <= 32; ++h) a[h - 1] = (h % 2) ? 1.0f / std::sqrt((float)h) : 0.08f / h; for (int i = 0; i < N; ++i) c[i] = additive(ph(i), a, 32); } break;
        case 10: formant(c, 800, 1150, 2900); break;    // ah
        case 11: formant(c, 530, 1840, 2480); break;    // eh
        case 12: formant(c, 300, 2300, 3000); break;    // ee
        case 13: formant(c, 500, 900, 2400); break;     // oh
        case 14: formant(c, 320, 800, 2200); break;     // oo
        case 15: { std::vector<float> a(N), b(N); formant(a, 650, 1100, 2700); formant(b, 400, 1900, 2600); for (int i = 0; i < N; ++i) c[i] = a[i] + 0.7f * b[i]; } break;
        case 16: fm(c, 3.0f, 2.5f); break;
        case 17: fm(c, 1.0f, 1.2f, 0.4f); break;
        case 18: fm(c, 1.0f, 3.0f); break;
        case 19: fm(c, 5.0f, 1.5f); break;
        case 20: fm(c, 7.0f, 3.5f, 0.8f); break;
        case 21: fm(c, 2.0f, 4.0f); break;
        case 22: fm(c, 1.0f, 2.2f, 1.2f); break;
        case 23: fm(c, 4.0f, 1.0f); break;
        case 24: digital(c, 4); break;  case 25: digital(c, 6); break;  case 26: digital(c, 8); break;
        case 27: digital(c, 12); break; case 28: digital(c, 16); break; case 29: digital(c, 24); break;
        case 30: digital(c, 32); break;
        case 31: for (int i = 0; i < N; ++i) { const float p = ph(i); c[i] = std::floor((2.0f * p - 1.0f) * 3.0f) / 3.0f + 0.3f * std::sin(2.0f * kPiF * 13.0f * p); } break;
        case 32: case 33: case 34:
        {
            const float g = 1.5f + 1.5f * (float)(w - 32);
            for (int i = 0; i < N; ++i) { float x = g * std::sin(2.0f * kPiF * ph(i)); for (int k = 0; k < 4; ++k) { if (x > 1.0f) x = 2.0f - x; if (x < -1.0f) x = -2.0f - x; } c[i] = x; }
        } break;
        case 35: for (int i = 0; i < N; ++i) { const float p = ph(i); const float t = p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p; c[i] = std::floor(t * 7.5f + 0.5f) / 7.5f; } break;
        case 36: for (int i = 0; i < N; ++i) c[i] = std::floor((2.0f * ph(i) - 1.0f) * 8.0f) / 8.0f; break;
        case 37: case 38: case 39:
        {
            const float r = (w == 37) ? 2.0f : (w == 38 ? 3.0f : 5.0f);
            for (int i = 0; i < N; ++i) c[i] = 2.0f * std::fmod(ph(i) * r, 1.0f) - 1.0f;   // hard-sync saw (integer ratio)
            for (int i = 0; i < N; ++i) c[i] *= 1.0f - 0.6f * ph(i);
        } break;
        case 40: { float a[24] = {}; a[0] = 1; a[1] = .6f; a[3] = .4f; a[7] = .3f; a[11] = .2f; a[15] = .15f; a[23] = .1f; for (int i = 0; i < N; ++i) c[i] = additive(ph(i), a, 24); } break;
        case 41: { float a[48]; for (int h = 1; h <= 48; ++h) a[h - 1] = 1.0f / (float)h * std::exp(-(float)h / 20.0f); for (int i = 0; i < N; ++i) c[i] = additive(ph(i), a, 48); } break;
        case 42: { const float a[6] = { 1, .25f, .12f, .05f, .03f, .02f }; for (int i = 0; i < N; ++i) c[i] = additive(ph(i), a, 6); } break;
        case 43: { float a[16]; for (int h = 1; h <= 16; ++h) a[h - 1] = 1.0f / ((float)h * h * 0.5f + 0.5f); for (int i = 0; i < N; ++i) c[i] = additive(ph(i), a, 16); } break;
        case 44: { float a[48] = {}; for (int h = 12; h <= 48; h += 3) a[h - 1] = 0.6f / std::sqrt((float)h); a[0] = 0.5f; for (int i = 0; i < N; ++i) c[i] = additive(ph(i), a, 48); } break;
        case 45: { float a[12] = {}; a[0] = 1; a[3] = .35f; a[6] = .12f; for (int i = 0; i < N; ++i) c[i] = additive(ph(i), a, 12); } break;
        case 46: { float a[12] = {}; a[0] = 1; a[3] = .5f; a[9] = .25f; for (int i = 0; i < N; ++i) c[i] = additive(ph(i), a, 12); } break;
        default: for (int i = 0; i < N; ++i) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; c[i] = (float)(rng >> 8) / 8388608.0f - 1.0f; } break;
        }
    }
};

} // namespace wl
