/* parse.c -- CONFIG + FRAME parsing straight into decoder scratch arrays. */
#include "common.h"


#include <stdlib.h>
#include <string.h>

static int rect_split_ok(int nb, int nt, int code)
{
    switch (code) {
    case MEAU_LEAF:       return 1;
    case MEAU_SPLIT_BAND: return nb >= 2;
    case MEAU_SPLIT_TIME: return nt >= 2;
    case MEAU_SPLIT_BOTH: return nb >= 2 && nt >= 2;
    default:              return 0;
    }
}

/* fill gmap (int8, band stride T) rect (b0,t0) size nb x nt */
static int read_tree(meau_br *r, int8_t *gmap, uint32_t T,
                     int nb, int nt, int b0, int t0, int parent, int is_root)
{
    int g, code;
    if (is_root) {
        g = (int)meau_br_get(r, 7);
    } else {
        g = parent + (int)meau_br_get_se64(r);
    }
    if (r->err) return -1;
    if (g < 0 || g > MEAU_GAIN_MAX) return -1;

    code = (int)meau_br_get(r, 2);
    if (r->err) return -1;
    if (!rect_split_ok(nb, nt, code)) return -1;

    if (code == MEAU_LEAF) {
        int b, t;
        for (t = 0; t < nt; t++)
            for (b = 0; b < nb; b++)
                gmap[(size_t)(b0 + b) * T + (size_t)(t0 + t)] = (int8_t)g;
        return 0;
    }
    if (code == MEAU_SPLIT_BAND) {
        int l = (nb + 1) / 2;
        if (read_tree(r, gmap, T, l, nt, b0, t0, g, 0)) return -1;
        if (read_tree(r, gmap, T, nb - l, nt, b0 + l, t0, g, 0)) return -1;
    } else if (code == MEAU_SPLIT_TIME) {
        int l = (nt + 1) / 2;
        if (read_tree(r, gmap, T, nb, l, b0, t0, g, 0)) return -1;
        if (read_tree(r, gmap, T, nb, nt - l, b0, t0 + l, g, 0)) return -1;
    } else {
        int lb = (nb + 1) / 2, lt = (nt + 1) / 2;
        if (read_tree(r, gmap, T, lb, lt, b0, t0, g, 0)) return -1;
        if (read_tree(r, gmap, T, nb - lb, lt, b0 + lb, t0, g, 0)) return -1;
        if (read_tree(r, gmap, T, lb, nt - lt, b0, t0 + lt, g, 0)) return -1;
        if (read_tree(r, gmap, T, nb - lb, nt - lt, b0 + lb, t0 + lt, g, 0))
            return -1;
    }
    return 0;
}

static int read_samples(meau_br *r, int32_t *q, int n, int rice, uint32_t T)
{
    int32_t lo = -(int32_t)(1u << (n - 1));
    int32_t hi = (int32_t)((1u << (n - 1)) - 1u);
    uint32_t t;
    for (t = 0; t < T; t++) {
        int32_t v;
        if (rice < 0) {
            v = (int32_t)meau_br_get(r, n) - (int32_t)(1u << (n - 1));
        } else {
            int c = 0;
            uint32_t u;
            while (c < MEAU_RICE_ESC && meau_br_get(r, 1) == 1) c++;
            if (r->err) return -1;
            if (c == MEAU_RICE_ESC) {
                v = (int32_t)meau_br_get(r, n) - (int32_t)(1u << (n - 1));
            } else {
                u = ((uint32_t)c << rice) | meau_br_get(r, rice);
                v = (u & 1u) ? -(int32_t)((u + 1u) >> 1) : (int32_t)(u >> 1);
            }
        }
        if (r->err) return -1;
        if (v < lo) v = lo;
        if (v > hi) v = hi;
        q[t] = v;
    }
    return 0;
}

static int read_channel(meau_dec *d, meau_br *r, int c, uint32_t nb, uint32_t T)
{
    int b = 0, i;
    int prev = -1, prev_n = -1, prev_sf = -1;
    uint8_t *mode = d->mode + (size_t)c * nb;
    int16_t *bn = d->b_n + (size_t)c * nb;
    int16_t *bsf = d->b_sf + (size_t)c * nb;
    int16_t *bk = d->b_k + (size_t)c * nb;

    while (b < (int)nb) {
        uint32_t len;
        int m;
        if (prev < 0) {
            m = (int)meau_br_get(r, 2);
            if (r->err) return -1;
            if (m == 3) return -1;
        } else {
            int lo = (prev == 0) ? 1 : 0;
            int hi = (prev == 2) ? 1 : 2;
            int sel = (int)meau_br_get(r, 1);
            if (r->err) return -1;
            m = sel ? hi : lo;
        }
        len = meau_br_get_ue(r) + 1;
        if (r->err) return -1;
        if (b + (int)len > (int)nb) len = nb - (uint32_t)b;  /* SPEC: truncate final run */
        for (i = b; i < b + (int)len; i++) mode[i] = (uint8_t)m;
        prev = m;
        b += len;
    }

    for (i = 0; i < (int)nb; i++) {
        int n, sf, rice;
        if (mode[i] != MEAU_CODED) continue;
        if (prev_n < 0) {
            n = (int)meau_br_get_ue(r) + 2;
            sf = (int)meau_br_get(r, MEAU_SF_BITS);
        } else {
            n = prev_n + (int)meau_br_get_se64(r);
            sf = prev_sf + (int)meau_br_get_se64(r);
        }
        if (r->err) return -1;
        if (n < MEAU_NMIN || n > MEAU_NMAX) return -1;
        if (sf < 0 || sf > MEAU_SF_MAX) return -1;
        if (meau_br_get(r, 1)) {
            rice = (int)meau_br_get(r, 5);
            if (rice > n) return -1;
        } else {
            rice = -1;
        }
        if (r->err) return -1;
        if (read_samples(r, d->qbuf + ((size_t)c * nb + i) * T, n, rice, T))
            return -1;
        bn[i] = (int16_t)n;
        bsf[i] = (int16_t)sf;
        bk[i] = (int16_t)rice;
        prev_n = n;
        prev_sf = sf;
    }

    i = 0;
    while (i < (int)nb) {
        if (mode[i] == MEAU_NOISE) {
            int j = i;
            while (j < (int)nb && mode[j] == MEAU_NOISE) j++;
            (void)meau_br_get(r, 1);         /* role: parsed, unused */
            if (r->err) return -1;
            if (read_tree(r, d->gmap + (size_t)c * nb * T, T,
                          j - i, (int)T, (int)i, 0, 0, 1))
                return -1;
            i = j;
        } else {
            i++;
        }
    }
    return 0;
}

int meau_parse_config(meau_info *info, const uint8_t *pl, size_t len)
{
    size_t o;
    int i, nch = 0;

    memset(info, 0, sizeof(*info));
    if (len < 9) return -1;
    info->version = pl[0];
    if (info->version != MEA_BITSTREAM_VERSION) return -2;
    info->sample_rate = ((uint32_t)pl[4] << 24) | ((uint32_t)pl[5] << 16) |
                        ((uint32_t)pl[6] << 8) | (uint32_t)pl[7];
    info->n_elements = pl[8];
    if (info->n_elements < 1) return -1;   /* uint8_t, so > 255 impossible */
    if (len < 9 + (size_t)info->n_elements) return -1;
    for (i = 0; i < info->n_elements; i++) {
        if (pl[9 + i] > 1) return -3;
        info->element_type[i] = pl[9 + i];
        nch += (pl[9 + i] == 1) ? 2 : 1;
    }
    if (nch > MEAU_MAX_CHANNELS) return -3;
    info->n_channels = (uint32_t)nch;

    o = 9 + (size_t)info->n_elements;
    if (len < o + 25) return -1;
    info->layout = (uint16_t)(((uint16_t)pl[o] << 8) | pl[o + 1]);
    info->default_blocks = pl[o + 2];
    info->n_max = pl[o + 3];
    info->source_bits = pl[o + 4];
    info->source_flags = pl[o + 5];
    info->index_group = pl[o + 6];
    o += 7;
    info->total_samples =
        ((uint64_t)pl[o] << 56) | ((uint64_t)pl[o + 1] << 48) |
        ((uint64_t)pl[o + 2] << 40) | ((uint64_t)pl[o + 3] << 32) |
        ((uint64_t)pl[o + 4] << 24) | ((uint64_t)pl[o + 5] << 16) |
        ((uint64_t)pl[o + 6] << 8) | (uint32_t)pl[o + 7];
    o += 8;
    info->skip_samples = ((uint32_t)pl[o] << 24) | ((uint32_t)pl[o + 1] << 16) |
                         ((uint32_t)pl[o + 2] << 8) | (uint32_t)pl[o + 3];
    o += 4;
    info->nominal_bitrate = ((uint32_t)pl[o] << 24) | ((uint32_t)pl[o + 1] << 16) |
                            ((uint32_t)pl[o + 2] << 8) | (uint32_t)pl[o + 3];
    o += 4;
    info->preroll_blocks = (uint16_t)(((uint16_t)pl[o] << 8) | pl[o + 1]);

    if (info->default_blocks < 1) return -1;
    if (info->n_max < MEAU_NMIN || info->n_max > MEAU_NMAX) return -1;
    if (info->sample_rate == 0) return -1;
    if (!(info->source_bits == 0 || info->source_bits == 8 ||
          info->source_bits == 16 || info->source_bits == 24 ||
          info->source_bits == 32))
        info->source_bits = 0;
    return 0;
}

int meau_parse_frame(meau_dec *d, const uint8_t *pl, size_t len,
                     uint64_t *position)
{
    meau_br r;
    uint32_t nb, T;
    int e, c, b;

    meau_br_init(&r, pl, len);
    *position = 0;
    d->ms_present = 0;

    {
        int has_pos = (int)meau_br_get(&r, 1);
        int has_blocks = (int)meau_br_get(&r, 1);
        int has_res = (int)meau_br_get(&r, 1);
        int unif = (int)meau_br_get(&r, 1);
        (void)meau_br_get(&r, 4);
        if (r.err) return -1;
        if (has_pos) {
            *position = meau_br_get_ue64(&r);
            if (r.err) return -1;
        }
        T = has_blocks ? (uint32_t)meau_br_get_ue64(&r) + 1u
                       : d->info.default_blocks;
        if (has_res) (void)meau_br_get_se64(&r);
        nb = meau_br_get_ue(&r);
        if (r.err) return -1;
        if (T < 1 || T > MEAU_BLOCKS_MAX) return -1;
        if (nb > MEAU_NB_MAX) return -1;
        if ((uint64_t)nb * T > MEAU_CELL_CAP) return -1;
        if (ensure_scratch(d, nb, T) != 0) return -1;
        d->T = T;
        d->nb = nb;

        if (nb == 0)
            return (int)T;

        if (unif) {
            int base = 0;
            for (e = 0; e < (int)d->info.n_elements; e++) {
                int nch_e = (d->info.element_type[e] == 1) ? 2 : 1;
                int c2;
                for (c2 = 0; c2 < nch_e; c2++) {
                    uint32_t i2;
                    uint8_t *mode = d->mode + (size_t)(base + c2) * nb;
                    (void)meau_br_get(&r, 1);   /* role */
                    if (r.err) return -1;
                    if (read_tree(&r, d->gmap +
                                  (size_t)(base + c2) * nb * T, T,
                                  (int)nb, (int)T, 0, 0, 0, 1))
                        return -1;
                    for (i2 = 0; i2 < nb; i2++) mode[i2] = MEAU_NOISE;
                }
                base += nch_e;
            }
            return (int)T;
        }

        for (e = 0; e < (int)d->info.n_elements; e++) {
            int cpe = (d->info.element_type[e] == 1);
            int ms_on = 0;
            int base = 0;
            for (b = 0; b < e; b++)
                base += (d->info.element_type[b] == 1) ? 2 : 1;
            if (cpe) {
                ms_on = (int)meau_br_get(&r, 1);
                if (r.err) return -1;
            }
            for (c = 0; c < (cpe ? 2 : 1); c++) {
                if (read_channel(d, &r, base + c, nb, T)) return -1;
            }
            if (cpe && ms_on) {
                uint8_t *ms = d->msflag + (size_t)e * nb;
                uint32_t i2;
                for (i2 = 0; i2 < nb; i2++) {
                    ms[i2] = (uint8_t)meau_br_get(&r, 1);
                    if (r.err) return -1;
                }
                d->ms_present = 1;
            }
        }
    }
    return (int)T;
}
