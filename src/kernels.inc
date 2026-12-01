/* kernels.inc -- bit-exact kernel bodies, included by each ISA TU.
 * The float operation order mirrors the reference decoder exactly;
 * no FMA contraction is used anywhere. */

static void KNAME(dequant)(const int32_t *q, uint32_t T, double *dst,
                           int n, int sf)
{
    double inv = meau_inv_p2[n], m2 = meau_m2t[n],
           mu = meau_multt[n], sc = meau_scale_table[sf];
    uint32_t t = 0;
#if defined(VEC_W) && VEC_W == 8
    /* MSVC takes a __m256i here, GCC takes a __m512i and reads the
     * low half; widen with the zero-extending retype instead. */
    #if defined(_MSC_VER)
        #define MEAU_CVT32PD(x) _mm512_cvtepi32_pd(x)
    #else
        #define MEAU_CVT32PD(x) _mm512_cvtepi32_pd(_mm512_castsi256_si512(x))
    #endif
    __m512d vinv = _mm512_set1_pd(inv), vm2 = _mm512_set1_pd(m2),
            vmu = _mm512_set1_pd(mu), vsc = _mm512_set1_pd(sc);
    for (; t + 8 <= T; t += 8) {
        __m512d x;
        __m256i qi = _mm256_loadu_si256((const __m256i *)(q + t));
        x = MEAU_CVT32PD(qi);
        x = _mm512_add_pd(_mm512_mul_pd(x, vinv), vm2);
        x = _mm512_mul_pd(_mm512_mul_pd(x, vmu), vsc);
        _mm512_storeu_pd(dst + t, x);
    }
#elif defined(VEC_W) && VEC_W == 4
    __m256d vinv = _mm256_set1_pd(inv), vm2 = _mm256_set1_pd(m2),
            vmu = _mm256_set1_pd(mu), vsc = _mm256_set1_pd(sc);
    for (; t + 4 <= T; t += 4) {
        __m256d x;
        __m128i qi = _mm_loadu_si128((const __m128i *)(q + t));
        x = _mm256_cvtepi32_pd(qi);
        x = _mm256_add_pd(_mm256_mul_pd(x, vinv), vm2);
        x = _mm256_mul_pd(_mm256_mul_pd(x, vmu), vsc);
        _mm256_storeu_pd(dst + t, x);
    }
#elif defined(VEC_W) && VEC_W == 2
    __m128d vinv = _mm_set1_pd(inv), vm2 = _mm_set1_pd(m2),
            vmu = _mm_set1_pd(mu), vsc = _mm_set1_pd(sc);
    for (; t + 2 <= T; t += 2) {
        __m128d x;
        __m128i qi = _mm_loadl_epi64((const __m128i *)(q + t));
        x = _mm_cvtepi32_pd(qi);
        x = _mm_add_pd(_mm_mul_pd(x, vinv), vm2);
        x = _mm_mul_pd(_mm_mul_pd(x, vmu), vsc);
        _mm_storeu_pd(dst + t, x);
    }
#endif
#if defined(VEC_W) && VEC_W == 8
    #undef MEAU_CVT32PD
#endif
    for (; t < T; t++)
        dst[t] = ((double)q[t] * inv + m2) * mu * sc;
}

static void KNAME(noise)(double *dst, const int8_t *g, uint32_t T,
                         uint32_t babs0, int ch, int band)
{
    uint32_t add = ((uint32_t)(ch & 0xFF) << 24) |
                   ((uint32_t)(band & 0xFF) << 8);
    uint32_t t = 0;
#if defined(VEC_W) && VEC_W == 8
    /* MSVC's AVX-512 decls take __m256i for the 8-int32 inputs of
     * _mm512_cvtepi32_pd / _mm512_i32gather_pd and forbid implicit
     * __m512i narrowing; GCC/clang take __m512i and read the low half.
     * Cast the low half through the 4x64-bit retype, which is exactly
     * the same 256 bits under both ABIs. */
    #if defined(_MSC_VER)
        #define MEAU_SIL256(v) _mm512_castsi512_si256(v)
    #else
        #define MEAU_SIL256(v) (v)
    #endif
    const __m512i MX = _mm512_set1_epi32((int)0x9E3779B9u);
    const __m512i AD = _mm512_set1_epi32((int)add);
    const __m512i STEP = _mm512_set1_epi32(16);
    const __m512i BASE = _mm512_set1_epi32((int)babs0);
    const __m512d TWOEM32 = _mm512_set1_pd(2.0 / 4294967296.0);
    const __m512d MINUS1 = _mm512_set1_pd(-1.0);
    const __m512i M16 = _mm512_set1_epi32(0xFFFF);
    const __m512d P65536 = _mm512_set1_pd(65536.0);
    __m512i idx = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7,
                                    8, 9, 10, 11, 12, 13, 14, 15);
    for (; t + 16 <= T; t += 16) {
        __m512i x, lo, hi, g32;
        __m512d u0, u1, d0, d1, s0, s1;
        x = meau_lb32_v(_mm512_xor_si512(_mm512_add_epi32(BASE, idx), MX));
        x = meau_lb32_v(_mm512_add_epi32(x, AD));
        lo = _mm512_and_si512(x, M16);
        hi = _mm512_srli_epi32(x, 16);
        d0 = _mm512_add_pd(
            _mm512_mul_pd(_mm512_cvtepi32_pd(MEAU_SIL256(hi)), P65536),
            _mm512_cvtepi32_pd(MEAU_SIL256(lo)));
        d1 = _mm512_add_pd(
            _mm512_mul_pd(
                _mm512_cvtepi32_pd(_mm512_extracti64x4_epi64(hi, 1)), P65536),
            _mm512_cvtepi32_pd(_mm512_extracti64x4_epi64(lo, 1)));
        u0 = _mm512_add_pd(MINUS1, _mm512_mul_pd(d0, TWOEM32));
        u1 = _mm512_add_pd(MINUS1, _mm512_mul_pd(d1, TWOEM32));
        idx = _mm512_add_epi32(idx, STEP);
        g32 = _mm512_cvtepi8_epi32(_mm_loadu_si128((const __m128i *)(g + t)));
        s0 = _mm512_i32gather_pd(MEAU_SIL256(g32), meau_s3, 8);
        s1 = _mm512_i32gather_pd(_mm512_extracti64x4_epi64(g32, 1),
                                 meau_s3, 8);
        _mm512_storeu_pd(dst + t, _mm512_mul_pd(u0, s0));
        _mm512_storeu_pd(dst + t + 8, _mm512_mul_pd(u1, s1));
    }
    #undef MEAU_SIL256
    /* SSE2 noise stays scalar: SSE2 lacks the needed int conversions. */
#elif defined(VEC_W) && VEC_W == 4
    const __m256i MX = _mm256_set1_epi32((int)0x9E3779B9u);
    const __m256i AD = _mm256_set1_epi32((int)add);
    const __m256i STEP = _mm256_set1_epi32(8);
    const __m256i BASE = _mm256_set1_epi32((int)babs0);
    const __m256d TWOEM32 = _mm256_set1_pd(2.0 / 4294967296.0);
    const __m256d MINUS1 = _mm256_set1_pd(-1.0);
    __m256i idx = _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7);
    for (; t + 8 <= T; t += 8) {
        __m256i x, lo, hi;
        double s3v[8];
        __m256d u0, u1, d0, d1;
        uint32_t j;
        x = meau_lb32_v(_mm256_xor_si256(_mm256_add_epi32(BASE, idx), MX));
        x = meau_lb32_v(_mm256_add_epi32(x, AD));
        lo = _mm256_and_si256(x, _mm256_set1_epi32(0xFFFF));
        hi = _mm256_srli_epi32(x, 16);
        d0 = _mm256_add_pd(
            _mm256_mul_pd(_mm256_cvtepi32_pd(_mm256_castsi256_si128(hi)),
                          _mm256_set1_pd(65536.0)),
            _mm256_cvtepi32_pd(_mm256_castsi256_si128(lo)));
        d1 = _mm256_add_pd(
            _mm256_mul_pd(_mm256_cvtepi32_pd(
                _mm256_extracti128_si256(hi, 1)), _mm256_set1_pd(65536.0)),
            _mm256_cvtepi32_pd(_mm256_extracti128_si256(lo, 1)));
        u0 = _mm256_add_pd(MINUS1, _mm256_mul_pd(d0, TWOEM32));
        u1 = _mm256_add_pd(MINUS1, _mm256_mul_pd(d1, TWOEM32));
        idx = _mm256_add_epi32(idx, STEP);
        for (j = 0; j < 8; j++) s3v[j] = meau_s3[(int)g[t + j]];
        _mm256_storeu_pd(dst + t,
            _mm256_mul_pd(u0, _mm256_loadu_pd(s3v)));
        _mm256_storeu_pd(dst + t + 4,
            _mm256_mul_pd(u1, _mm256_loadu_pd(s3v + 4)));
    }
    /* SSE2 noise stays scalar: SSE2 lacks the needed int conversions. */
#endif
    for (; t < T; t++) {
        uint32_t x = meau_lowbias32(((babs0 + t) ^ 0x9E3779B9u));
        x = meau_lowbias32(x + add);
        dst[t] = meau_s3[(int)g[t]] *
                 (-1.0 + (double)x * (2.0 / 4294967296.0));
    }
}

static void KNAME(synth)(double *win, const double *row, double *out,
                         int ch, int nch)
{
    double *w = win;

    memmove(w + 64, w, (MEAU_SYN_WIN - 64) * sizeof(double));
    memset(w, 0, 64 * sizeof(double));

#if defined(VEC_W) && VEC_W == 8
    {
        int m, k, p, g;
        __m512d acc[8];
        for (g = 0; g < 8; g++) acc[g] = _mm512_setzero_pd();
        for (m = 0; m < 32; m++) {
            __m512d r = _mm512_set1_pd(row[m]);
            const double *c = meau_ct[m];
            for (g = 0; g < 8; g++)
                acc[g] = _mm512_add_pd(acc[g],
                    _mm512_mul_pd(_mm512_loadu_pd(c + 8 * g), r));
        }
        for (g = 0; g < 8; g++) {
            int kk = 8 * g;
            _mm512_storeu_pd(w + kk,
                _mm512_add_pd(_mm512_loadu_pd(w + kk), acc[g]));
        }
        {
            __m512d oa[4];
            for (g = 0; g < 4; g++) oa[g] = _mm512_setzero_pd();
            for (p = 0; p < 16; p++) {
                size_t off = (size_t)64 * p + (size_t)32 * (p & 1);
                const double *c = meau_coeff + 32 * p;
                for (g = 0; g < 4; g++)
                    oa[g] = _mm512_add_pd(oa[g],
                        _mm512_mul_pd(_mm512_loadu_pd(w + off + 8 * g),
                                      _mm512_loadu_pd(c + 8 * g)));
            }
            for (g = 0; g < 4; g++) {
                double tmp[8];
                _mm512_storeu_pd(tmp, oa[g]);
                for (k = 0; k < 8; k++)
                    out[(size_t)(8 * g + k) * nch + ch] = tmp[k];
            }
        }
    }
#elif defined(VEC_W) && VEC_W == 4
    {
        int m, k, p, g;
        __m256d acc[16];
        for (g = 0; g < 16; g++) acc[g] = _mm256_setzero_pd();
        for (m = 0; m < 32; m++) {
            __m256d r = _mm256_set1_pd(row[m]);
            const double *c = meau_ct[m];
            for (g = 0; g < 16; g++)
                acc[g] = _mm256_add_pd(acc[g],
                    _mm256_mul_pd(_mm256_loadu_pd(c + 4 * g), r));
        }
        for (g = 0; g < 16; g++) {
            int kk = 4 * g;
            _mm256_storeu_pd(w + kk,
                _mm256_add_pd(_mm256_loadu_pd(w + kk), acc[g]));
        }
        {
            __m256d oa[8];
            for (g = 0; g < 8; g++) oa[g] = _mm256_setzero_pd();
            for (p = 0; p < 16; p++) {
                size_t off = (size_t)64 * p + (size_t)32 * (p & 1);
                const double *c = meau_coeff + 32 * p;
                for (g = 0; g < 8; g++)
                    oa[g] = _mm256_add_pd(oa[g],
                        _mm256_mul_pd(_mm256_loadu_pd(w + off + 4 * g),
                                      _mm256_loadu_pd(c + 4 * g)));
            }
            for (g = 0; g < 8; g++) {
                double tmp[4];
                _mm256_storeu_pd(tmp, oa[g]);
                for (k = 0; k < 4; k++)
                    out[(size_t)(4 * g + k) * nch + ch] = tmp[k];
            }
        }
    }
#elif defined(VEC_W) && VEC_W == 2
    {
        int m, k, p, g;
        __m128d acc[32];
        for (g = 0; g < 32; g++) acc[g] = _mm_setzero_pd();
        for (m = 0; m < 32; m++) {
            __m128d r = _mm_set1_pd(row[m]);
            const double *c = meau_ct[m];
            for (g = 0; g < 32; g++)
                acc[g] = _mm_add_pd(acc[g],
                    _mm_mul_pd(_mm_loadu_pd(c + 2 * g), r));
        }
        for (g = 0; g < 32; g++) {
            int kk = 2 * g;
            _mm_storeu_pd(w + kk, _mm_add_pd(_mm_loadu_pd(w + kk), acc[g]));
        }
        {
            __m128d oa[16];
            for (g = 0; g < 16; g++) oa[g] = _mm_setzero_pd();
            for (p = 0; p < 16; p++) {
                size_t off = (size_t)64 * p + (size_t)32 * (p & 1);
                const double *c = meau_coeff + 32 * p;
                for (g = 0; g < 16; g++)
                    oa[g] = _mm_add_pd(oa[g],
                        _mm_mul_pd(_mm_loadu_pd(w + off + 2 * g),
                                   _mm_loadu_pd(c + 2 * g)));
            }
            for (g = 0; g < 16; g++) {
                double tmp[2];
                _mm_storeu_pd(tmp, oa[g]);
                for (k = 0; k < 2; k++)
                    out[(size_t)(2 * g + k) * nch + ch] = tmp[k];
            }
        }
    }
#else
    {
        int m, k;
        double t[512];
        for (k = 0; k < 64; k++) {
            double a = 0.0;
            for (m = 0; m < 32; m++)
                a += meau_ct[m][k] * row[m];
            w[k] += a;
        }
        for (m = 0; m < 512; m++)
            t[m] = w[(size_t)64 * (m / 32) + (m % 64)] * meau_coeff[m];
        for (m = 0; m < 32; m++) {
            double a = 0.0;
            for (k = 0; k < 16; k++)
                a += t[(size_t)k * 32 + m];
            out[(size_t)m * nch + ch] = a;
        }
    }
#endif
}
