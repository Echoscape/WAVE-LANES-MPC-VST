// Plays every program (and, with SEQS=1, every wave sequence) of every Wavestation file found in
// Build: g++ -std=c++17 -O2 -I<sdk>/framework -I../src patch_test.cpp -o patch_test ; put banks in Content/SysEx next to the binary.
// <exe dir>/Content/SysEx: a held C-major chord for 3 s at 120 BPM. Reports NaN, silence, peaks, CPU.
#include "WaveLanes.cpp"
#include <chrono>

static void setP(WaveLanes& p, int i, float plain) { p.set(i, plain); p.parameterChanged(i, plain); }

int main()
{
    WaveLanes p;
    p.prepare(44100.0, 256);
    const int nFiles = p.numFilesForTest();
    const bool seqs = std::getenv("SEQS") != nullptr;
    int played = 0, nan = 0, silent = 0, loud = 0; double rmsSum = 0;
    double audio = 0, cpu = 0, peakMax = 0;
    std::vector<float> l(256), r(256);
    for (int f = 1; f <= nFiles; ++f)
    {
        setP(p, extraP(xBank), (float)f);
        const int count = seqs ? p.seqCountForTest() : p.patchCountForTest();
        for (int k = 1; k <= count; ++k)
        {
            setP(p, extraP(xPatch), seqs ? 0.0f : (float)k);
            setP(p, gSyxSeq, seqs ? (float)k : 0.0f);
            p.reset();
            double peak = 0, rms = 0; bool bad = false; int n = 0;
            const auto t0 = std::chrono::steady_clock::now();
            for (int b = 0; b < (int)(44100 * 3 / 256); ++b)
            {
                mpc::MidiEvent ev[3]; int ne = 0;
                if (b == 0) for (int note : { 60, 64, 67 }) { ev[ne].data[0] = 0x90; ev[ne].data[1] = (uint8_t)note; ev[ne].data[2] = 100; ev[ne].sampleOffset = 0; ++ne; }
                float* outs[2] = { l.data(), r.data() };
                mpc::ProcessContext c; c.outputs = outs; c.numOutputs = 2; c.numFrames = 256; c.midi = ev; c.numMidiEvents = ne; c.sampleRate = 44100;
                c.transport.valid = c.transport.playing = c.transport.tempoValid = c.transport.ppqValid = true; c.transport.bpm = 120; c.transport.ppqPos = b * 256 / 44100.0 * 2.0;
                p.process(c);
                for (int i = 0; i < 256; ++i) { if (!std::isfinite(l[i]) || !std::isfinite(r[i])) bad = true; peak = std::max(peak, (double)std::fabs(l[i])); rms += l[i] * l[i]; ++n; }
            }
            cpu += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); audio += 3.0;
            rms = std::sqrt(rms / n); rmsSum += rms; ++played; peakMax = std::max(peakMax, peak);
            if (bad) ++nan;
            if (rms < 0.002) { ++silent; if (std::getenv("VERBOSE")) std::printf("quiet: file %d #%d %s\\n", f, k, p.infoForTest().c_str()); }
            if (peak > 0.99) ++loud;
            // release the chord
            mpc::MidiEvent off[3]; int no = 0;
            for (int note : { 60, 64, 67 }) { off[no].data[0] = 0x80; off[no].data[1] = (uint8_t)note; off[no].data[2] = 0; off[no].sampleOffset = 0; ++no; }
            float* outs[2] = { l.data(), r.data() };
            mpc::ProcessContext c; c.outputs = outs; c.numOutputs = 2; c.numFrames = 256; c.midi = off; c.numMidiEvents = no; c.sampleRate = 44100;
            p.process(c);
        }
    }
    std::printf("mean RMS %.3f (%.1f dB)\n", rmsSum / std::max(1, played), 20 * std::log10(rmsSum / std::max(1, played) + 1e-9));
    std::printf("%d files, %d %s played | NaN %d | near-silent %d | peak>0.99 %d | max peak %.2f | %.0fx realtime\n",
                nFiles, played, seqs ? "sequences" : "programs", nan, silent, loud, peakMax, audio / std::max(1e-9, cpu));
    return nan ? 1 : 0;
}
