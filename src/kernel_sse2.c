/* kernel_sse2.c -- SSE2 fallback path (baseline x86-64). */
#include "common.h"

#include <string.h>

#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
#if defined(__GNUC__)
#pragma GCC push_options
#pragma GCC target("sse2")
#endif
#include <emmintrin.h>

#define VEC_W 2
#define KNAME(n) meau_kern_sse2_##n

#include "kernels.inc"

const meau_kern meau_kern_sse2 = {
    KNAME(synth),
    KNAME(dequant),
    KNAME(noise)
};

#if defined(__GNUC__)
#pragma GCC pop_options
#endif
#endif
