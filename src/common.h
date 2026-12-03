/* common.h -- libmeau internals. */
#ifndef MEAU_COMMON_H
#define MEAU_COMMON_H

#include "meau.h"

#include <stdint.h>
#include <stddef.h>

#define MEAU_MAGIC     "\x89MEA\r\n\x1a\n"
#define MEAU_MAGIC_LEN 8

/* Thread-local storage qualifier (used for the per-thread open-error text). */
#if defined(_MSC_VER)
#define MEAU_TLS __declspec(thread)
#elif defined(__GNUC__)
#define MEAU_TLS __thread
#else
#define MEAU_TLS _Thread_local
#endif

/* MEA bitstream version carried in CONFIG (not the library version, see
 * MEAU_VERSION_* in meau.h). */
#define MEA_BITSTREAM_VERSION 2

#define MEAU_PT_CONFIG 0x01
#define MEAU_PT_META   0x02
#define MEAU_PT_SEEK   0x03
#define MEAU_PT_END    0x04
#define MEAU_PT_FRAME  0x10

#define MEAU_NB_MAX     128
#define MEAU_NSUB       32
#define MEAU_BLOCK      32
#define MEAU_BLOCKS_MAX 65536
#define MEAU_SF_BITS    6
#define MEAU_SF_MAX     62
#define MEAU_GAIN_MAX   127
#define MEAU_NMIN       2
#define MEAU_NMAX       15
#define MEAU_RICE_ESC   16

#define MEAU_SILENT 0
#define MEAU_CODED  1
#define MEAU_NOISE  2

#define MEAU_LEAF        0
#define MEAU_SPLIT_BAND  1
#define MEAU_SPLIT_TIME  2
#define MEAU_SPLIT_BOTH  3

#define MEAU_SYN_WIN 1024

/* parse arrays are capped at nbands*blocks <= this many cells */
#define MEAU_CELL_CAP ((uint64_t)4 * 1024 * 1024)
#define MEAU_MAX_PACKET (4u * 1024u * 1024u)

typedef struct {
    const char *key;
    const uint8_t *val;
    uint32_t vlen;
    int kind;
    int read_only;
} meau_tag_ent;

typedef struct {
    const uint8_t *base;
    uint32_t items_off;
    uint32_t n_items;
    uint32_t total_len;
} meau_tag_raw;

typedef struct {
    uint64_t off;
    uint64_t block_start;
    uint32_t blocks;
} meau_frame_ent;

typedef struct {
    uint64_t block;
    uint64_t off;
} meau_seek_ent;

struct meau_dec {
    const uint8_t *mem;
    size_t len;
    int map_fd;
    uint8_t *map;
    size_t map_len;

    meau_info info;

    meau_frame_ent *fr;
    uint32_t n_fr, fr_cap;
    meau_seek_ent *sk;
    uint32_t n_sk;

    int has_end, ended;
    int tag_ok;
    meau_tag_raw tag;
    meau_tag_ent *items;
    int n_items;

    uint64_t errors;

    /* scratch (frame sized) */
    uint8_t *mode;        /* [nb] */
    int16_t *b_n, *b_sf, *b_k;   /* [nb] */
    int32_t *qbuf;        /* [nb * T] */
    int8_t  *gmap;        /* [nb * T] */
    uint8_t *msflag;      /* [nb] */
    uint8_t ms_present;
    double *S;            /* nch * NSUB * T */
    double *Srow;         /* [32] temp */
    double pcm[MEAU_BLOCK * MEAU_MAX_CHANNELS];
    double *win;          /* nch * MEAU_SYN_WIN */
    int     win_nch;      /* channels win was allocated for */

    uint32_t nb, T;
    uint32_t nb_cap, T_cap;
    uint32_t cur_fr;
    uint32_t blk_in_fr, blk_pos;
    uint64_t abs_block, block_seen;

    uint64_t seen;
    uint64_t abs_out;
    uint64_t n_blocks_run;
    uint32_t skip_cur;
    uint64_t window_end;
    uint32_t end_fr_idx;
    uint64_t config_total;
    int seek_run;
    int eos, aborted;

    const struct meau_kern *k;
};

/* prims */
extern double meau_scale_table[128];
extern double meau_s3[128];
extern double meau_inv_p2[MEAU_NMAX + 1];
extern double meau_m2t[MEAU_NMAX + 1];
extern double meau_multt[MEAU_NMAX + 1];
extern double meau_coeff[512];
extern double meau_ct[32][64];

void meau_tables_init(void);
uint16_t meau_crc16(const uint8_t *d, size_t n);
uint32_t meau_crc32(const uint8_t *d, size_t n);
uint32_t meau_lowbias32(uint32_t x);

/* kernels */
typedef struct meau_kern {
    void (*synth)(double *win, const double *row, double *out, int ch, int nch);
    void (*dequant)(const int32_t *q, uint32_t T, double *dst, int n, int sf);
    void (*noise)(double *dst, const int8_t *g, uint32_t T, uint32_t babs0,
                  int ch, int band);
} meau_kern;

extern const meau_kern meau_kern_scalar;
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
extern const meau_kern meau_kern_sse2;
extern const meau_kern meau_kern_avx2;
extern const meau_kern meau_kern_avx512;
#endif
const meau_kern *meau_pick_kern(void);

/* br.h reader */
#include "br.h"

int meau_scan_at(meau_dec *d, size_t base);
int ensure_scratch(meau_dec *d, uint32_t nb, uint32_t T);
int meau_decode_run(meau_dec *d);
int meau_ape_locate(const uint8_t *mem, size_t len, meau_tag_raw *t);
int meau_tag_items(meau_dec *d);
int meau_parse_config(meau_info *info, const uint8_t *pl, size_t len);
int meau_parse_frame(meau_dec *d, const uint8_t *pl, size_t len,
                     uint64_t *position);

#endif
