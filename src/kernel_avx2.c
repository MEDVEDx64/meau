/* kernel_avx2.c -- AVX2 fast path (runtime dispatched). */
#include "common.h"

#include <string.h>

#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
#if defined(__GNUC__)
#pragma GCC push_options
#pragma GCC target("avx2")
#endif
#include <immintrin.h>

static inline __m256i meau_lb32_v(__m256i x)
{
    x = _mm256_xor_si256(x, _mm256_srli_epi32(x, 16));
    x = _mm256_mullo_epi32(x, _mm256_set1_epi32((int)0x7FEB352Du));
    x = _mm256_xor_si256(x, _mm256_srli_epi32(x, 15));
    x = _mm256_mullo_epi32(x, _mm256_set1_epi32((int)0x846CA68Bu));
    x = _mm256_xor_si256(x, _mm256_srli_epi32(x, 16));
    return x;
}

#define VEC_W 4
#define KNAME(n) meau_kern_avx2_##n

#include "kernels.inc"

const meau_kern meau_kern_avx2 = {
    KNAME(synth),
    KNAME(dequant),
    KNAME(noise)
};

#if defined(__GNUC__)
#pragma GCC pop_options
#endif
#endif
