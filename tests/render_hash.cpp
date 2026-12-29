// Fingerprints the sound of every built-in program, to show that a change left existing sounds alone.
// Build it against two versions of WaveLanes.cpp and compare the output (pads and MPE off):
//   g++ -std=c++17 -O2 -pthread -I../../framework -Isrc tests/render_hash.cpp -o build/dev/render_hash
// With a file name it also saves the state of program 4 with two values changed, for the "old project" test.
#include "WaveLanes.cpp"
#include <cstdio>

int main(int argc, char** argv)
{
    WaveLanes p;
    p.internalSetSampleRate(44100.0); p.internalSetBlockSize(256); p.internalResume();
    const int count = p.numPrograms();
    std::vector<float> l(256), r(256);
    for (int k = 0; k < count; ++k)
    {
        p.setProgram(k);
        p.reset();
        uint64_t h = 1469598103934665603ull; double sum = 0;
        for (int b = 0; b < 700; ++b)                              // 4 s: chord, wheel, pressure, release, stolen voices
        {
            std::vector<mpc::MidiEvent> q;
            auto ev = [&](int s, int a, int v) { mpc::MidiEvent e; e.sampleOffset = 7; e.data[0] = (uint8_t)s; e.data[1] = (uint8_t)a; e.data[2] = (uint8_t)v; q.push_back(e); };
            if (b == 0) for (int n : { 48, 60, 64, 67 }) ev(0x90, n, 100);
            if (b == 120) ev(0xB0, 1, 90);
            if (b == 200) ev(0xD0, 80, 0);
            if (b == 300) for (int n : { 48, 60, 64, 67 }) ev(0x80, n, 0);
            if (b == 320) for (int n = 50; n < 62; ++n) ev(0x90, n, 60 + n);
            float* o[2] = { l.data(), r.data() };
            mpc::ProcessContext c; c.outputs = o; c.numOutputs = 2; c.numFrames = 256; c.midi = q.data(); c.numMidiEvents = (int)q.size(); c.sampleRate = 44100;
            c.transport.valid = c.transport.playing = c.transport.tempoValid = c.transport.ppqValid = true; c.transport.bpm = 120; c.transport.ppqPos = b * 256 / 44100.0 * 2.0;
            p.process(c);
            for (int i = 0; i < 256; ++i) for (float x : { l[(size_t)i], r[(size_t)i] }) { uint32_t u; std::memcpy(&u, &x, 4); h = (h ^ u) * 1099511628211ull; sum += x * x; }
        }
        std::printf("%3d %016llx %.3f\n", k, (unsigned long long)h, std::sqrt(sum / (700 * 512)));
    }
    if (argc > 1)
    {
        p.setProgram(4); p.set(gCutoff, 1234.0f); p.set(slotP(2, 0), (float)sKey);
        const auto& s = p.internalSaveState();
        if (FILE* f = std::fopen(argv[1], "wb")) { std::fwrite(s.data(), 1, s.size(), f); std::fclose(f); }
    }
    return 0;
}
