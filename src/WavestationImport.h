// WavestationImport.h - reads Korg Wavestation SysEx (.syx) and Korg Legacy Collection
// Wavestation RAM banks (.wsram, also found inside .fxb banks) for Wave Lanes.
//
// Formats (verified against 389 real files):
//   SysEx: F0 42 3n 28 <func> <bank> [number] <data as nibble pairs, LOW nibble first> <checksum> F7
//          checksum = sum of the nibble bytes & 0x7F
//          func 0x4C program bank   = 35 programs x 426 bytes
//          func 0x4D performance bank = 50 performances x 181 bytes
//          func 0x54 wave seq bank  = 32 headers x 16 + 501 steps x 16 + 32 names x 8 (8784 bytes)
//          func 0x40 single program (426), 0x49 single performance (181): one extra number byte
//          func 0x50 all data: RAM1/RAM2 performance, program and wave sequence banks (split by size)
//   .wsram: "WSra" + 12 byte header, 50 performances x 181, 35 programs x 426,
//           32 wave seq headers x 16, 32 x 256 steps x 16 (one region per sequence, local links),
//           32 names x 8 (+4 trailing bytes) = 155820 bytes
//   All multi-byte fields are big-endian.
//
// Record layouts (Korg Wavestation Reference Guide, section 5, and byte statistics):
//   program: name[16], mix envelope (rates 16..19, X levels 66..70, Y levels 71..75, repeats 76, loop 77),
//            Number_Of_Waves @86 (0 single, 1 double, 2 quad), Hard_Sync @87, Bank_Exp @88,
//            4 oscillator blocks of 84 bytes @90. Slots in memory order: A, C, B, D
//            (a double program uses slots 0 and 2).
//   oscillator: coarse @0 (signed semis), fine @1 (signed cents), bank @2 (0 RAM1, 1 RAM2, 2 ROM, 3 CARD),
//            number @3..4 (0..31 = wave sequence of that bank, 32+ = ROM wave number + 32),
//            filter EG rates @24..27 levels @28..32, amp EG rates @34..37 levels @38..41, cutoff @73.
//   wave seq header: link @0, slink @2, loop start @4, loop end @5, loop count @6 (bits 0-6, 127 = inf,
//            bit 7 = back/forth), start step @7, mod src @8, mod amt @9, total time @14.
//   wave step: next @0, prev @2, loop link @4, wave @6 (low 10 bits), coarse @8 (48..96 => coarse-72 and
//            wave+365), fine @9, xfade @10, duration @12, level @14 (0..99), mod index @15.
//
// Not realtime: allocates. Call from the parameter thread or a loader, never from process().
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace ws
{
struct Step
{
    int wave = 0;          // ROM wave number (0..~483, expanded PCM already added)
    int coarse = 0;        // semitones
    int fine = 0;          // cents
    int xfade = 0;         // crossfade time (Wavestation units, ~same scale as duration)
    int duration = 24;     // Wavestation ticks; 24 ticks = one quarter note when tempo-synced
    int level = 99;        // 0..99
};

struct WaveSeq
{
    std::string name;
    std::vector<Step> steps;
    int loopStart = 0, loopEnd = 0;   // step indices
    int loopCount = 127;              // 0 off, 1..126 repeats, 127 infinite
    bool backForth = false;
    int startStep = 0;
    int totalTime = 0;
};

struct Envelope { int rate[4] {}; int level[5] {}; };

struct Osc
{
    int bank = 2;          // 0 RAM1, 1 RAM2, 2 ROM, 3 CARD (+ expansion banks via Bank_Exp)
    int number = 32;       // raw Wave_Num
    bool isWaveSeq() const { return number < 32; }
    int seqIndex() const { return number; }          // when isWaveSeq()
    int romWave() const { return number - 32; }      // when ! isWaveSeq()
    int coarse = 0, fine = 0;
    int cutoff = 99, exciter = 0;
    Envelope ampEnv, filterEnv;
};

struct Program
{
    std::string name;
    int numWaves = 1;      // 1, 2 or 4
    bool hardSync = false;
    Osc osc[4];            // A, B, C, D (already reordered from memory order A, C, B, D)
    int mixX[5] {}, mixY[5] {}, mixRate[4] {}, mixRepeats = 0, mixLoop = 0;
};

struct Part { int bank = 0, program = 0, level = 99, loKey = 0, hiKey = 127, transpose = 0, detune = 0; };
struct Performance { std::string name; std::vector<Part> parts; };

// One bank's worth of data (a .wsram, or the dumps found in a .syx). A .syx may hold several.
struct Bank
{
    std::string name;
    std::vector<Program> programs;
    std::vector<Performance> performances;
    std::vector<WaveSeq> waveSeqs;   // 32 when present
};

struct ImportResult
{
    std::vector<Bank> banks;
    std::vector<std::string> warnings;
    bool ok() const { for (auto& b : banks) if (! b.programs.empty() || ! b.waveSeqs.empty() || ! b.performances.empty()) return true; return false; }
};

namespace detail
{
inline int be16 (const uint8_t* p) { return (p[0] << 8) | p[1]; }
inline int s8 (uint8_t b) { return (int8_t) b; }

inline std::string cleanName (const uint8_t* p, size_t n)
{
    std::string s;
    for (size_t i = 0; i < n && p[i]; ++i) s += (p[i] >= 0x20 && p[i] < 0x7f) ? (char) p[i] : ' ';
    while (! s.empty() && s.back() == ' ') s.pop_back();
    size_t a = 0; while (a < s.size() && s[a] == ' ') ++a;
    return s.substr (a);
}

inline Envelope env (const uint8_t* o, int rateAt, int levelAt, int levels)
{
    Envelope e;
    for (int i = 0; i < 4; ++i) e.rate[i] = std::min<int> (99, o[rateAt + i]);
    for (int i = 0; i < levels; ++i) e.level[i] = std::min<int> (99, o[levelAt + i]);
    return e;
}

inline Program program (const uint8_t* d)
{
    Program p;
    p.name = cleanName (d, 16);
    for (int i = 0; i < 4; ++i) p.mixRate[i] = d[16 + i];
    for (int i = 0; i < 5; ++i) { p.mixX[i] = d[66 + i]; p.mixY[i] = d[71 + i]; }
    p.mixRepeats = d[76]; p.mixLoop = d[77];
    p.numWaves = d[86] == 0 ? 1 : d[86] == 1 ? 2 : 4;
    p.hardSync = d[87] != 0;
    static const int memToOsc[4] = { 0, 2, 1, 3 };          // memory order A, C, B, D
    for (int slot = 0; slot < 4; ++slot)
    {
        const uint8_t* o = d + 90 + slot * 84;
        Osc& w = p.osc[memToOsc[slot]];
        w.coarse = s8 (o[0]); w.fine = s8 (o[1]);
        w.bank = o[2] & 3;
        w.number = be16 (o + 3) & 0x3FF;
        w.filterEnv = env (o, 24, 28, 5);
        w.ampEnv = env (o, 34, 38, 4);
        w.cutoff = std::min<int> (99, o[73]);
        w.exciter = std::min<int> (99, o[75]);
    }
    return p;
}

inline Performance performance (const uint8_t* d)
{
    Performance pf;
    pf.name = cleanName (d, 16);
    for (int i = 0; i < 8; ++i)
    {
        const uint8_t* q = d + 16 + 21 + i * 18;
        Part pt; pt.bank = q[0] & 3; pt.program = q[1]; pt.level = q[2];
        pt.loKey = q[5]; pt.hiKey = q[6]; pt.transpose = s8 (q[9]); pt.detune = s8 (q[10]);
        if (pt.program >= 0 && pt.program < 35 && pt.level > 0) pf.parts.push_back (pt);
    }
    return pf;
}

// headers @0 (32 x 16), steps @512 (numSteps x 16), names after the steps (32 x 8).
// SysEx banks share one 501-step pool; .wsram banks give each sequence its own 256-step region
// (regionSize = 256) with links counted inside the region.
inline std::vector<WaveSeq> waveSeqs (const uint8_t* d, size_t size, int numSteps, std::vector<std::string>& warn, int regionSize = 0)
{
    std::vector<WaveSeq> out;
    const size_t namesAt = 512 + (size_t) numSteps * 16;
    if (size < namesAt + 256) { warn.push_back ("wave sequence block too short"); return out; }
    for (int s = 0; s < 32; ++s)
    {
        const uint8_t* h = d + s * 16;
        WaveSeq w;
        w.name = cleanName (d + namesAt + s * 8, 8);
        if (w.name.empty()) w.name = "Seq " + std::to_string (s + 1);
        w.loopStart = h[4]; w.loopEnd = h[5];
        w.loopCount = h[6] & 0x7f; w.backForth = (h[6] & 0x80) != 0;
        w.startStep = h[7]; w.totalTime = be16 (h + 14);
        int link = be16 (h);
        const int poolBase = regionSize > 0 ? s * regionSize : 0;
        const int poolSize = regionSize > 0 ? regionSize : numSteps;
        std::vector<bool> seen ((size_t) poolSize, false);
        while (link > 0 && link < poolSize && poolBase + link < numSteps && ! seen[(size_t) link] && w.steps.size() < 255)
        {
            seen[(size_t) link] = true;
            const uint8_t* st = d + 512 + (size_t) (poolBase + link) * 16;
            Step x;
            x.wave = be16 (st + 6) & 0x3FF;
            int coarse = s8 (st[8]);
            if (coarse >= 48 && coarse <= 96) { coarse -= 72; x.wave += 365; }
            x.coarse = std::max (-24, std::min (24, coarse));
            x.fine = s8 (st[9]);
            x.xfade = be16 (st + 10);
            x.duration = std::max (1, be16 (st + 12));
            x.level = std::min<int> (99, st[14]);
            w.steps.push_back (x);
            link = be16 (st);                 // next step; 0 ends the chain
        }
        if (w.steps.empty()) { Step x; w.steps.push_back (x); }
        w.loopEnd = std::min<int> (w.loopEnd, (int) w.steps.size() - 1);
        w.loopStart = std::min (w.loopStart, w.loopEnd);
        out.push_back (std::move (w));
    }
    return out;
}

inline std::vector<uint8_t> denibble (const uint8_t* p, size_t n)
{
    std::vector<uint8_t> out; out.reserve (n / 2);
    for (size_t i = 0; i + 1 < n; i += 2) out.push_back ((uint8_t) ((p[i] & 0x0f) | ((p[i + 1] & 0x0f) << 4)));
    return out;
}
} // namespace detail

constexpr size_t kProgramSize = 426, kPerfSize = 181, kSeqBankSize = 8784, kWsramSize = 155820;

inline void parseWsram (const uint8_t* d, size_t size, ImportResult& r, const std::string& name)
{
    // header 16, performances 50 x 181, programs 35 x 426, then the wave sequence block
    const size_t perfAt = 16, progAt = perfAt + 50 * kPerfSize, seqAt = progAt + 35 * kProgramSize;
    if (size < seqAt + 512 + 256) { r.warnings.push_back (name + ": .wsram too short (" + std::to_string (size) + " bytes)"); return; }
    const int steps = (int) std::min<size_t> (8192, (size - seqAt - 512 - 256) / 16);
    Bank b; b.name = name;
    for (int i = 0; i < 50; ++i) b.performances.push_back (detail::performance (d + perfAt + i * kPerfSize));
    for (int i = 0; i < 35; ++i) b.programs.push_back (detail::program (d + progAt + i * kProgramSize));
    b.waveSeqs = detail::waveSeqs (d + seqAt, size - seqAt, steps, r.warnings, steps >= 32 * 256 ? 256 : 0);
    r.banks.push_back (std::move (b));
}

inline void parseSysex (const uint8_t* d, size_t size, ImportResult& r, const std::string& name)
{
    // a .syx may contain any mix of bank dumps; group consecutive program/perf/seq banks into Banks
    Bank cur; cur.name = name;
    int bankCount = 0;
    auto flush = [&] { if (! cur.programs.empty() || ! cur.waveSeqs.empty() || ! cur.performances.empty()) { r.banks.push_back (cur); ++bankCount; }
                       cur = Bank(); cur.name = name + " " + std::to_string (bankCount + 1); };
    size_t i = 0;
    while (i < size)
    {
        if (d[i] != 0xF0) { ++i; continue; }
        size_t j = i + 1; while (j < size && d[j] != 0xF7) ++j;
        if (j >= size) { r.warnings.push_back (name + ": unterminated SysEx message"); break; }
        const uint8_t* m = d + i; const size_t len = j - i + 1;
        i = j + 1;
        if (len < 8 || m[1] != 0x42 || (m[2] & 0xF0) != 0x30 || m[3] != 0x28) continue;    // not Korg Wavestation
        const int func = m[4];
        const size_t dataAt = (func == 0x40 || func == 0x49) ? 7 : 6;
        if (len < dataAt + 2) continue;
        uint32_t sum = 0; for (size_t k = dataAt; k < len - 2; ++k) sum += m[k];
        if ((sum & 0x7f) != m[len - 2]) r.warnings.push_back (name + ": checksum mismatch in message 0x" + std::to_string (func) + " (data used anyway)");
        const auto data = detail::denibble (m + dataAt, len - 2 - dataAt);
        auto addPrograms = [&] (const uint8_t* p, size_t n) { if (! cur.programs.empty()) flush(); for (size_t k = 0; k + kProgramSize <= n; k += kProgramSize) cur.programs.push_back (detail::program (p + k)); };
        auto addPerfs = [&] (const uint8_t* p, size_t n) { if (! cur.performances.empty()) flush(); for (size_t k = 0; k + kPerfSize <= n; k += kPerfSize) cur.performances.push_back (detail::performance (p + k)); };
        auto addSeqs = [&] (const uint8_t* p, size_t n) { if (! cur.waveSeqs.empty()) flush(); cur.waveSeqs = detail::waveSeqs (p, n, 501, r.warnings); };
        switch (func)
        {
            case 0x4C: addPrograms (data.data(), data.size()); break;
            case 0x4D: addPerfs (data.data(), data.size()); break;
            case 0x54: addSeqs (data.data(), data.size()); break;
            case 0x40: if (data.size() >= kProgramSize) cur.programs.push_back (detail::program (data.data())); break;
            case 0x49: if (data.size() >= kPerfSize) cur.performances.push_back (detail::performance (data.data())); break;
            case 0x50:
            {
                // All Data: RAM1 + RAM2 performance banks, program banks and wave sequence banks.
                // Find them by size: 2 x 9050, 2 x 14910, 2 x 8784 (the system block, if any, is skipped).
                const size_t need = 2 * 50 * kPerfSize + 2 * 35 * kProgramSize + 2 * kSeqBankSize;
                if (data.size() < need) { r.warnings.push_back (name + ": All Data dump smaller than expected, skipped"); break; }
                const size_t base = data.size() - need;      // anything before is system data
                const uint8_t* p = data.data() + base;
                for (int b = 0; b < 2; ++b)
                {
                    flush();
                    for (int k = 0; k < 50; ++k) cur.performances.push_back (detail::performance (p + (size_t) b * 50 * kPerfSize + (size_t) k * kPerfSize));
                    const uint8_t* pr = p + 2 * 50 * kPerfSize + (size_t) b * 35 * kProgramSize;
                    for (int k = 0; k < 35; ++k) cur.programs.push_back (detail::program (pr + (size_t) k * kProgramSize));
                    cur.waveSeqs = detail::waveSeqs (p + 2 * 50 * kPerfSize + 2 * 35 * kProgramSize + (size_t) b * kSeqBankSize, kSeqBankSize, 501, r.warnings);
                }
                r.warnings.push_back (name + ": All Data dump read by size (RAM1 + RAM2); please report if a bank looks wrong");
                break;
            }
            default: break;                  // system setup, multisets, requests: not needed
        }
    }
    flush();
}

// Korg Legacy Collection Wavestation VST bank (.fxb, chunk id "KLWV"): a 16-byte header at 160, then
// 3 performance banks, 3 program banks and 3 wave sequence blocks (each laid out like a .wsram).
inline bool parseLegacyFxb (const uint8_t* d, size_t size, ImportResult& r, const std::string& name)
{
    if (size < 200 || std::memcmp (d, "CcnK", 4) != 0 || std::memcmp (d + 8, "FBCh", 4) != 0 || std::memcmp (d + 16, "KLWV", 4) != 0) return false;
    const size_t base = 176, seqBlock = 512 + 32 * 256 * 16 + 256;
    const size_t need = base + 3 * 50 * kPerfSize + 3 * 35 * kProgramSize + 3 * seqBlock;
    if (size < need) { r.warnings.push_back (name + ": Wavestation VST bank smaller than expected"); return false; }
    static const char* ram[3] = { "RAM1", "RAM2", "RAM3" };
    for (int b = 0; b < 3; ++b)
    {
        Bank bank; bank.name = name + " " + ram[b];
        for (int i = 0; i < 50; ++i) bank.performances.push_back (detail::performance (d + base + (size_t) b * 50 * kPerfSize + (size_t) i * kPerfSize));
        const uint8_t* pr = d + base + 3 * 50 * kPerfSize + (size_t) b * 35 * kProgramSize;
        for (int i = 0; i < 35; ++i) bank.programs.push_back (detail::program (pr + (size_t) i * kProgramSize));
        const uint8_t* sq = d + base + 3 * 50 * kPerfSize + 3 * 35 * kProgramSize + (size_t) b * seqBlock;
        bank.waveSeqs = detail::waveSeqs (sq, seqBlock, 32 * 256, r.warnings, 256);
        r.banks.push_back (std::move (bank));
    }
    return true;
}

// Any of: .syx (one or many dumps), .wsram, a Wavestation VST .fxb bank, or a file with a WSra chunk inside.
inline ImportResult importBytes (const std::vector<uint8_t>& bytes, const std::string& name)
{
    ImportResult r;
    if (bytes.size() >= 4 && std::memcmp (bytes.data(), "WSra", 4) == 0) { parseWsram (bytes.data(), bytes.size(), r, name); return r; }
    if (parseLegacyFxb (bytes.data(), bytes.size(), r, name) && r.ok()) return r;
    bool sysex = false;
    for (size_t i = 0; i + 4 < bytes.size() && ! sysex; ++i) if (bytes[i] == 0xF0 && bytes[i + 1] == 0x42 && bytes[i + 3] == 0x28) sysex = true;
    if (sysex) { parseSysex (bytes.data(), bytes.size(), r, name); if (r.ok()) return r; }
    for (size_t i = 0; i + 4 < bytes.size(); ++i)                    // embedded WSra chunk (VST .fxb banks)
        if (std::memcmp (bytes.data() + i, "WSra", 4) == 0) { parseWsram (bytes.data() + i, bytes.size() - i, r, name); if (r.ok()) return r; }
    if (! r.ok()) r.warnings.push_back (name + ": no Wavestation data found");
    return r;
}

inline ImportResult importFile (const std::string& path)
{
    std::vector<uint8_t> bytes;
    if (std::FILE* f = std::fopen (path.c_str(), "rb"))
    {
        uint8_t buf[16384]; size_t n;
        while ((n = std::fread (buf, 1, sizeof (buf), f)) > 0 && bytes.size() < (8u << 20)) bytes.insert (bytes.end(), buf, buf + n);
        std::fclose (f);
    }
    std::string name = path.substr (path.find_last_of ('/') + 1);
    const size_t dot = name.find_last_of ('.'); if (dot != std::string::npos) name = name.substr (0, dot);
    if (bytes.empty()) { ImportResult r; r.warnings.push_back (name + ": could not read file"); return r; }
    return importBytes (bytes, name);
}

// Wave sequence a program oscillator plays, if it refers to one inside the same bank (RAM/CARD refs).
inline const WaveSeq* seqFor (const Bank& bank, const Osc& o)
{
    if (! o.isWaveSeq() || bank.waveSeqs.empty() || o.bank == 2) return nullptr;     // ROM sequences aren't in the file
    return o.seqIndex() < (int) bank.waveSeqs.size() ? &bank.waveSeqs[(size_t) o.seqIndex()] : nullptr;
}

// Wavestation EG rate (0..99, higher = slower) -> seconds (approximation)
inline float rateToSeconds (int rate) { return 0.004f * std::pow (10.0f, (float) rate / 30.0f); }
} // namespace ws
