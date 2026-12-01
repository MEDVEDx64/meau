/* kern_dispatch.c -- runtime kernel selection. */
#include "common.h"

#include <stdlib.h>
#include <string.h>

/* The AVX-512 kernels in kernel_avx512.c are real and verified bit-exact
 * against the scalar/AVX2 paths on AVX-512 hardware. */

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>

static int meau_cpu_os_ymm(void)
{
    int regs[4];
    unsigned long long xcr0;
    __cpuid(regs, 1);
    if (!(regs[2] & (1 << 27)))          /* OSXSAVE */
        return 0;
    xcr0 = _xgetbv(0);
    return (xcr0 & 0x6) == 0x6;          /* XMM + YMM state enabled by OS */
}

static int meau_cpu_supports_avx2(void)
{
    int regs[4];
    __cpuid(regs, 0);
    if (regs[0] < 7)
        return 0;
    if (!meau_cpu_os_ymm())
        return 0;
    __cpuidex(regs, 7, 0);
    return (regs[1] & (1 << 5)) != 0;    /* AVX2 */
}

static int meau_cpu_os_zmm(void)
{
    int regs[4];
    unsigned long long xcr0;
    __cpuid(regs, 1);
    if (!(regs[2] & (1 << 27)))          /* OSXSAVE */
        return 0;
    xcr0 = _xgetbv(0);
    /* XMM + YMM + opmask + ZMM24-31 + upper-halves of zmm16-31 */
    return (xcr0 & 0xE6) == 0xE6;
}

static int meau_cpu_supports_avx512(void)
{
    int regs[4];
    __cpuid(regs, 0);
    if (regs[0] < 7)
        return 0;
    if (!meau_cpu_os_zmm())
        return 0;
    __cpuidex(regs, 7, 0);
    return (regs[1] & (1 << 16)) != 0 && /* AVX512F  */
           (regs[1] & (1 << 17)) != 0 && /* AVX512DQ */
           (regs[1] & (1 << 30)) != 0 && /* AVX512BW */
           (regs[1] & (1u << 31)) != 0;  /* AVX512VL */
}
#endif

const meau_kern *meau_pick_kern(void)
{
    const char *force = getenv("MEAU_KERN");
    if (force) {
        if (!strcmp(force, "scalar")) return &meau_kern_scalar;
        if (!strcmp(force, "sse2")) return &meau_kern_sse2;
        if (!strcmp(force, "avx2")) return &meau_kern_avx2;
        if (!strcmp(force, "avx512")) return &meau_kern_avx512;
    }
#if defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__))
    __builtin_cpu_init();
    if (__builtin_cpu_supports("avx512f") &&
        __builtin_cpu_supports("avx512dq") &&
        __builtin_cpu_supports("avx512bw") &&
        __builtin_cpu_supports("avx512vl"))
        return &meau_kern_avx512;
    if (__builtin_cpu_supports("avx2"))
        return &meau_kern_avx2;
    return &meau_kern_sse2;
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    if (meau_cpu_supports_avx512())
        return &meau_kern_avx512;
    if (meau_cpu_supports_avx2())
        return &meau_kern_avx2;
    return &meau_kern_sse2;
#else
    return &meau_kern_scalar;
#endif
}
