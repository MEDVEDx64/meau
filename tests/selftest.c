/* selftest.c -- Appendix A known-answer tests. */
#include "../src/common.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails = 0;

#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (!(cond)) {                                                     \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                    \
            printf(__VA_ARGS__);                                           \
            printf("\n");                                                  \
            fails++;                                                       \
        }                                                                  \
    } while (0)

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static size_t unhex(const char *s, uint8_t *out, size_t cap)
{
    size_t n = 0;
    while (s[0] && s[1]) {
        out[n++] = (uint8_t)((hexval(s[0]) << 4) | hexval(s[1]));
        s += 2;
        if (n >= cap) break;
    }
    return n;
}

/* feed a bit string like "0010..." into br */
static void bits_into(meau_br *r, const char *bits)
{
    static uint8_t buf[64];
    size_t n = 0;
    int cur = 0, nbits = 0;
    const char *p;
    memset(buf, 0, sizeof buf);
    for (p = bits; *p; p++) {
        if (*p == '1') cur |= 1 << (7 - nbits);
        nbits++;
        if (nbits == 8) { buf[n++] = (uint8_t)cur; cur = 0; nbits = 0; }
    }
    if (nbits) buf[n++] = (uint8_t)cur;
    meau_br_init(r, buf, n);
}

static void test_prims(void)
{
    static const char msg[] = "123456789";
    printf("A.0 primitives\n");
    CHECK(meau_crc16((const uint8_t *)msg, 9) == 0x29B1,
          "crc16 got %04X", meau_crc16((const uint8_t *)msg, 9));
    CHECK(meau_crc32((const uint8_t *)msg, 9) == 0xCBF43926u,
          "crc32 got %08X", meau_crc32((const uint8_t *)msg, 9));

    {
        struct { uint64_t v; const char *bits; } ue[] = {
            {0, "1"}, {1, "010"}, {2, "011"}, {3, "00100"}, {4, "00101"}
        };
        size_t i;
        for (i = 0; i < sizeof ue / sizeof ue[0]; i++) {
            meau_br r;
            bits_into(&r, ue[i].bits);
            CHECK(meau_br_get_ue64(&r) == ue[i].v && !r.err,
                  "ue(%llu) bits %s", (unsigned long long)ue[i].v, ue[i].bits);
        }
        {
            struct { int64_t v; const char *bits; } se[] = {
                {0, "1"}, {1, "010"}, {-1, "011"}, {2, "00100"}, {-2, "00101"}
            };
            for (i = 0; i < sizeof se / sizeof se[0]; i++) {
                meau_br r;
                bits_into(&r, se[i].bits);
                CHECK(meau_br_get_se64(&r) == se[i].v && !r.err,
                      "se(%lld) bits %s", (long long)se[i].v, se[i].bits);
            }
        }
    }

    meau_tables_init();
    CHECK(meau_scale_table[0] == 2.0, "scale(0)=%g", meau_scale_table[0]);
    CHECK(meau_scale_table[3] == 1.0, "scale(3)=%g", meau_scale_table[3]);
    CHECK(fabs(meau_scale_table[63] / 9.536743164e-07 - 1.0) < 1e-6,
          "scale(63)=%.12g", meau_scale_table[63]);
    CHECK(fabs(meau_scale_table[127] / 3.609332116e-13 - 1.0) < 1e-6,
          "scale(127)=%.12g", meau_scale_table[127]);

    {
        struct { uint32_t babs; int ch, band; double unit; } nu[] = {
            {0, 0, 0, 0.362777822},
            {0, 0, 1, 0.446967576},
            {1, 0, 0, 0.111062989},
            {12345, 1, 7, 0.032557108},
            {4294967295u, 3, 31, -0.735388644}
        };
        size_t i;
        for (i = 0; i < sizeof nu / sizeof nu[0]; i++) {
            double add = (double)(((uint32_t)(nu[i].ch & 0xFF) << 24) |
                                  ((uint32_t)(nu[i].band & 0xFF) << 8));
            uint32_t x = meau_lowbias32(nu[i].babs ^ 0x9E3779B9u);
            double unit;
            x = meau_lowbias32(x + (uint32_t)add);
            unit = -1.0 + (double)x * (2.0 / 4294967296.0);
            CHECK(fabs(unit - nu[i].unit) < 1e-9,
                  "noise_unit(%u,%d,%d) got %.9f want %.9f",
                  nu[i].babs, nu[i].ch, nu[i].band, unit, nu[i].unit);
        }
    }
}

static void test_frame_a1(void)
{
    uint8_t packet[16];
    uint8_t *pl;
    size_t plen;
    meau_dec *d;
    uint64_t position = 999;
    uint32_t i;
    int16_t *bn, *bsf, *bk;

    printf("A.1 mixed frame\n");
    plen = unhex("4dea1009c0a2aa9bcb6a8823c08063", packet, sizeof packet);
    CHECK(plen == 15, "packet hex len %zu", plen);
    {
        uint16_t got = (uint16_t)((packet[13] << 8) | packet[14]);
        CHECK(got == meau_crc16(packet + 2, 11), "A.1 crc16 %04X", got);
    }
    pl = packet + 4;
    plen = 9;

    d = (meau_dec *)calloc(1, sizeof(*d));
    d->info.n_elements = 1;
    d->info.element_type[0] = 0;
    d->info.n_channels = 1;
    d->info.default_blocks = 2;
    d->info.n_max = 15;
    d->k = meau_pick_kern();
    CHECK(meau_parse_frame(d, pl, plen, &position) == 2, "parse -> blocks");
    CHECK(d->T == 2, "T=%u", d->T);
    CHECK(d->nb == 4, "nb=%u", d->nb);
    CHECK(d->mode[0] == MEAU_CODED && d->mode[1] == MEAU_CODED &&
          d->mode[2] == MEAU_NOISE && d->mode[3] == MEAU_NOISE,
          "modes %d %d %d %d", d->mode[0], d->mode[1], d->mode[2], d->mode[3]);

    bn = d->b_n;
    bsf = d->b_sf;
    bk = d->b_k;
    CHECK(bn[0] == 4 && bsf[0] == 30 && bk[0] == -1,
          "band0 n=%d sf=%d k=%d", bn[0], bsf[0], bk[0]);
    CHECK(bn[1] == 4 && bsf[1] == 31 && bk[1] == 2,
          "band1 n=%d sf=%d k=%d", bn[1], bsf[1], bk[1]);
    CHECK(d->qbuf[0] == 3 && d->qbuf[1] == -2,
          "band0 q=[%d,%d]", d->qbuf[0], d->qbuf[1]);
    CHECK(d->qbuf[2] == 0 && d->qbuf[3] == 1,
          "band1 q=[%d,%d]", d->qbuf[2], d->qbuf[3]);
    for (i = 2; i < 4; i++)   /* noise tree covers bands 2-3 only */
        CHECK(d->gmap[i * 2] == 60 && d->gmap[i * 2 + 1] == 60,
              "gain band%u", i);

    /* A.1 decoded values (SPEC 8.4.2 reconstruction + 9.2 noise). */
    {
        double v0, v1, n2, n3;
        double row[2];
        d->S = d->S ? d->S
                    : (double *)calloc((size_t)d->info.n_channels * MEAU_NSUB * 2,
                                       sizeof(double));
        CHECK(d->S != NULL, "A.1 S alloc");
        d->k->dequant(d->qbuf + 0 * 2, 2, row, bn[0], bsf[0]);
        v0 = row[0]; v1 = row[1];
        CHECK(fabs(v0 - 0.0010416666666666667) < 1e-18,
              "A.1 band0[0]=%.17g", v0);
        CHECK(fabs(v1 - -0.00026041666666666666) < 1e-18,
              "A.1 band0[1]=%.17g", v1);
        d->k->dequant(d->qbuf + 1 * 2, 2, row, bn[1], bsf[1]);
        CHECK(fabs(row[0] - 0.00020669284530835933) < 1e-18,
              "A.1 band1[0]=%.17g", row[0]);
        CHECK(fabs(row[1] - 0.00041338569061671865) < 1e-18,
              "A.1 band1[1]=%.17g", row[1]);
        d->k->noise(d->S, d->gmap + 2 * 2, 2, 0, 0, 2);
        n2 = d->S[0];
        n3 = d->S[1];   /* band 3 filled below */
        CHECK(fabs(n2 - -1.927627e-06) < 1e-12, "A.1 band2 blk0=%.9g", n2);
        CHECK(fabs(n3 - 1.667252e-06) < 1e-12, "A.1 band2 blk1=%.9g", n3);
        d->k->noise(d->S, d->gmap + 3 * 2, 2, 0, 0, 3);
        CHECK(fabs(d->S[0] - -5.687950e-09) < 1e-15,
              "A.1 band3 blk0=%.9g", d->S[0]);
    }
    meau_close(d);
}

static meau_dec *dec_for(int nch)
{
    meau_dec *d = (meau_dec *)calloc(1, sizeof(*d));
    d->info.n_elements = 1;
    d->info.element_type[0] = (uint8_t)(nch == 2 ? 1 : 0);
    d->info.n_channels = (uint32_t)nch;
    d->info.default_blocks = 12;
    d->info.n_max = 15;
    d->k = meau_pick_kern();
    return d;
}

static void test_a2_silent(void)
{
    uint8_t packet[16];
    size_t plen;
    meau_dec *d = dec_for(1);
    uint64_t position = 777;

    printf("A.2 silent frame\n");
    plen = unhex("4dea10020080608f", packet, sizeof packet);
    CHECK(plen == 8, "A.2 packet len %zu", plen);
    {
        uint16_t got = (uint16_t)((packet[6] << 8) | packet[7]);
        CHECK(got == meau_crc16(packet + 2, 4), "A.2 crc16 %04X", got);
    }
    CHECK(meau_parse_frame(d, packet + 4, 2, &position) == 12,
          "A.2 parse blocks (default T)");
    CHECK(d->nb == 0, "A.2 nb=%u", d->nb);
    meau_close(d);
}

static void check_uniform(const char *name, const char *hex,
                          size_t hex_expect, int nch, uint32_t T, uint32_t nb,
                          int role_want, int gain_want)
{
    uint8_t packet[64];
    size_t plen;
    meau_dec *d = dec_for(nch);
    uint64_t position = 0;
    uint32_t b, t;
    int ok = 1;

    plen = unhex(hex, packet, sizeof packet);
    CHECK(plen == hex_expect, "%s packet len %zu", name, plen);
    CHECK(meau_parse_frame(d, packet + 4, plen - 6, &position) == (int)T,
          "%s parse -> T", name);
    CHECK(d->T == T && d->nb == nb, "%s T=%u nb=%u", name, d->T, d->nb);
    for (b = 0; b < nb && ok; b++) {
        const int8_t *g = d->gmap + (size_t)b * T;
        for (t = 0; t < T; t++)
            if (g[t] != gain_want) { ok = 0; break; }
        for (t = 0; t < (uint32_t)nch; t++)
            if (d->mode[(size_t)t * nb + b] != MEAU_NOISE) ok = 0;
    }
    CHECK(ok, "%s gmap/modes", name);
    (void)role_want;
    meau_close(d);
}

static void test_a345(void)
{
    printf("A.3 uniform noise 32x12\n");
    check_uniform("A.3", "4dea100410043800d6c9", 10, 1, 12, 32, 1, 64);

    printf("A.4 time-nested noise 32x8\n");
    /* SPLIT_TIME: 4 blocks @ 60 then 4 @ 45, every band. */
    {
        uint8_t packet[64];
        size_t plen;
        meau_dec *d = dec_for(1);
        uint64_t position = 0;
        uint32_t b, t;
        int ok = 1;
        plen = unhex("4dea10075010086f281f00cfbc", packet, sizeof packet);
        CHECK(plen == 13, "A.4 packet len %zu", plen);
        CHECK(meau_parse_frame(d, packet + 4, plen - 6, &position) == 8,
              "A.4 parse");
        CHECK(d->T == 8 && d->nb == 32, "A.4 T=%u nb=%u", d->T, d->nb);
        for (b = 0; b < 32 && ok; b++) {
            const int8_t *g = d->gmap + (size_t)b * 8;
            for (t = 0; t < 4; t++)
                if (g[t] != 60) { ok = 0; break; }
            for (t = 4; t < 8; t++)
                if (g[t] != 45) { ok = 0; break; }
        }
        CHECK(ok, "A.4 gains 60/45 split");
        meau_close(d);
    }

    printf("A.5 band+time split 32x12\n");
    /* quadrants: (b<16,t<6)=50 (b>=16,t<6)=55 (b<16,t>=6)=60 (b>=16,t>=6)=65 */
    {
        uint8_t payload[16];
        meau_dec *d = dec_for(1);
        uint64_t position = 0;
        uint32_t b, t;
        int ok = 1;
        unhex("1004265c140500f0", payload, sizeof payload);
        CHECK(meau_parse_frame(d, payload, 8, &position) == 12,
              "A.5 parse");
        CHECK(d->T == 12 && d->nb == 32, "A.5 T=%u nb=%u", d->T, d->nb);
        for (b = 0; b < 32 && ok; b++)
            for (t = 0; t < 12; t++) {
                int want = (b < 16 ? (t < 6 ? 50 : 60)
                                   : (t < 6 ? 55 : 65));
                if (d->gmap[(size_t)b * 12 + t] != want) {
                    printf("  b=%u t=%u got=%d want=%d\n", b, t,
                           d->gmap[(size_t)b * 12 + t], want);
                    ok = 0; break;
                }
            }
        CHECK(ok, "A.5 quadrant gains");
        meau_close(d);
    }
}

static void test_a6_config(void)
{
    uint8_t packet[64];
    size_t plen;
    meau_info info;

    printf("A.6 CONFIG 48 kHz stereo 24-bit\n");
    plen = unhex("4dea0123020000000000bb80010100030c0f18020100000000000186a0"
                 "000001e1000000000010580e23d2", packet, sizeof packet);
    CHECK(plen == 43, "A.6 packet len %zu", plen);
    CHECK(meau_crc32(packet + 2, plen - 6) ==
          (((uint32_t)packet[plen - 4] << 24) | ((uint32_t)packet[plen - 3] << 16) |
           ((uint32_t)packet[plen - 2] << 8) | (uint32_t)packet[plen - 1]),
          "A.6 crc32");
    CHECK(meau_parse_config(&info, packet + 4, 35) == 0, "A.6 parse");
    CHECK(info.version == 2, "A.6 version=%u", info.version);
    CHECK(info.sample_rate == 48000, "A.6 rate=%u", info.sample_rate);
    CHECK(info.n_elements == 1 && info.element_type[0] == 1,
          "A.6 elements");
    CHECK(info.n_channels == 2, "A.6 nch=%u", info.n_channels);
    CHECK(info.layout == 0x0003, "A.6 layout=%u", info.layout);
    CHECK(info.default_blocks == 12, "A.6 blocks=%u", info.default_blocks);
    CHECK(info.n_max == 15, "A.6 n_max=%u", info.n_max);
    CHECK(info.source_bits == 24, "A.6 source_bits=%u", info.source_bits);
    CHECK(info.source_flags == 0x02, "A.6 source_flags=%u", info.source_flags);
    CHECK(info.index_group == 1, "A.6 index_group=%u", info.index_group);
    CHECK(info.total_samples == 100000, "A.6 total=%llu",
          (unsigned long long)info.total_samples);
    CHECK(info.skip_samples == 481, "A.6 skip=%u", info.skip_samples);
    CHECK(info.nominal_bitrate == 0, "A.6 bitrate");
    CHECK(info.preroll_blocks == 16, "A.6 preroll=%u", info.preroll_blocks);
}

static void test_a7_a8(void)
{
    /* CONFIG + SEEK + END in one stream; check the scan pass. */
    static const char *cfg_hex =
        "4dea0123020000000000bb80010100030c0f18020100000000000186a0"
        "000001e1000000000010580e23d2";
    const char *seek_hex = "4dea030d030036e8079a9601a01fc0a8043d505065";
    const char *end_hex  = "4dea041000000000000186a0000000000000303935901ba7";
    uint8_t buf[512];
    size_t o = 0, cl, sl, el;
    meau_dec *d;

    printf("A.7 SEEK / A.8 END\n");
    meau_tables_init();
    memcpy(buf, MEAU_MAGIC, MEAU_MAGIC_LEN);
    o = MEAU_MAGIC_LEN;
    cl = unhex(cfg_hex, buf + o, sizeof buf - o);  o += cl;
    sl = unhex(seek_hex, buf + o, sizeof buf - o); o += sl;
    el = unhex(end_hex, buf + o, sizeof buf - o);  o += el;

    d = meau_open_mem(buf, o);
    CHECK(d != NULL, "A.7/8 open: %s", meau_open_error());
    if (d) {
        CHECK(d->info.total_samples == 100000, "A.8 END total=%llu",
              (unsigned long long)d->info.total_samples);
        CHECK(d->has_end, "A.8 has_end");
        CHECK(d->n_sk == 3, "A.7 entries=%u", d->n_sk);
        if (d->n_sk == 3) {
            CHECK(d->sk[0].block == 0 && d->sk[0].off == 54,
                  "A.7 [0]=(%llu,%llu)",
                  (unsigned long long)d->sk[0].block,
                  (unsigned long long)d->sk[0].off);
            CHECK(d->sk[1].block == 1000 && d->sk[1].off == 19280,
                  "A.7 [1]=(%llu,%llu)",
                  (unsigned long long)d->sk[1].block,
                  (unsigned long long)d->sk[1].off);
            CHECK(d->sk[2].block == 5000 && d->sk[2].off == 90000,
                  "A.7 [2]=(%llu,%llu)",
                  (unsigned long long)d->sk[2].block,
                  (unsigned long long)d->sk[2].off);
        }
        CHECK(d->info.seekable == 1, "A.7 seekable");
        meau_close(d);
    }
}

static void test_a9_tag(void)
{
    /* SPEC 16.10 known-answer vector: two text items, header + footer. */
    static const char *cfg_hex =
        "4dea0123020000000000bb80010100030c0f18020100000000000186a0"
        "000001e1000000000010580e23d2";
    const char *tag_hex =
        "4150455441474558d00700004500000002000000000000a00000000000000000"
        "03000000000000005469746c65004d4541050000000000000041727469737400"
        "436f6465634150455441474558d0070000450000000200000000000080000000"
        "0000000000";
    const char *tag3_hex =
        "4150455441474558d00700004500000002000000000000a00000000000000000"
        "03000000000000005469746c65004d4541050000000600000041727469737400"
        "436f6465634150455441474558d0070000450000000200000000000080000000"
        "0000000000";
    uint8_t buf[512];
    size_t o, cl, tl;
    meau_dec *d;
    char hex[1024];
    size_t hx, i;

    printf("A.9 APEv2 tag (SPEC 16.10)\n");
    meau_tables_init();
    memcpy(buf, MEAU_MAGIC, MEAU_MAGIC_LEN);
    o = MEAU_MAGIC_LEN;
    cl = unhex(cfg_hex, buf + o, sizeof buf - o);
    o += cl;

    /* strip the spaces from the hex template */
    for (hx = 0, i = 0; tag_hex[i]; i++)
        if (tag_hex[i] != ' ') hex[hx++] = tag_hex[i];
    hex[hx] = 0;
    tl = unhex(hex, buf + o, sizeof buf - o);
    CHECK(tl == 101, "A.9 tag len %zu", tl);
    d = meau_open_mem(buf, o + tl);
    CHECK(d != NULL, "A.9 open: %s", meau_open_error());
    if (d) {
        CHECK(d->tag_ok, "A.9 tag located");
        CHECK(meau_tag_count(d) == 2, "A.9 items=%d", meau_tag_count(d));
        if (meau_tag_count(d) == 2) {
            const char *k, *v; size_t vl; int kind;
            CHECK(meau_tag_item(d, 0, &k, &v, &vl, &kind) &&
                  !strcmp(k, "Title") && vl == 3 &&
                  !memcmp(v, "MEA", 3) && kind == 0,
                  "A.9 Title item");
            CHECK(meau_tag_item(d, 1, &k, &v, &vl, &kind) &&
                  !strcmp(k, "Artist") && vl == 5 &&
                  !memcmp(v, "Codec", 5) && kind == 0,
                  "A.9 Artist item");
        }
        meau_close(d);
    }

    /* kind 3 (invalid) item must cause the tag to be rejected (SPEC 16.6) */
    for (hx = 0, i = 0; tag3_hex[i]; i++)
        if (tag3_hex[i] != ' ') hex[hx++] = tag3_hex[i];
    hex[hx] = 0;
    tl = unhex(hex, buf + o, sizeof buf - o);
    d = meau_open_mem(buf, o + tl);
    CHECK(d != NULL, "A.9 kind3 open");
    if (d) {
        CHECK(!d->tag_ok, "A.9 kind-3 tag rejected");
        CHECK(meau_tag_count(d) == 0, "A.9 kind-3 no items");
        meau_close(d);
    }
}

/* Byte-exact comparison against a hex template (spaces ignored). */
static int bytes_eq_hex(const uint8_t *got, size_t got_len, const char *hex)
{
    uint8_t want[1024];
    size_t n = 0, i;
    for (i = 0; hex[i]; i++) {
        if (hex[i] == ' ') continue;
        if (n >= sizeof want) return 0;
        want[n++] = (uint8_t)((hexval(hex[i]) << 4) | hexval(hex[i + 1]));
        i++;
    }
    if (n != got_len) return 0;
    return memcmp(got, want, n) == 0;
}

static void test_a10_tag_edit(void)
{
    /* SPEC 16.10 known-answer vector, now produced by the editor. */
    static const char *cfg_hex =
        "4dea0123020000000000bb80010100030c0f18020100000000000186a0"
        "000001e1000000000010580e23d2";
    static const char *want_tag =
        "4150455441474558d00700004500000002000000000000a00000000000000000"
        "03000000000000005469746c65004d4541050000000000000041727469737400"
        "436f6465634150455441474558d0070000450000000200000000000080000000"
        "0000000000";
    uint8_t buf[1024], *out = NULL, *out2 = NULL;
    size_t o, cl, out_len = 0, out2_len = 0;
    meau_tags *t;
    int rc;

    printf("A.10 tag editing\n");
    meau_tables_init();

    /* Serialise must reproduce SPEC 16.10 byte for byte. */
    t = meau_tags_new();
    CHECK(t != NULL, "A.10 tags_new");
    if (!t) return;
    CHECK(meau_tags_set_text(t, "Title", "MEA") == MEAU_TAG_OK, "A.10 set Title");
    CHECK(meau_tags_set_text(t, "Artist", "Codec") == MEAU_TAG_OK, "A.10 set Artist");
    CHECK(meau_tags_count(t) == 2, "A.10 count=%d", meau_tags_count(t));
    rc = meau_tags_serialize(t, &out, &out_len);
    CHECK(rc == MEAU_TAG_OK, "A.10 serialize rc=%d", rc);
    CHECK(out_len == 101, "A.10 serialized len %zu", out_len);
    CHECK(out && bytes_eq_hex(out, out_len, want_tag),
          "A.10 serialized bytes match SPEC 16.10");
    meau_free(out);
    out = NULL;

    /* Case-insensitive replace keeps spelling, order and adds no duplicate. */
    CHECK(meau_tags_set_text(t, "TITLE", "Changed") == MEAU_TAG_OK,
          "A.10 case-insensitive set");
    CHECK(meau_tags_count(t) == 2, "A.10 count after replace=%d",
          meau_tags_count(t));
    CHECK(meau_tags_find(t, "title") == 0, "A.10 find lower");
    {
        const char *k, *v; size_t vl; int kind;
        CHECK(meau_tags_item(t, 0, &k, &v, &vl, &kind) &&
              !strcmp(k, "Title") && vl == 7 && !memcmp(v, "Changed", 7),
              "A.10 replaced in place, spelling kept");
    }

    /* Rejections must leave the set unchanged. */
    CHECK(meau_tags_set_text(t, "X", "v") == MEAU_TAG_E_KEY, "A.10 1-char key");
    CHECK(meau_tags_set_text(t, "Bad\tKey", "v") == MEAU_TAG_E_KEY,
          "A.10 control char in key");
    CHECK(meau_tags_set_text(t, "Bad\x7FKey", "v") == MEAU_TAG_E_KEY,
          "A.10 DEL in key");
    CHECK(meau_tags_set_text(t, "MP+", "v") == MEAU_TAG_E_KEY, "A.10 reserved MP+");
    CHECK(meau_tags_set_text(t, "TAG", "v") == MEAU_TAG_E_KEY, "A.10 reserved TAG");
    CHECK(meau_tags_set_text(t, "TITLE", NULL) == MEAU_TAG_E_ARG, "A.10 NULL value");
    CHECK(meau_tags_set(t, "TITLE", MEAU_TAG_TEXT, "\xC0\x80", 2) ==
          MEAU_TAG_E_VALUE, "A.10 overlong UTF-8 rejected");
    CHECK(meau_tags_set(t, "TITLE", MEAU_TAG_TEXT, "\xED\xA0\x80", 3) ==
          MEAU_TAG_E_VALUE, "A.10 surrogate rejected");
    CHECK(meau_tags_set(t, "TITLE", MEAU_TAG_EXTERNAL, "\xFF", 1) ==
          MEAU_TAG_E_VALUE, "A.10 invalid external locator rejected");
    CHECK(meau_tags_set(t, "TITLE", 3, "v", 1) == MEAU_TAG_E_VALUE,
          "A.10 invalid kind rejected");
    CHECK(meau_tags_count(t) == 2, "A.10 count unchanged after rejects=%d",
          meau_tags_count(t));

    /* Binary values allow arbitrary bytes. */
    CHECK(meau_tags_set(t, "Cover Art (Front)", MEAU_TAG_BINARY,
                        "\x00\xFF\x00", 3) == MEAU_TAG_OK, "A.10 binary value");
    CHECK(meau_tags_count(t) == 3, "A.10 count with binary=%d",
          meau_tags_count(t));

    /* Remove is case-insensitive and reports the number removed. */
    CHECK(meau_tags_remove(t, "artist") == 1, "A.10 remove Artist");
    CHECK(meau_tags_remove(t, "ARTIST") == 0, "A.10 remove again = 0");
    CHECK(meau_tags_count(t) == 2, "A.10 count after remove=%d",
          meau_tags_count(t));

    /* Round-trip through a memory image: MEA prefix + tag. */
    memcpy(buf, MEAU_MAGIC, MEAU_MAGIC_LEN);
    o = MEAU_MAGIC_LEN;
    cl = unhex(cfg_hex, buf + o, sizeof buf - o);
    o += cl;

    /* meau_tags_replace_mem on a tagless stream appends the tag. */
    {
        meau_tags *t2 = meau_tags_new();
        uint8_t *img = NULL;
        size_t img_len = 0;
        CHECK(t2 != NULL, "A.10 t2");
        if (t2) {
            meau_tags_set_text(t2, "Title", "MEA");
            meau_tags_set_text(t2, "Artist", "Codec");
            CHECK(meau_tags_replace_mem(buf, o, t2, &img, &img_len) ==
                  MEAU_TAG_OK, "A.10 replace_mem append");
            CHECK(img_len == o + 101, "A.10 append len %zu", img_len);
            if (img_len == o + 101) {
                CHECK(!memcmp(img, buf, o), "A.10 audio prefix untouched");
                CHECK(bytes_eq_hex(img + o, 101, want_tag), "A.10 appended tag bytes");
            }
            /* Re-read and confirm it parses identically. */
            {
                int rerr = 0;
                meau_tags *back = meau_tags_read_mem(img, img_len, &rerr);
                CHECK(back != NULL, "A.10 reread rc=%d", rerr);
                if (back) {
                    CHECK(meau_tags_count(back) == 2, "A.10 reread count=%d",
                          meau_tags_count(back));
                    CHECK(meau_tags_find(back, "title") == 0,
                          "A.10 reread case-insensitive find");
                    meau_tags_free(back);
                }
            }
            /* Applying a different set replaces, not appends. */
            meau_tags_clear(t2);
            meau_tags_set_text(t2, "Title", "Only");
            CHECK(meau_tags_replace_mem(img, img_len, t2, &out2, &out2_len) ==
                  MEAU_TAG_OK, "A.10 replace_mem replace");
            if (out2_len >= o + 32) {
                CHECK(!memcmp(out2, buf, o), "A.10 replace keeps prefix");
                CHECK(bytes_eq_hex(out2 + o, out2_len - o,
                      "4150455441474558d00700003200000001000000000000a00000000000000000"
                      "04000000000000005469746c6500"
                      "4f6e6c79"
                      "4150455441474558d0070000320000000100000000000080000000"
                      "0000000000"),
                      "A.10 replace writes new tag only");
            } else {
                CHECK(0, "A.10 replace result too short: %zu", out2_len);
            }
            /* Empty set removes the tag entirely. */
            meau_tags_clear(t2);
            meau_free(out2); out2 = NULL;
            CHECK(meau_tags_replace_mem(img, img_len, t2, &out2, &out2_len) ==
                  MEAU_TAG_OK, "A.10 remove tag");
            CHECK(out2_len == o && !memcmp(out2, buf, o),
                  "A.10 tag removed, audio intact (len %zu vs %zu)",
                  out2_len, o);
            meau_free(out2); out2 = NULL;
            meau_free(img);
            meau_tags_free(t2);
        }
    }

    /* Reject a non-MEA image and a malformed existing tag. */
    {
        int rerr = 0;
        meau_tags *bad = meau_tags_read_mem((const uint8_t *)"not mea at all......",
                                            20, &rerr);
        CHECK(bad == NULL && rerr == MEAU_TAG_E_NOTMEA, "A.10 non-MEA rejected");
    }
    {
        /* A trailing APEv2 structure the decoder rejects (kind 3) must be
         * reported, never silently replaced. */
        static const char *tag3_hex =
            "4150455441474558d00700004500000002000000000000a00000000000000000"
            "03000000000000005469746c65004d4541050000000600000041727469737400"
            "436f6465634150455441474558d0070000450000000200000000000080000000"
            "0000000000";
        uint8_t img[512], *grew = NULL;
        size_t n, tlen, glen = 0;
        int rerr = 0;
        meau_tags *e;
        memcpy(img, buf, o);
        n = o;
        tlen = unhex(tag3_hex, img + n, sizeof img - n);
        e = meau_tags_read_mem(img, n + tlen, &rerr);
        CHECK(e == NULL && rerr == MEAU_TAG_E_BADTAG,
              "A.10 malformed tag rejected rc=%d", rerr);
        if (e) meau_tags_free(e);
        /* And writing must refuse rather than overwrite it. */
        {
            meau_tags *w = meau_tags_new();
            meau_tags_set_text(w, "TITLE", "x");
            CHECK(meau_tags_replace_mem(img, n + tlen, w, &grew, &glen) ==
                  MEAU_TAG_E_BADTAG, "A.10 replace refuses malformed tag");
            meau_free(grew);
            meau_tags_free(w);
        }
    }

    /* Header-less tags and ID3v1 tails must round-trip correctly. */
    {
        /* A trailing structure that is a bare header (IS_HEADER, no footer)
         * is "not a tag" per SPEC 16.3, so reading yields an empty set. */
        uint8_t img[512];
        size_t n;
        meau_tags *r;
        int rerr = 0;
        memcpy(img, buf, o);
        n = o;
        memset(img + n, 0, 32);
        memcpy(img + n, "APETAGEX", 8);
        img[n + 8] = 0xD0; img[n + 9] = 0x07;         /* version 2000 */
        img[n + 12] = 0x20;                           /* size 32 */
        img[n + 20] = 0x00; img[n + 23] = 0xA0;       /* HAS_HEADER|IS_HEADER */
        r = meau_tags_read_mem(img, n + 32, &rerr);
        CHECK(r != NULL && rerr == MEAU_TAG_OK && meau_tags_count(r) == 0,
              "A.10 bare header is not a tag (rc=%d n=%d)", rerr,
              r ? meau_tags_count(r) : -1);
        if (r) meau_tags_free(r);
    }
    /* Values are NUL-terminated for C consumers, empty values included. */
    {
        meau_tags *v = meau_tags_new();
        const char *k, *val; size_t vl; int kind;
        CHECK(meau_tags_set_text(v, "Empty", "") == MEAU_TAG_OK, "A.10 empty set");
        CHECK(meau_tags_set_text(v, "Name", "abc") == MEAU_TAG_OK, "A.10 abc set");
        CHECK(meau_tags_item(v, 0, &k, &val, &vl, &kind) && vl == 0 &&
              val != NULL && val[0] == '\0', "A.10 empty value NUL-terminated");
        CHECK(meau_tags_item(v, 1, &k, &val, &vl, &kind) && vl == 3 &&
              !strcmp(val, "abc"), "A.10 value NUL-terminated");
        /* remove_at removes exactly one item by position. */
        CHECK(meau_tags_remove_at(v, 0) == 1 && meau_tags_count(v) == 1,
              "A.10 remove_at");
        CHECK(meau_tags_remove_at(v, 5) == 0, "A.10 remove_at out of range");
        CHECK(meau_tags_item(v, 0, &k, &val, &vl, &kind) && !strcmp(k, "Name"),
              "A.10 remove_at kept the right item");
        meau_tags_free(v);
    }
    /* from_dec must mirror decoder tag items. */
    {
        uint8_t img[512], *ser = NULL;
        size_t n, sl = 0;
        meau_dec *dec;
        meau_tags *v;
        memcpy(img, buf, o);
        n = o;
        n += unhex(want_tag, img + n, sizeof img - n);
        dec = meau_open_mem(img, n);
        CHECK(dec != NULL, "A.10 from_dec open");
        if (dec) {
            v = meau_tags_from_dec(dec);
            CHECK(v != NULL && meau_tags_count(v) == 2,
                  "A.10 from_dec count");
            CHECK(v && meau_tags_find(v, "title") == 0, "A.10 from_dec find");
            if (v) {
                /* re-serialise and compare to the canonical vector */
                CHECK(meau_tags_serialize(v, &ser, &sl) == MEAU_TAG_OK &&
                      bytes_eq_hex(ser, sl, want_tag),
                      "A.10 from_dec round-trips canonically");
                meau_free(ser);
                meau_tags_free(v);
            }
            meau_close(dec);
        }
    }
    {
        /* Tag with footer only (no header): the editor must keep it that
         * way, and must still parse its item. */
        uint8_t img[512];
        size_t n, tl;
        meau_tags *r;
        int rerr = 0;
        memcpy(img, buf, o);
        n = o;
        tl = unhex("03000000000000004b657900616263"
                   "4150455441474558d00700002f00000001000000000000000000000000000000",
                   img + n, sizeof img - n);
        CHECK(tl == 47, "A.10 no-header tag len %zu", tl);
        r = meau_tags_read_mem(img, n + tl, &rerr);
        CHECK(r != NULL, "A.10 no-header read rc=%d", rerr);
        if (r) {
            const char *k, *v; size_t vl; int kind;
            uint8_t *ser = NULL;
            size_t sl = 0;
            CHECK(meau_tags_count(r) == 1, "A.10 no-header count");
            CHECK(meau_tags_item(r, 0, &k, &v, &vl, &kind) &&
                  !strcmp(k, "Key") && vl == 3 && !memcmp(v, "abc", 3),
                  "A.10 no-header item");
            meau_tags_set_text(r, "Zed", "zz");
            CHECK(meau_tags_serialize(r, &ser, &sl) == MEAU_TAG_OK,
                  "A.10 no-header serialize");
            /* items: Key 15 + Zed 14 = 29; + footer 32 = 61, no header. */
            CHECK(sl == 61, "A.10 no-header serialized len %zu", sl);
            CHECK(ser && memcmp(ser, "APETAGEX", 8) != 0,
                  "A.10 no-header stays header-less");
            CHECK(ser && !memcmp(ser + sl - 32, "APETAGEX", 8),
                  "A.10 no-header has a footer");
            meau_free(ser);
            meau_tags_free(r);
        }
    }
    {
        /* An APEv2 tag followed by a trailing ID3v1 block: the 128-byte
         * ID3v1 tail must be preserved verbatim when the tag is replaced. */
        uint8_t img[1024], *out3 = NULL;
        size_t n, o3 = 0;
        meau_tags *r, *w;
        int rerr = 0;
        memcpy(img, buf, o);
        n = o;
        /* the SPEC 16.10 tag, then an ID3v1 block "TAG" + 125 bytes */
        n += unhex(want_tag, img + n, sizeof img - n);
        memcpy(img + n, "TAG", 3);
        memset(img + n + 3, 0x41, 125);
        n += 128;
        r = meau_tags_read_mem(img, n, &rerr);
        CHECK(r != NULL && meau_tags_count(r) == 2, "A.10 ape+id3v1 read");
        if (r) {
            meau_tags_set_text(r, "Title", "T2");
            CHECK(meau_tags_replace_mem(img, n, r, &out3, &o3) == MEAU_TAG_OK,
                  "A.10 ape+id3v1 replace");
            CHECK(o3 >= 128 && !memcmp(out3 + o3 - 128, "TAG", 3) &&
                  out3[o3 - 1] == 0x41, "A.10 ID3v1 tail preserved");
            CHECK(!memcmp(out3, buf, o), "A.10 prefix preserved with ID3v1");
            meau_free(out3);
            meau_tags_free(r);
        }
        /* And appending to an ID3v1-only stream puts APEv2 before ID3v1. */
        memcpy(img, buf, o);
        n = o;
        memcpy(img + n, "TAG", 3);
        memset(img + n + 3, 0x42, 125);
        n += 128;
        w = meau_tags_new();
        meau_tags_set_text(w, "Title", "Ins");
        CHECK(meau_tags_replace_mem(img, n, w, &out3, &o3) == MEAU_TAG_OK,
              "A.10 id3v1-only append");
        CHECK(o3 == n + (o3 - n) && o3 > n, "A.10 grew by the tag");
        CHECK(!memcmp(out3 + o3 - 128, "TAG", 3) && out3[o3 - 1] == 0x42,
              "A.10 ID3v1 kept last");
        meau_free(out3);
        meau_tags_free(w);
    }
    meau_tags_free(t);
}

int main(void)
{
    test_prims();
    test_frame_a1();
    test_a2_silent();
    test_a345();
    test_a6_config();
    test_a7_a8();
    test_a9_tag();
    test_a10_tag_edit();
    if (fails) {
        printf("%d failure(s)\n", fails);
        return 1;
    }
    printf("all tests passed\n");
    return 0;
}
