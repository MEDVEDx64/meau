/* kernel_avx512.c -- AVX-512 fast path (runtime dispatched). */
#include "common.h"

#include <string.h>

#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
#if defined(__GNUC__)
#pragma GCC push_options
#pragma GCC target("avx512f,avx512dq,avx512bw,avx512vl")
#endif
#include <immintrin.h>

static inline __m512i meau_lb32_v(__m512i x)
{
    x = _mm512_xor_si512(x, _mm512_srli_epi32(x, 16));
    x = _mm512_mullo_epi32(x, _mm512_set1_epi32((int)0x7FEB352Du));
    x = _mm512_xor_si512(x, _mm512_srli_epi32(x, 15));
    x = _mm512_mullo_epi32(x, _mm512_set1_epi32((int)0x846CA68Bu));
    x = _mm512_xor_si512(x, _mm512_srli_epi32(x, 16));
    return x;
}

#define VEC_W 8
#define KNAME(n) meau_kern_avx512_##n

#include "kernels.inc"

const meau_kern meau_kern_avx512 = {
    KNAME(synth),
    KNAME(dequant),
    KNAME(noise)
};

#if defined(__GNUC__)
#pragma GCC pop_options
#endif
#endif
