/* decoder.c -- stream scan, frame table, decode run, pull API. */
#include "common.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_err[256];

static void serr(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_err, sizeof(g_err), fmt, ap);
    va_end(ap);
}

const char *meau_open_error(void) { return g_err; }

/* ---------------- file load ---------------- */

static int load_file(const char *path, uint8_t **out, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf;
    size_t cap = 1 << 20, len = 0;
    if (!f) { serr("cannot open '%s'", path); return -1; }
    buf = (uint8_t *)malloc(cap);
    if (!buf) { fclose(f); serr("out of memory"); return -1; }
    for (;;) {
        size_t got;
        if (len == cap) {
            uint8_t *p;
            cap *= 2;
            p = (uint8_t *)realloc(buf, cap);
            if (!p) { free(buf); fclose(f); serr("out of memory"); return -1; }
            buf = p;
        }
        got = fread(buf + len, 1, cap - len, f);
        len += got;
        if (got == 0) break;
    }
    fclose(f);
    *out = buf;
    *out_len = len;
    return 0;
}

/* ---------------- scratch ---------------- */

int ensure_scratch(meau_dec *d, uint32_t nb, uint32_t T)
{
    uint64_t cells, scells;
    /* Arrays are indexed with stride exactly nb/T (qbuf, gmap, S), so
     * reuse is only safe when the geometry matches exactly; a smaller
     * later frame would otherwise stride through a larger buffer. */
    if (d->mode && d->nb_cap == nb && d->T_cap == T) return 0;
    if (nb > MEAU_NB_MAX || T > MEAU_BLOCKS_MAX) return -1;
    if ((uint64_t)nb * T > MEAU_CELL_CAP) return -1;
    cells = (uint64_t)d->info.n_channels * nb * T;
    scells = (uint64_t)d->info.n_channels * MEAU_NSUB * T;
    if (cells < 1) cells = 1;
    free(d->mode);   d->mode = NULL;
    free(d->b_n);    d->b_n = NULL;
    free(d->b_sf);   d->b_sf = NULL;
    free(d->b_k);    d->b_k = NULL;
    free(d->qbuf);   d->qbuf = NULL;
    free(d->gmap);   d->gmap = NULL;
    free(d->S);      d->S = NULL;
    free(d->msflag); d->msflag = NULL;
    /* win holds the synthesis filterbank window: it carries state across
     * frames and must survive a geometry change (only size/channel count
     * force a fresh, zeroed window). */
    if (!d->win || d->win_nch != (int)d->info.n_channels) {
        free(d->win);
        d->win = (double *)calloc((size_t)d->info.n_channels * MEAU_SYN_WIN,
                                  sizeof(double));
        d->win_nch = (int)d->info.n_channels;
        if (!d->win) { serr("out of memory for scratch"); return -1; }
    }
    d->mode = (uint8_t *)malloc((size_t)cells);
    d->b_n = (int16_t *)calloc((size_t)cells, sizeof(int16_t));
    d->b_sf = (int16_t *)calloc((size_t)cells, sizeof(int16_t));
    d->b_k = (int16_t *)calloc((size_t)cells, sizeof(int16_t));
    d->qbuf = (int32_t *)malloc((size_t)cells * sizeof(int32_t));
    d->gmap = (int8_t *)malloc((size_t)cells);
    d->S = (double *)malloc((size_t)scells * sizeof(double));
    d->msflag = (uint8_t *)calloc((size_t)d->info.n_elements * nb + 1,
                                  sizeof(uint8_t));
    if (!d->mode || !d->b_n || !d->b_sf || !d->b_k || !d->qbuf || !d->gmap ||
        !d->S || !d->win || !d->msflag) {
        serr("out of memory for scratch");
        return -1;
    }
    d->nb_cap = nb;
    d->T_cap = T;
    return 0;
}

#define SROW(d, c, b) ((d)->S + ((size_t)(c) * MEAU_NSUB + (b)) * (d)->T)

/* ---------------- packet helpers ---------------- */

static int leb_at(const uint8_t *m, size_t len, size_t *pos, uint64_t *out)
{
    uint64_t v = 0;
    int sh = 0;
    for (;;) {
        uint8_t b;
        if (*pos >= len) return -1;
        b = m[(*pos)++];
        v |= (uint64_t)(b & 0x7Fu) << sh;
        if (!(b & 0x80u)) { *out = v; return 0; }
        sh += 7;
        if (sh > 63) return -1;
    }
}

static int is_wide(int type)
{
    return type == MEAU_PT_CONFIG || type == MEAU_PT_META ||
           type == MEAU_PT_SEEK || type == MEAU_PT_END;
}

static size_t find_sync(const uint8_t *m, size_t limit, size_t from)
{
    size_t i;
    for (i = from; i + 1 < limit; i++)
        if (m[i] == 0x4D && m[i + 1] == 0xEA) return i;
    return (size_t)-1;
}

/* Parse packet at pos.  Returns 1 ok, 0 truncated, -1 crc/format fail. */
static int packet_at(const uint8_t *m, size_t pos, size_t limit,
                     int *type, const uint8_t **pl, size_t *plen,
                     size_t *next)
{
    size_t hdr;
    uint64_t paylen;
    if (pos + 4 > limit) return 0;
    if (m[pos] != 0x4D || m[pos + 1] != 0xEA) return -1;
    *type = m[pos + 2];
    hdr = pos + 3;
    if (leb_at(m, limit, &hdr, &paylen) != 0) return -1;
    if (paylen > MEAU_MAX_PACKET) return -1;
    {
        size_t payend = hdr + (size_t)paylen;
        size_t pkt_end = payend + (is_wide(*type) ? 4u : 2u);
        if (pkt_end > limit) return 0;
        if (is_wide(*type)) {
            uint32_t got = ((uint32_t)m[payend] << 24) |
                           ((uint32_t)m[payend + 1] << 16) |
                           ((uint32_t)m[payend + 2] << 8) |
                            (uint32_t)m[payend + 3];
            if (got != meau_crc32(m + pos + 2, (hdr - (pos + 2)) + paylen))
                return -1;
        } else {
            uint16_t got = (uint16_t)(((uint16_t)m[payend] << 8) |
                                       (uint16_t)m[payend + 1]);
            if (got != meau_crc16(m + pos + 2, (hdr - (pos + 2)) + paylen))
                return -1;
        }
        *pl = m + hdr;
        *plen = (size_t)paylen;
        *next = pkt_end;
        return 1;
    }
}

/* frame header peek for the scan pass */
static int frame_head(const uint8_t *pl, size_t len, int default_blocks,
                      uint64_t *position, uint32_t *blocks)
{
    meau_br r;
    int has_pos, has_blocks, has_res;
    uint64_t pos = 0;
    uint32_t T, nb;
    meau_br_init(&r, pl, len);
    has_pos = (int)meau_br_get(&r, 1);
    has_blocks = (int)meau_br_get(&r, 1);
    has_res = (int)meau_br_get(&r, 1);
    (void)meau_br_get(&r, 1);
    (void)meau_br_get(&r, 4);
    if (has_pos) pos = meau_br_get_ue64(&r);
    T = has_blocks ? (uint32_t)meau_br_get_ue64(&r) + 1u
                   : (uint32_t)default_blocks;
    if (has_res) (void)meau_br_get_se64(&r);
    nb = meau_br_get_ue(&r);
    if (r.err) return -1;
    if (T < 1 || T > MEAU_BLOCKS_MAX) return -1;
    if (nb > MEAU_NB_MAX) return -1;
    if ((uint64_t)nb * T > MEAU_CELL_CAP) return -1;
    *position = pos;
    *blocks = T;
    return 0;
}

/* ---------------- scan pass ---------------- */

static int add_frame(meau_dec *d, size_t off, uint64_t bstart, uint32_t blocks)
{
    if (d->n_fr == d->fr_cap) {
        uint32_t cap = d->fr_cap ? d->fr_cap * 2 : 1024;
        meau_frame_ent *p = (meau_frame_ent *)realloc(
            d->fr, (size_t)cap * sizeof(*p));
        if (!p) { serr("out of memory (frame table)"); return -1; }
        d->fr = p;
        d->fr_cap = cap;
    }
    d->fr[d->n_fr].off = off;
    d->fr[d->n_fr].block_start = bstart;
    d->fr[d->n_fr].blocks = blocks;
    d->n_fr++;
    return 0;
}

int meau_scan_at(meau_dec *d, size_t base)
{
    size_t pos = base + MEAU_MAGIC_LEN;
    size_t scan_end = d->tag_ok ? (size_t)(d->tag.base - d->mem) : d->len;
    uint64_t abs_block = 0;
    int have_config = 0;

    while (pos + 4 <= scan_end) {
        int type;
        const uint8_t *pl;
        size_t plen, next;
        int r = packet_at(d->mem, pos, scan_end, &type, &pl, &plen, &next);
        if (r == 0) {
            break;
        }
        if (r < 0) {
            size_t s = find_sync(d->mem, scan_end, pos + 1);
            if (s == (size_t)-1) break;
            d->errors++;
            pos = s;
            continue;
        }
        if (type == MEAU_PT_CONFIG) {
            if (have_config) { pos = next; continue; }
            {
                meau_info ni;
                int rc = meau_parse_config(&ni, pl, plen);
                if (rc != 0) { serr("bad CONFIG (code %d)", rc); return -1; }
                d->info = ni;
                d->config_total = ni.total_samples;
                have_config = 1;
            }
        } else if (type == MEAU_PT_END) {
            if (plen >= 16) {
                uint64_t total =
                    ((uint64_t)pl[0] << 56) | ((uint64_t)pl[1] << 48) |
                    ((uint64_t)pl[2] << 40) | ((uint64_t)pl[3] << 32) |
                    ((uint64_t)pl[4] << 24) | ((uint64_t)pl[5] << 16) |
                    ((uint64_t)pl[6] << 8) | (uint32_t)pl[7];
                if (total) d->info.total_samples = total;
                d->has_end = 1;
                d->end_fr_idx = d->n_fr;
            }
        } else if (type == MEAU_PT_SEEK) {
            size_t p = 0;
            uint64_t n, b = 0, off = 0, i;
            if (leb_at(pl, plen, &p, &n) == 0 && n > 0 &&
                n <= 100000000ull) {
                meau_seek_ent *sk =
                    (meau_seek_ent *)malloc((size_t)n * sizeof(*sk));
                if (!sk) { serr("out of memory (seek table)"); return -1; }
                free(d->sk);
                d->sk = sk;
                for (i = 0; i < n; i++) {
                    uint64_t db, dof;
                    if (leb_at(pl, plen, &p, &db) != 0 ||
                        leb_at(pl, plen, &p, &dof) != 0) break;
                    b += db; off += dof;
                    sk[i].block = b;
                    sk[i].off = off;
                }
                d->n_sk = (uint32_t)(i < n ? i : n);
            }
        } else if (type == MEAU_PT_FRAME) {
            uint64_t position = 0;
            uint32_t T = 0;
            if (!have_config) { pos = next; continue; }
            if (frame_head(pl, plen, d->info.default_blocks,
                           &position, &T) != 0) {
                d->errors++;
                pos = next;
                continue;
            }
            if (!position) position = abs_block;
            if (add_frame(d, pos, position, T) != 0) return -1;
            d->info.n_frames++;
            abs_block = position + T;
        }
        pos = next;
    }
    if (!have_config) { serr("no CONFIG packet"); return -1; }
    return 0;
}

/* ---------------- decode a frame ---------------- */

static int decode_frame(meau_dec *d, const meau_frame_ent *fe)
{
    const uint8_t *pl;
    size_t plen, len, pos;
    uint64_t position;
    uint32_t nb, T, c, b, t;
    int rc;
    const uint8_t *m = d->mem;
    size_t limit = d->tag_ok ? (size_t)(d->tag.base - d->mem) : d->len;

    pos = (size_t)fe->off;
    {
        int type;
        const uint8_t *p2;
        size_t next;
        if (packet_at(m, pos, limit, &type, &p2, &plen, &next) != 1 ||
            type != MEAU_PT_FRAME) {
            d->errors++;
            return -1;
        }
        pl = p2;
        len = plen;
    }
    rc = meau_parse_frame(d, pl, len, &position);
    if (rc < 0) {
        d->errors++;
        return -1;
    }
    T = d->T;
    nb = d->nb;

    {
        uint64_t scells = (uint64_t)d->info.n_channels * MEAU_NSUB * T;
        memset(d->S, 0, (size_t)scells * sizeof(double));
    }

    for (c = 0; c < d->info.n_channels; c++) {
        const uint8_t *mode = d->mode + (size_t)c * nb;
        const int16_t *bn = d->b_n + (size_t)c * nb;
        const int16_t *bsf = d->b_sf + (size_t)c * nb;
        for (b = 0; b < nb && b < MEAU_NSUB; b++) {
            double *dst = SROW(d, c, b);
            if (mode[b] == MEAU_CODED) {
                d->k->dequant(d->qbuf + ((size_t)c * nb + b) * T, T, dst,
                              bn[b], bsf[b]);
            } else if (mode[b] == MEAU_NOISE) {
                d->k->noise(dst, d->gmap + ((size_t)c * nb + b) * T, T,
                            (uint32_t)d->abs_block, (int)c, (int)b);
            }
        }
    }

    if (d->ms_present) {
        uint32_t e, b2;
        int c0;
        for (e = 0, c0 = 0; e < d->info.n_elements; e++) {
            int cpe = (d->info.element_type[e] == 1);
            if (cpe) {
                const uint8_t *ms = d->msflag + (size_t)e * nb;
                for (b2 = 0; b2 < nb && b2 < MEAU_NSUB; b2++) {
                    if (!ms[b2]) continue;
                    {
                        double *dm = SROW(d, c0, b2);
                        double *ds = SROW(d, c0 + 1, b2);
                        for (t = 0; t < T; t++) {
                            double mm = dm[t], ss = ds[t];
                            dm[t] = (mm + ss) * 0.5;
                            ds[t] = (mm - ss) * 0.5;
                        }
                    }
                }
                c0 += 2;
            } else {
                c0 += 1;
            }
        }
    }
    return 0;
}

/* ---------------- run state ---------------- */

static void reset_run(meau_dec *d, uint32_t fr_idx, uint64_t skip)
{
    d->cur_fr = fr_idx;
    d->blk_in_fr = 0;
    d->blk_pos = MEAU_BLOCK;
    d->block_seen = 0;
    d->n_blocks_run = 0;
    d->skip_cur = (uint32_t)skip;
    d->window_end = 0;
    d->seek_run = 0;
    d->eos = 0;
    d->aborted = 0;
    if (fr_idx < d->n_fr)
        d->abs_block = d->fr[fr_idx].block_start;
    if (d->win)
        memset(d->win, 0,
               (size_t)d->info.n_channels * MEAU_SYN_WIN * sizeof(double));
}

static uint32_t seek_frame(meau_dec *d, uint64_t target_block)
{
    uint64_t preroll = d->info.preroll_blocks ? d->info.preroll_blocks : 16;
    uint32_t i, best = 0;
    for (i = 0; i < d->n_fr; i++) {
        if (d->fr[i].block_start + preroll <= target_block)
            best = i;
        else
            break;
    }
    return best;
}

int meau_seek(meau_dec *d, uint64_t sample)
{
    uint64_t total, target_block, start_block;
    uint32_t fi;
    if (!d || d->n_fr == 0) return -1;
    total = d->info.total_samples;
    if (total && sample >= total) {
        d->eos = 1;
        d->abs_out = total;
        return 0;
    }
    if (sample >= d->info.n_samples) { d->eos = 1; return 0; }
    target_block = (sample + d->info.skip_samples) / MEAU_BLOCK;
    fi = seek_frame(d, target_block);
    start_block = d->fr[fi].block_start;
    if (start_block * MEAU_BLOCK > sample) start_block = sample / MEAU_BLOCK;
    reset_run(d, fi, (uint64_t)d->info.skip_samples +
                     (sample - start_block * MEAU_BLOCK));
    d->window_end = total;
    d->seek_run = 1;
    d->abs_out = sample;
    return 0;
}

int meau_can_seek(const meau_dec *d)
{
    return d && (d->n_sk > 0 || d->n_fr > 0);
}

size_t meau_read_f64(meau_dec *d, double *out, size_t frames)
{
    size_t produced = 0;
    uint32_t nch;
    if (!d || d->eos) return 0;
    (void)0;
    nch = d->info.n_channels;
    while (produced < frames) {
        if (d->eos || d->aborted) break;
        if (d->blk_pos >= MEAU_BLOCK) {
            const meau_frame_ent *fe;
            if (d->T && d->blk_in_fr >= d->T) {
                d->blk_in_fr = 0;
                d->cur_fr++;
            }
            if (d->cur_fr >= d->n_fr) {
                d->eos = 1; break;
            }
            if (!d->window_end) {
                if (!d->seek_run && d->config_total)
                    d->window_end = d->config_total;
                else if (d->has_end && d->cur_fr >= d->end_fr_idx &&
                         d->info.total_samples)
                    d->window_end = d->info.total_samples;
            }
            fe = &d->fr[d->cur_fr];
            if (d->blk_in_fr == 0) {
                d->abs_block = fe->block_start;
                if (decode_frame(d, fe) != 0) {
                    d->cur_fr++;
                    continue;
                }
            } else {
                d->abs_block = fe->block_start;
            }
            d->block_seen = d->n_blocks_run * MEAU_BLOCK;
            d->n_blocks_run++;
            /* synthesize this block into d->pcm */
            {
                uint32_t c, b;
                double *row = d->Srow;
                if (!row) {
                    row = (double *)malloc(MEAU_NSUB * sizeof(double));
                    d->Srow = row;
                    if (!row) { d->eos = 1; break; }
                }
#ifdef MEAU_DBG_ROW
                fprintf(stderr, "ROW fr=%u blk=%u sub=%u abs=%llu\n", d->cur_fr, d->blk_in_fr, d->blk_in_fr, (unsigned long long)d->abs_block);
#endif
                for (c = 0; c < nch; c++) {
                    for (b = 0; b < MEAU_NSUB; b++)
                        row[b] = SROW(d, c, b)[d->blk_in_fr];
#ifdef MEAU_DBG_ROW
                    fprintf(stderr, " row c=%u", c); for(int bb=0;bb<12;bb++) fprintf(stderr," %.6g", row[bb]); fprintf(stderr, "\n");
#endif
                    d->k->synth(d->win + (size_t)c * MEAU_SYN_WIN, row,
                                d->pcm, (int)c, (int)nch);
                }
            }
#ifdef MEAU_DBG_BLOCK
            fprintf(stderr, "DBG fr=%u cur=%u b=%u ch0=%.17g ch1=%.17g abs=%llu\n",
                    d->cur_fr, d->blk_in_fr, d->n_blocks_run, d->pcm[0], d->pcm[1],
                    (unsigned long long)d->abs_block);
#endif
            d->blk_pos = 0;
            d->blk_in_fr++;
        }
        while (d->blk_pos < MEAU_BLOCK && produced < frames) {
            uint64_t pos_run = d->block_seen + d->blk_pos;
            if (pos_run < d->skip_cur) {
                d->blk_pos++;
                continue;
            }
            if (d->window_end && d->abs_out >= d->window_end) {
                d->eos = 1;
                break;
            }
            memcpy(out + produced * nch,
                   d->pcm + (size_t)d->blk_pos * nch,
                   nch * sizeof(double));
            produced++;
            d->abs_out++;
            d->blk_pos++;
        }
    }
    return produced;
}

size_t meau_read_f32(meau_dec *d, float *out, size_t frames)
{
    static double tmp[2048];
    size_t total = 0;
    uint32_t nch;
    if (!d) return 0;
    nch = d->info.n_channels;
    while (total < frames) {
        size_t n = frames - total, got, i;
        if (n > 2048 / nch) n = 2048 / nch;
        got = meau_read_f64(d, tmp, n);
        for (i = 0; i < got * nch; i++)
            out[total * nch + i] = (float)tmp[i];
        total += got;
        if (got == 0) break;
    }
    return total;
}

static double clamp_round2(double t, double lo, double hi)
{
    double v;
    if (t > hi) t = hi;
    if (t < lo) t = lo;
    v = (double)(long)(t >= 0 ? t + 0.5 : t - 0.5);
    return v;
}

size_t meau_read_s16(meau_dec *d, int16_t *out, size_t frames)
{
    static double tmp[1024];
    size_t total = 0;
    uint32_t nch;
    if (!d) return 0;
    nch = d->info.n_channels;
    while (total < frames) {
        size_t n = frames - total, got, i;
        if (n > 1024 / nch) n = 1024 / nch;
        got = meau_read_f64(d, tmp, n);
        for (i = 0; i < got * nch; i++)
            out[total * nch + i] = (int16_t)(int)clamp_round2(
                tmp[i] * 32768.0, -32768.0, 32767.0);
        total += got;
        if (got == 0) break;
    }
    return total;
}

size_t meau_read_s24(meau_dec *d, int32_t *out, size_t frames)
{
    static double tmp[1024];
    size_t total = 0;
    uint32_t nch;
    if (!d) return 0;
    nch = d->info.n_channels;
    while (total < frames) {
        size_t n = frames - total, got, i;
        if (n > 1024 / nch) n = 1024 / nch;
        got = meau_read_f64(d, tmp, n);
        for (i = 0; i < got * nch; i++)
            out[total * nch + i] = (int32_t)clamp_round2(
                tmp[i] * 8388608.0, -8388608.0, 8388607.0);
        total += got;
        if (got == 0) break;
    }
    return total;
}

size_t meau_read_s32(meau_dec *d, int32_t *out, size_t frames)
{
    static double tmp[1024];
    size_t total = 0;
    uint32_t nch;
    if (!d) return 0;
    nch = d->info.n_channels;
    while (total < frames) {
        size_t n = frames - total, got, i;
        if (n > 1024 / nch) n = 1024 / nch;
        got = meau_read_f64(d, tmp, n);
        for (i = 0; i < got * nch; i++) {
            double v = tmp[i] * 2147483648.0;
            if (v > 2147483647.0) v = 2147483647.0;
            if (v < -2147483648.0) v = -2147483648.0;
            out[total * nch + i] =
                (int32_t)(long)(v >= 0 ? v + 0.5 : v - 0.5);
        }
        total += got;
        if (got == 0) break;
    }
    return total;
}

/* ---------------- open / close / info ---------------- */

meau_dec *meau_open_mem(const uint8_t *buf, size_t len)
{
    meau_dec *d;
    size_t base = 0, i;
    if (!buf || len < 16) { serr("too short"); return NULL; }
    if (memcmp(buf, MEAU_MAGIC, MEAU_MAGIC_LEN) != 0) {
        for (i = 0; i + 8 <= len; i++)
            if (memcmp(buf + i, MEAU_MAGIC, MEAU_MAGIC_LEN) == 0) break;
        if (i + 8 > len) { serr("no magic"); return NULL; }
        base = i;
    }
    meau_tables_init();
    d = (meau_dec *)calloc(1, sizeof(*d));
    if (!d) { serr("out of memory"); return NULL; }
    d->mem = buf;
    d->len = len;
    d->map_fd = -1;
    d->k = meau_pick_kern();

    d->tag_ok = meau_ape_locate(buf, len, &d->tag);
    if (d->tag_ok && meau_tag_items(d) != 0) { meau_close(d); return NULL; }

    if (meau_scan_at(d, base) != 0) { meau_close(d); return NULL; }

    if (d->info.total_samples) {
        d->info.n_samples = d->info.total_samples;
    } else {
        uint64_t est = 0, i2;
        for (i2 = 0; i2 < d->n_fr; i2++) {
            uint64_t end = (d->fr[i2].block_start + d->fr[i2].blocks) *
                           MEAU_BLOCK;
            if (end > est) est = end;
        }
        d->info.n_samples = (est > d->info.skip_samples)
                                ? est - d->info.skip_samples : 0;
    }
    /* skip_samples counts stream-side filterbank output; it can exceed the
     * declared user length on very short streams.  Clamp only against the
     * samples the stream can actually synthesize, never against
     * n_samples (SPEC 11: output is stream[skip .. skip+total)). */
    {
        uint64_t est = 0, i2;
        for (i2 = 0; i2 < d->n_fr; i2++) {
            uint64_t end = (d->fr[i2].block_start + d->fr[i2].blocks) *
                           MEAU_BLOCK;
            if (end > est) est = end;
        }
        if (d->info.skip_samples > est)
            d->info.skip_samples = (uint32_t)est;
    }

    d->info.tagged = d->tag_ok ? 1 : 0;
    d->info.seekable = (d->n_sk > 0 || d->n_fr > 0) ? 1 : 0;

    reset_run(d, 0, d->info.skip_samples);
    d->abs_out = 0;
    return d;
}

meau_dec *meau_open_file(const char *path)
{
    uint8_t *buf;
    size_t len;
    meau_dec *d;
    if (load_file(path, &buf, &len) != 0) return NULL;
    d = meau_open_mem(buf, len);
    if (!d) { free(buf); return NULL; }
    d->map = buf;
    return d;
}

void meau_close(meau_dec *d)
{
    if (!d) return;
    free(d->fr);
    free(d->sk);
    free(d->items);
    free(d->mode);
    free(d->b_n);
    free(d->b_sf);
    free(d->b_k);
    free(d->qbuf);
    free(d->gmap);
    free(d->S);
    free(d->Srow);
    free(d->win);
    free(d->msflag);
    free(d->map);
    free(d);
}

int meau_get_info(const meau_dec *d, meau_info *info)
{
    if (!d || !info) return -1;
    *info = d->info;
    return 0;
}

uint64_t meau_tell(const meau_dec *d) { return d ? d->abs_out : 0; }
uint64_t meau_errors(const meau_dec *d) { return d ? d->errors : 0; }

uint32_t meau_frame_count(const meau_dec *d) { return d ? d->n_fr : 0; }
uint32_t meau_frame_cursor(const meau_dec *d) { return d ? d->cur_fr : 0; }

int meau_frame_info(const meau_dec *d, uint32_t idx, uint32_t *bytes, uint32_t *blocks)
{
    int type;
    const uint8_t *pl;
    size_t plen, next, off, limit;
    if (!d || idx >= d->n_fr) return -1;
    limit = d->tag_ok ? (size_t)(d->tag.base - d->mem) : d->len;
    off = (size_t)d->fr[idx].off;
    if (packet_at(d->mem, off, limit, &type, &pl, &plen, &next) != 1) return -1;
    if (bytes) *bytes = (uint32_t)(next - off);
    if (blocks) *blocks = d->fr[idx].blocks;
    return 0;
}

int meau_default_bits(const meau_dec *d)
{
    if (!d) return 24;
    if (d->info.source_bits == 8 || d->info.source_bits == 16 ||
        d->info.source_bits == 24)
        return d->info.source_bits;
    return 24;
}

int meau_tag_count(const meau_dec *d)
{
    return d ? d->n_items : 0;
}

int meau_tag_item(const meau_dec *d, int index, const char **key,
                  const char **value, size_t *value_len, int *kind)
{
    if (!d || index < 0 || index >= d->n_items) return 0;
    if (key) *key = d->items[index].key;
    if (value) *value = (const char *)d->items[index].val;
    if (value_len) *value_len = d->items[index].vlen;
    if (kind) *kind = d->items[index].kind;
    return 1;
}
