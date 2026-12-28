// Writes the 48 built-in single-cycle waves (mip level 1) as raw float32, for the skin's scope pictures.
#include "../Wave Lanes/src/Waves.h"
#include <cstdio>
int main(int argc, char** argv)
{
    wl::WaveLibrary lib; lib.build();
    FILE* f = std::fopen(argc > 1 ? argv[1] : "waves.f32", "wb");
    for (int w = 0; w < wl::kNumWaves; ++w) std::fwrite(lib.table(w).level(1), sizeof(float), wl::kTableSize, f);
    std::fclose(f);
    return 0;
}
