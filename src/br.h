/* br.h -- fast MSB-first bit reader. */
#ifndef MEAU_BR_H
#define MEAU_BR_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    const uint8_t *p;
    size_t len;
    size_t bytepos;
    uint64_t acc;
    int nb;
    int err;
} meau_br;

static inline void meau_br_init(meau_br *r, const uint8_t *buf, size_t len)
{
    r->p = buf;
    r->len = len;
    r->bytepos = 0;
    r->acc = 0;
    r->nb = 0;
    r->err = 0;
}

static inline void meau_br_fill(meau_br *r)
{
    while (r->nb <= 56 && r->bytepos < r->len) {
        r->acc = (r->acc << 8) | r->p[r->bytepos++];
        r->nb += 8;
    }
}

static inline uint32_t meau_br_get(meau_br *r, int n)
{
    uint32_t v;
    if (n == 0) return 0;
    meau_br_fill(r);
    if (r->nb < n) {
        int have = r->nb;
        v = (uint32_t)(r->acc << (n - have));
        r->acc = 0;
        r->nb = 0;
        r->err = 1;
        return v;
    }
    r->nb -= n;
    v = (uint32_t)(r->acc >> r->nb);
    r->acc &= (r->nb == 0) ? 0ull : ((1ull << r->nb) - 1ull);
    return v;
}

static inline uint64_t meau_br_get_ue64(meau_br *r)
{
    int zeros = 0;
    uint64_t x;
    while (zeros <= 40) {
        uint32_t bit = meau_br_get(r, 1);
        if (r->err) return 0;
        if (bit) break;
        zeros++;
    }
    if (r->err) return 0;
    if (zeros > 40) { r->err = 1; return 0; }
    if (zeros > 0) {
        x = meau_br_get(r, zeros);
        if (r->err) return 0;
        x |= (1ull << zeros);
    } else {
        x = 1;
    }
    return x - 1ull;
}

static inline uint32_t meau_br_get_ue(meau_br *r)
{
    uint64_t v = meau_br_get_ue64(r);
    if (v > 0xFFFFFFFFull) r->err = 1;
    return (uint32_t)v;
}

static inline int64_t meau_br_get_se64(meau_br *r)
{
    uint64_t u = meau_br_get_ue64(r);
    if (u & 1ull) return (int64_t)((u + 1ull) >> 1);
    return -(int64_t)(u >> 1);
}

static inline int32_t meau_br_get_se(meau_br *r)
{
    return (int32_t)meau_br_get_se64(r);
}

#endif
