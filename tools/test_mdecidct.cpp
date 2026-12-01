// Equivalence test for src/radmovie/mdecidct.h: the sparse IDCT must match the
// jpsxdec reference bit for bit. Host only, no game data needed.
//   c++ -O2 -std=c++17 -I src tools/test_mdecidct.cpp -o /tmp/test_mdecidct && /tmp/test_mdecidct
#include "radmovie/mdecidct.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>

int main() {
    std::mt19937_64 rng(12345);
    long long blocks = 0, mismatches = 0;
    // Coefficient magnitudes: dequantised MDEC values are 10-bit codes times
    // quant table (up to 83) times quant scale (up to 63) / 8, so up to ~670k;
    // test well past that, plus the sparse shapes real frames have.
    const int ranges[] = { 1, 16, 256, 2048, 1 << 16, 1 << 20, 1 << 24 };
    for (int r : ranges) {
        std::uniform_int_distribution<int> val(-r, r);
        for (int density = 0; density <= 64; density += (density < 8 ? 1 : 8)) {
            std::uniform_int_distribution<int> pos(0, 63);
            for (int n = 0; n < 4000; n++) {
                int32_t block[64] = {};
                for (int k = 0; k < density; k++) block[pos(rng)] = val(rng);
                int32_t a[64], b[64];
                mdec::IdctReference(block, a);
                mdec::IdctSparse(block, b);
                ++blocks;
                if (std::memcmp(a, b, sizeof(a)) != 0) {
                    if (mismatches < 5) std::printf("MISMATCH range %d density %d\n", r, density);
                    ++mismatches;
                }
            }
        }
    }
    // Speed on a typical sparse block (DC + 5 low-frequency AC).
    int32_t block[64] = {};
    block[0] = 900; block[1] = -40; block[8] = 33; block[9] = 7; block[2] = -12; block[16] = 5;
    int32_t out[64];
    volatile int32_t sink = 0;
    auto t0 = std::chrono::steady_clock::now();
    for (int n = 0; n < 200000; n++) { block[0] = 900 + (n & 7); mdec::IdctReference(block, out); sink += out[n & 63]; }
    auto t1 = std::chrono::steady_clock::now();
    for (int n = 0; n < 200000; n++) { block[0] = 900 + (n & 7); mdec::IdctSparse(block, out); sink += out[n & 63]; }
    auto t2 = std::chrono::steady_clock::now();
    const double ref = std::chrono::duration<double, std::micro>(t1 - t0).count() / 200000;
    const double sp = std::chrono::duration<double, std::micro>(t2 - t1).count() / 200000;
    std::printf("%lld blocks compared, %lld mismatches | typical block: reference %.3f us, sparse %.3f us (%.1fx) on this PC\n",
                blocks, mismatches, ref, sp, ref / sp);
    return mismatches ? 1 : 0;
}
