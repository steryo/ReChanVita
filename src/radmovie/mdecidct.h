#pragma once
// PSX MDEC inverse DCT, bit-exact with jpsxdec's PsxMdecIDCT_int (full 64-bit
// intermediates, one rounded >>32 at the end).
//
// Why a separate header: movie frames are decoded on the CPU, and the plain
// 8x8x8 form costs 1024 64-bit multiply-adds per block, ~1800 blocks per
// 320x240 frame [CPU-bound]. After quantisation most coefficients are zero, so
// the sparse form below skips the terms whose coefficient is zero. Skipping a
// "+ 0" term leaves every sum identical, so the output is the same bit for bit.
// tools/test_mdecidct.cpp checks that against the reference on random blocks.

#include <cstdint>

namespace mdec {

// Fixed-point IDCT cosine matrix (values * 65536).
// Matches jpsxdec PSX_DEFAULT_COSINE_MATRIX.
static const int32_t kIdctMatrix[8][8] = {
    { 23170,  23170,  23170,  23170,  23170,  23170,  23170,  23170 },
    { 32138,  27245,  18204,   6392,  -6393, -18205, -27246, -32139 },
    { 30273,  12539, -12540, -30274, -30274, -12540,  12539,  30273 },
    { 27245,  -6393, -32139, -18205,  18204,  32138,   6392, -27246 },
    { 23170, -23171, -23171,  23170,  23170, -23171, -23171,  23170 },
    { 18204, -32139,   6392,  27245, -27246,  -6393,  32138, -18205 },
    { 12539, -30274,  30273, -12540, -12540,  30273, -30274,  12539 },
    {  6392, -18205,  27245, -32139,  32138, -27246,  18204,  -6393 }
};

// Reference form, kept for the equivalence test.
inline void IdctReference(const int32_t block[64], int32_t out[64]) {
    int64_t temp[64];
    for (int x = 0; x < 8; x++) {
        for (int y = 0; y < 8; y++) {
            int64_t sum = 0;
            for (int i = 0; i < 8; i++) {
                sum += (int64_t)block[x + i * 8] * kIdctMatrix[i][y];
            }
            temp[x + y * 8] = sum;
        }
    }
    for (int x = 0; x < 8; x++) {
        for (int y = 0; y < 8; y++) {
            int64_t sum = 0;
            for (int i = 0; i < 8; i++) {
                sum += kIdctMatrix[i][x] * temp[i + y * 8];
            }
            out[x + y * 8] = (int32_t)((sum + (1LL << 31)) >> 32);
        }
    }
}

// Sparse form: same sums with the zero terms left out.
inline void IdctSparse(const int32_t block[64], int32_t out[64]) {
    // Pass 1, per block column x: temp[x + y*8] = sum_i block[x + i*8] * M[i][y],
    // over the rows i where that coefficient is non-zero.
    int64_t temp[64];
    int liveCols[8];
    int liveColCount = 0;
    for (int x = 0; x < 8; x++) {
        int rows[8];
        int rowCount = 0;
        for (int i = 0; i < 8; i++) {
            if (block[x + i * 8] != 0) rows[rowCount++] = i;
        }
        if (rowCount == 0) continue;   // temp column x is all zero; pass 2 skips it
        liveCols[liveColCount++] = x;
        for (int y = 0; y < 8; y++) {
            int64_t sum = 0;
            for (int k = 0; k < rowCount; k++) {
                const int i = rows[k];
                sum += (int64_t)block[x + i * 8] * kIdctMatrix[i][y];
            }
            temp[x + y * 8] = sum;
        }
    }

    // Pass 2: out[x + y*8] = round(sum_i M[i][x] * temp[i + y*8]) over the
    // live temp columns i only (the others are zero for every y).
    for (int x = 0; x < 8; x++) {
        for (int y = 0; y < 8; y++) {
            int64_t sum = 0;
            for (int k = 0; k < liveColCount; k++) {
                const int i = liveCols[k];
                sum += kIdctMatrix[i][x] * temp[i + y * 8];
            }
            out[x + y * 8] = (int32_t)((sum + (1LL << 31)) >> 32);
        }
    }
}

} // namespace mdec
