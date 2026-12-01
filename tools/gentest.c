/* gentest.c -- randomised valid MEA v2 stream generator (difftest oracle).
 * Uses the reference writers so that syntax matches the reference exactly.
 */
#include "mea_common.h"
#include "mea_frame.h"
#include "mea_pack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t rs = 1;
static uint32_t rnd(void)
{
    rs ^= rs << 13;
    rs ^= rs >> 7;
    rs ^= rs << 17;
    return (uint32_t)(rs >> 16);
}
static int rr(int lo, int hi) { return lo + (int)(rnd() % (uint32_t)(hi - lo + 1)); }
static int envint(const char *n, int d) { const char *v = getenv(n); return v && *v ? atoi(v) : d; }

int main(int argc, char **argv)
{
    FILE *f;
    uint8_t pl[4096], fr[262144];
    int ne, types[4], i, nf;
    uint64_t total_blocks = 0;
    uint64_t seek_blocks[4096], seek_offs[4096];
    size_t n_seek = 0;
    int default_blocks, n_max = 15, skip = 481;
    size_t n;

    if (argc < 3) {
        fprintf(stderr, "usage: gentest SEED OUT.mea\n");
        return 2;
    }
    rs = (uint64_t)atoll(argv[1]) | 1ull;
    f = fopen(argv[2], "wb");
    if (!f) return 2;

    fwrite(mea_magic, 1, MEA_MAGIC_LEN, f);

    ne = rr(1, 2);
    types[0] = rr(0, 1);
    for (i = 1; i < ne; i++) types[i] = rr(0, 1);
    default_blocks = rr(1, 16);
    nf = rr(1, 40);
    skip = envint("GEN_SKIP", skip);
    nf = envint("GEN_NF", nf);
    int only_coded = getenv("GEN_CODED") != NULL;
    int only_noise = getenv("GEN_NOISE") != NULL;
    int no_uniform = getenv("GEN_NOUNI") != NULL;
    int mode_force = envint("GEN_MODE", -1);
    int uniform_force = envint("GEN_UNI", -1);

    n = mea_config_build(pl, sizeof pl, 44100, types, ne, 0,
                         default_blocks, n_max, 16, 2, 0, 0, (uint32_t)skip,
                         0, 16);
    if (n == 0 || mea_packet_write(f, MEA_PT_CONFIG, pl, n) < 0) return 2;

    for (i = 0; i < nf; i++) {
        mea_frame fr0;
        int nb = (rr(0, 20) == 0) ? 0 : rr(1, 60);
        int blocks = (rr(0, 3) == 0) ? default_blocks : rr(1, 16);
        int uniform = (!no_uniform && !only_coded && !only_noise && rr(0, 4) == 0);
        if (only_noise) uniform = 1;
        if (envint("GEN_NB", -1) >= 0) nb = envint("GEN_NB", -1);
        if (envint("GEN_BLOCKS", -1) >= 0) blocks = envint("GEN_BLOCKS", -1);
        if (uniform_force >= 0) uniform = uniform_force;
        int e, c, b;
        uint64_t block_start = total_blocks;
        mea_frame_init(&fr0);
        if (n_seek % 1ull == 0 && n_seek < sizeof(seek_blocks)/sizeof(seek_blocks[0])) {
            seek_blocks[n_seek] = block_start;
            seek_offs[n_seek] = (uint64_t)ftell(f);
            n_seek++;
        }
        fr0.has_position = 0;
        fr0.blocks = blocks;
        fr0.nbands = nb;
        fr0.has_reservoir = (rr(0, 3) == 0);
        fr0.reservoir = rr(-100, 100);
        if (envint("GEN_HR", -1) >= 0) fr0.has_reservoir = envint("GEN_HR", -1);
        if (envint("GEN_RES", -9999) > -9999) fr0.reservoir = envint("GEN_RES", -9999);
        fr0.uniform_noise = uniform;
        if (mea_frame_alloc(&fr0, ne, nb, blocks, types) != MEA_OK) return 2;

        for (e = 0; e < ne; e++) {
            mea_element *el = &fr0.elements[e];
            if (el->cpe) el->ms_present = 0;
            for (c = 0; c < el->nch; c++) {
                mea_channel *ch = &el->ch[c];
                if (nb == 0) continue;
                if (uniform) {
                    mea_noise_run *run = &ch->noise[0];
                    int k;
                    run->run_band = 0;
                    run->run_len = nb;
                    run->role = rr(0, 1);
                    run->gains = (int *)malloc((size_t)nb * blocks * sizeof(int));
                    if (!run->gains) return 2;
                    for (k = 0; k < nb * blocks; k++) {
                        int gv = envint("GEN_GAIN", 0x7fffffff);
                        run->gains[k] = (gv == 0x7fffffff) ? rr(0, 127) : gv;
                    }
                    ch->n_noise = 1;
                    for (b = 0; b < nb; b++) ch->modes[b] = MEA_NOISE;
                    continue;
                }
                /* random mode sequence */
                {
                    b = 0;
                    while (b < nb) {
                        int m, len;
                        if (only_coded) m = (b == 0) ? 1 : ((rnd()&1)?1:0);
                        else if (b == 0) m = rr(0, 2);
                        else {
                            int lo = (ch->modes[b-1] == 0) ? 1 : 0;
                            int hi = (ch->modes[b-1] == 2) ? 1 : 2;
                            m = rr(0, 1) ? hi : lo;
                        }
                        len = rr(1, nb - b);
                        for (; b < nb && len > 0; b++, len--) ch->modes[b] = m;
                    }
                }
                if (mode_force >= 0)
                    for (b = 0; b < nb; b++) ch->modes[b] = (uint8_t)mode_force;
                {
                    char mname[32];
                    const char *modes;
                    snprintf(mname, sizeof mname, "GEN_MODES%d", c);
                    modes = getenv(mname);
                    if (!modes) modes = getenv("GEN_MODES");
                    if (modes) {
                        for (b = 0; modes[b] && b < nb; b++)
                            ch->modes[b] = (uint8_t)(modes[b] - '0');
                    }
                }
                /* coded bands */
                for (b = 0; b < nb; b++) {
                    mea_band *bd = &ch->bands[b];
                    if (ch->modes[b] != MEA_CODED) continue;
                    bd->n = envint("GEN_N", -1);
                    if (bd->n < 0) bd->n = rr(2, n_max);
                    bd->sf = envint("GEN_SF", -1);
                    if (bd->sf < 0) bd->sf = rr(0, 62);
                    bd->rice = envint("GEN_RICE", -2);
                    if (bd->rice == -2) {
                        if (rr(0, 1)) {
                            bd->rice = -1;
                        } else {
                            bd->rice = rr(0, bd->n);
                        }
                    }
                    for (int t = 0; t < blocks; t++) {
                        int lim = 1 << (bd->n - 1);
                        int qv = envint("GEN_Q", 0x7fffffff);
                        bd->q[t] = (qv == 0x7fffffff) ? rr(-lim, lim - 1) : qv;
                    }
                }
                /* noise runs */
                {
                    int nr = 0, j = 0;
                    while (j < nb) {
                        if (ch->modes[j] == MEA_NOISE) {
                            mea_noise_run *run;
                            int k, j2 = j;
                            while (j2 < nb && ch->modes[j2] == MEA_NOISE) j2++;
                            run = &ch->noise[nr++];
                            run->run_band = j;
                            run->run_len = j2 - j;
                            run->role = rr(0, 1);
                            run->gains = (int *)malloc(
                                (size_t)(j2 - j) * blocks * sizeof(int));
                            if (!run->gains) return 2;
                            for (k = 0; k < (j2 - j) * blocks; k++) {
                                int gv = envint("GEN_GAIN", 0x7fffffff);
                                run->gains[k] = (gv == 0x7fffffff) ? rr(0, 127) : gv;
                            }
                            j = j2;
                        } else j++;
                    }
                    ch->n_noise = nr;
                }
            }
        }
        {
            int len = mea_frame_write(&fr0, default_blocks, fr, sizeof fr);
            if (len < 0) { fprintf(stderr, "frame_write fail\n"); return 2; }
            if (mea_packet_write(f, MEA_PT_FRAME, fr, (size_t)len) < 0) return 2;
        }
        total_blocks += (uint64_t)blocks;
        mea_frame_free(&fr0);
    }

    if (n_seek > 1) {
        n = mea_seek_build(pl, sizeof pl, seek_blocks, seek_offs, n_seek);
        if (n && mea_packet_write(f, MEA_PT_SEEK, pl, n) < 0) return 2;
    }
    {
        uint64_t total = total_blocks * 32ull - (uint64_t)skip;
        n = mea_end_build(pl, sizeof pl, total, 0);
        if (n == 0 || mea_packet_write(f, MEA_PT_END, pl, n) < 0) return 2;
    }
    fclose(f);
    return 0;
}
