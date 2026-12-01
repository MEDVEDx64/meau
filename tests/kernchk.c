#include "../src/common.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t rs = 88172645463325252ull;
static uint64_t rnd(void)
{
    rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17;
    return rs;
}
static double rndd(void)
{
    return (double)(rnd() >> 40) * (1.0 / 1048576.0) + 0.5;
}

static const double *KA, *KB;
static size_t bytes;

static int cmpd(const char *what, size_t n)
{
    if (memcmp(KA, KB, n * sizeof(double)) != 0) {
        size_t i;
        for (i = 0; i < n; i++)
            if (KA[i] != KB[i]) break;
        printf("MISMATCH %s at elem %zu: ref=%.17g got=%.17g\n",
               what, i, KA[i], KB[i]);
        return 1;
    }
    return 0;
}

int main(void)
{
    const meau_kern *ref = &meau_kern_scalar;
    const meau_kern *cand = meau_pick_kern();
    int fails = 0;
    int trial;

    if (cand == ref)
        cand = &meau_kern_avx512;

    printf("candidate kernel selected: %s\n",
           cand == &meau_kern_avx512 ? "avx512" :
           cand == &meau_kern_avx2 ? "avx2" :
           cand == &meau_kern_sse2 ? "sse2" : "scalar");

    for (trial = 0; trial < 200; trial++) {
        int nch = 1 + (int)(rnd() % 3);
        int ch = (int)(rnd() % (uint64_t)nch);
        double winA[3 * MEAU_SYN_WIN], winB[3 * MEAU_SYN_WIN];
        double row[32], outA[32 * 3], outB[32 * 3];
        int m, g2;
        uint32_t T = (uint32_t)(rnd() % 2500);
        int32_t qbuf[4096];
        double dA[4096], dB[4096];
        int8_t gbuf[4096];
        int n = (int)(rnd() % 16), sf = (int)(rnd() % 128);
        uint32_t babs0 = (uint32_t)rnd();
        int band = (int)(rnd() % 256);

        for (m = 0; m < 3 * MEAU_SYN_WIN; m++) {
            winA[m] = winB[m] = rndd();
        }
        for (m = 0; m < 32; m++) row[m] = rndd();
        for (m = 0; m < 32 * 3; m++) outA[m] = outB[m] = -12345.0;

        ref->synth(winA, row, outA, ch, nch);
        cand->synth(winB, row, outB, ch, nch);
        KA = winA; KB = winB;
        if (cmpd("synth-win", (size_t)nch * MEAU_SYN_WIN)) fails++;
        KA = outA; KB = outB;
        if (cmpd("synth-out", 32 * (size_t)nch)) fails++;

        for (m = 0; m < 4096; m++) qbuf[m] = (int32_t)(rnd() % 1000000) - 500000;
        ref->dequant(qbuf, T, dA, n, sf);
        cand->dequant(qbuf, T, dB, n, sf);
        KA = dA; KB = dB;
        if (cmpd("dequant", T)) fails++;

        for (m = 0; m < 4096; m++) gbuf[m] = (int8_t)(rnd() % 128);
        ref->noise(dA, gbuf, T, babs0, ch, band);
        cand->noise(dB, gbuf, T, babs0, ch, band);
        KA = dA; KB = dB;
        if (cmpd("noise", T)) fails++;
    }

    printf(fails ? "kernchk: %d MISMATCHES\n" : "kernchk: OK (%d fails)\n", fails);
    return fails ? 1 : 0;
}
