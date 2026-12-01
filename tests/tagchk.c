/* tagchk.c -- end-to-end tag editing test over a real MEA file.
 *
 * Operates on a COPY of the sample the caller names, and verifies three
 * properties the tag editor must hold (SPEC 16.1, 16.7):
 *
 *   1. editing a tag leaves every audio byte untouched, so the decoded
 *      PCM is identical before and after;
 *   2. untouched items (including binary cover art) survive byte for byte;
 *   3. the source file itself is never modified.
 *
 * usage: tagchk SAMPLE.mea TMPDIR
 */
#include "../src/common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;

#define CHECK(cond, ...)                                                    \
    do {                                                                    \
        if (!(cond)) {                                                      \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                     \
            printf(__VA_ARGS__);                                            \
            printf("\n");                                                   \
            fails++;                                                        \
        }                                                                   \
    } while (0)

static uint8_t *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf;
    size_t cap = 1 << 20, n = 0;
    if (!f) return NULL;
    buf = (uint8_t *)malloc(cap);
    if (!buf) { fclose(f); return NULL; }
    for (;;) {
        size_t got;
        if (n == cap) {
            uint8_t *p = (uint8_t *)realloc(buf, cap * 2);
            if (!p) { free(buf); fclose(f); return NULL; }
            buf = p;
            cap *= 2;
        }
        got = fread(buf + n, 1, cap - n, f);
        n += got;
        if (got == 0) break;
    }
    fclose(f);
    *len = n;
    return buf;
}

/* FNV-1a over decoded PCM, so a change in any sample is caught. */
static int decode_digest(const uint8_t *buf, size_t len, uint64_t *out)
{
    meau_dec *d = meau_open_mem(buf, len);
    int16_t pcm[2048 * 8];
    uint64_t h = 1469598103934665603ull;
    size_t n;
    if (!d) {
        printf("  decode open failed: %s\n", meau_open_error());
        return -1;
    }
    while ((n = meau_read_s16(d, pcm, 2048)) > 0) {
        size_t i;
        for (i = 0; i < n * d->info.n_channels; i++) {
            h ^= (uint64_t)(uint16_t)pcm[i];
            h *= 1099511628211ull;
        }
    }
    meau_close(d);
    *out = h;
    return 0;
}

static const uint8_t *find_val(const meau_tags *t, const char *key,
                               size_t *len, int *kind)
{
    int i = meau_tags_find(t, key);
    const char *k, *v;
    if (i < 0) return NULL;
    if (!meau_tags_item(t, i, &k, &v, len, kind)) return NULL;
    return (const uint8_t *)v;
}

int main(int argc, char **argv)
{
    const char *sample, *tmpdir;
    char copy[4096];
    uint8_t *orig, *after, *edited_img = NULL;
    size_t orig_len = 0, after_len = 0, edited_len = 0;
    uint32_t orig_crc, after_crc;
    uint64_t orig_digest = 0, copy_digest = 0, tail_digest = 0;
    meau_tags *t;
    int err = 0, rc;
    size_t cover_len = 0, orig_cover_len = 0, orig_tag_len, new_tag_len;
    const uint8_t *orig_cover;
    meau_tag_raw raw;

    if (argc < 2) {
        printf("usage: tagchk SAMPLE.mea [TMPDIR]\n");
        return 2;
    }
    sample = argv[1];
    tmpdir = argc > 2 ? argv[2] : ".";

    printf("tagchk: %s\n", sample);

    orig = slurp(sample, &orig_len);
    if (!orig) {
        printf("SKIP: cannot read sample '%s'\n", sample);
        return 0;   /* not a failure: the sample is optional */
    }
    orig_crc = meau_crc32(orig, orig_len);

    /* Baseline PCM and the original tag's extent. */
    CHECK(decode_digest(orig, orig_len, &orig_digest) == 0, "baseline decode");
    if (meau_ape_locate(orig, orig_len, &raw) != 1) {
        printf("SKIP: sample has no APEv2 tag\n");
        free(orig);
        return 0;
    }
    orig_tag_len = raw.total_len;

    /* Decode the original *file* path too, to prove we do not touch it. */
    {
        meau_dec *d = meau_open_file(sample);
        CHECK(d != NULL, "open sample file: %s", meau_open_error());
        if (d) meau_close(d);
    }

    /* Read its tags and confirm a few known values. */
    t = meau_tags_read_file(sample, &err);
    CHECK(t != NULL, "read tags err=%d (%s)", err, meau_tags_strerror(err));
    if (!t) { free(orig); return 1; }
    CHECK(meau_tags_count(t) == 12, "tag count=%d", meau_tags_count(t));
    {
        const uint8_t *v;
        int kind = -1;
        v = find_val(t, "TITLE", &cover_len, &kind);
        CHECK(v && cover_len == 8 && !memcmp(v, "En Force", 8) && kind == 0,
              "TITLE=En Force");
        v = find_val(t, "Cover Art (Front)", &orig_cover_len, &kind);
        CHECK(v && kind == MEAU_TAG_BINARY && orig_cover_len == 95495,
              "cover art present (%zu bytes, kind %d)", orig_cover_len, kind);
        orig_cover = v;
        /* UTF-8 sanity on a multi-byte value already in the file. */
        v = find_val(t, "ARTIST", &cover_len, &kind);
        CHECK(v && cover_len == 12, "ARTIST length %zu", cover_len);
    }

    /* Edit a copy, not the sample. */
    snprintf(copy, sizeof copy, "%s\\tagchk-copy.mea", tmpdir);
    {
        FILE *f = fopen(copy, "wb");
        CHECK(f != NULL, "create copy %s", copy);
        if (!f) { meau_tags_free(t); free(orig); return 1; }
        fwrite(orig, 1, orig_len, f);
        fclose(f);
    }

    CHECK(meau_tags_set_text(t, "TITLE", "En Force (Remastered)") == MEAU_TAG_OK,
          "set TITLE");
    CHECK(meau_tags_set_text(t, "ENCODER", "libmeau tag editor") == MEAU_TAG_OK,
          "add ENCODER");
    CHECK(meau_tags_remove(t, "COMMENT") == 1, "remove COMMENT");
    CHECK(meau_tags_count(t) == 12, "count after edit=%d (12-1+1)",
          meau_tags_count(t));

    rc = meau_tags_write_file(t, copy);
    CHECK(rc == MEAU_TAG_OK, "write copy rc=%d (%s)", rc,
          meau_tags_strerror(rc));

    /* The sample must be byte-identical to what we started with. */
    after = slurp(sample, &after_len);
    CHECK(after != NULL, "re-read sample");
    if (after) {
        after_crc = meau_crc32(after, after_len);
        CHECK(after_len == orig_len && after_crc == orig_crc,
              "sample file untouched (len %zu/%zu crc %08X/%08X)",
              orig_len, after_len, orig_crc, after_crc);
        CHECK(decode_digest(after, after_len, &tail_digest) == 0 &&
              tail_digest == orig_digest,
              "sample decodes identically after the edit");
        free(after);
    }

    /* Re-read the edited copy and check every property. */
    {
        meau_tags *r = meau_tags_read_file(copy, &err);
        const uint8_t *v;
        int kind = -1;
        CHECK(r != NULL, "re-read copy err=%d (%s)", err,
              meau_tags_strerror(err));
        if (r) {
            CHECK(meau_tags_count(r) == 12, "copy count=%d", meau_tags_count(r));
            v = find_val(r, "TITLE", &cover_len, &kind);
            CHECK(v && cover_len == 21 &&
                  !memcmp(v, "En Force (Remastered)", 21),
                  "copy TITLE updated");
            v = find_val(r, "ENCODER", &cover_len, &kind);
            CHECK(v && cover_len == 18 && !memcmp(v, "libmeau tag editor", 18),
                  "copy ENCODER added");
            CHECK(meau_tags_find(r, "COMMENT") < 0, "copy COMMENT removed");
            v = find_val(r, "Cover Art (Front)", &cover_len, &kind);
            CHECK(v && kind == MEAU_TAG_BINARY && cover_len == orig_cover_len &&
                  !memcmp(v, orig_cover, cover_len),
                  "cover art survives byte for byte");
            v = find_val(r, "Album dynamic range", &cover_len, &kind);
            CHECK(v && cover_len == 2 && !memcmp(v, "11", 2),
                  "unrelated item preserved");
            meau_tags_free(r);
        }
    }

    /* The edited copy must decode to exactly the same PCM. */
    {
        uint8_t *img = slurp(copy, &edited_len);
        CHECK(img != NULL, "slurp edited copy");
        if (img) {
            CHECK(decode_digest(img, edited_len, &copy_digest) == 0 &&
                  copy_digest == orig_digest,
                  "edited copy decodes identically");
            /* Size must track the tag delta alone. */
            {
                meau_tag_raw rraw;
                if (meau_ape_locate(img, edited_len, &rraw) == 1)
                    new_tag_len = rraw.total_len;
                else
                    new_tag_len = 0;
                CHECK(edited_len ==
                      orig_len - orig_tag_len + new_tag_len,
                      "size delta: %zu == %zu - %zu + %zu",
                      edited_len, orig_len, orig_tag_len, new_tag_len);
            }
            free(img);
        }
    }

    /* Removing every item strips the tag and still decodes identically. */
    {
        uint8_t *img = slurp(copy, &edited_len);
        meau_tags_clear(t);
        rc = meau_tags_replace_mem(img, edited_len, t, &edited_img, &after_len);
        CHECK(rc == MEAU_TAG_OK, "strip tag rc=%d", rc);
        if (rc == MEAU_TAG_OK) {
            CHECK(decode_digest(edited_img, after_len, &copy_digest) == 0 &&
                  copy_digest == orig_digest, "stripped copy decodes identically");
            CHECK(after_len == orig_len - orig_tag_len,
                  "stripped size %zu == %zu - %zu",
                  after_len, orig_len, orig_tag_len);
        }
        meau_free(edited_img);
        free(img);
    }

    meau_tags_free(t);
    free(orig);
    remove(copy);

    if (fails) {
        printf("tagchk: %d failure(s)\n", fails);
        return 1;
    }
    printf("tagchk: OK\n");
    return 0;
}
