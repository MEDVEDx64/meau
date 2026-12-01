/* tagedit.c -- APEv2 tag authoring for libmeau.
 *
 * This is a tag *editor*, not a tag parser: ape.c already locates and
 * validates trailing tags for the decoder.  Everything here works on a
 * standalone meau_tags set that the caller owns, and applying a set to a
 * file only ever rewrites the bytes at and after the trailing tag.  The
 * audio prefix is copied verbatim, so a decode before and after an edit is
 * bit-identical (SPEC 16.1, 16.7).
 *
 * Layout written (SPEC 16.4):
 *
 *    [32-byte header]  HAS_HEADER | IS_HEADER
 *    items             len(4) flags(4) key\0 value
 *    [32-byte footer]  HAS_HEADER
 *
 * `size` in both structures counts items + footer and excludes the header.
 */
#include "common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <windows.h>
#endif

#define APE_SIG          "APETAGEX"
#define APE_STRUCT_SIZE  32u
#define APE_VERSION      2000u
#define APE_KEY_MAX      255u
#define APE_KEY_MIN      2u

#define APE_FLAG_HAS_HEADER (1u << 31)
#define APE_FLAG_IS_HEADER  (1u << 29)

#define APE_KIND_SHIFT 1
#define APE_KIND_MASK  (3u << APE_KIND_SHIFT)
#define APE_ITEM_READONLY 1u

#define U32_MAXv 0xFFFFFFFFull

typedef struct {
    char    *key;        /* owned, NUL-terminated */
    uint8_t *val;        /* owned; allocated even when vlen == 0 (has the
                            terminator) so meau_tags_item can return "" */
    uint32_t vlen;
    int      kind;
    int      read_only;
} meau_tag_edit_ent;

struct meau_tags {
    meau_tag_edit_ent *it;
    int n;
    int cap;
    int has_header;      /* preserve the input's header/no-header shape */
};

/* ------------------------------------------------------------------ */
/* errors                                                              */
/* ------------------------------------------------------------------ */

const char *meau_tags_strerror(int err)
{
    switch (err) {
    case MEAU_TAG_OK:       return "ok";
    case MEAU_TAG_E_ARG:    return "invalid argument";
    case MEAU_TAG_E_NOMEM:  return "out of memory";
    case MEAU_TAG_E_KEY:    return "invalid APEv2 key";
    case MEAU_TAG_E_VALUE:  return "invalid tag value";
    case MEAU_TAG_E_TOOBIG: return "tag too large for APEv2";
    case MEAU_TAG_E_IO:     return "input/output error";
    case MEAU_TAG_E_NOTMEA: return "not an MEA stream";
    case MEAU_TAG_E_BADTAG: return "existing APEv2 tag is malformed or unsupported";
    default:                return "unknown error";
    }
}

/* ------------------------------------------------------------------ */
/* little-endian helpers                                               */
/* ------------------------------------------------------------------ */

static uint32_t rd32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* ------------------------------------------------------------------ */
/* validation                                                          */
/* ------------------------------------------------------------------ */

static int ascii_lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}

static int key_eq(const char *a, const char *b)
{
    for (;;) {
        int ca = ascii_lower((unsigned char)*a++);
        int cb = ascii_lower((unsigned char)*b++);
        if (ca != cb) return 0;
        if (ca == 0) return 1;
    }
}

/* APEv2: printable ASCII 0x20..0x7E, 2..255 bytes, four reserved names. */
static int key_valid(const char *key)
{
    size_t n = 0;
    if (!key) return 0;
    while (key[n]) {
        unsigned char c = (unsigned char)key[n];
        if (c < 0x20 || c > 0x7E) return 0;
        n++;
    }
    if (n < APE_KEY_MIN || n > APE_KEY_MAX) return 0;
    if (key_eq(key, "OggS") || key_eq(key, "TAG") ||
        key_eq(key, "ID3") || key_eq(key, "MP+"))
        return 0;
    return 1;
}

/* Strict UTF-8: rejects overlongs, surrogates and >U+10FFFF. */
static int utf8_valid(const uint8_t *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        uint8_t c = s[i];
        size_t need, k;
        uint32_t cp;

        if (c < 0x80) { i++; continue; }
        if ((c & 0xE0) == 0xC0)      { need = 1; cp = c & 0x1Fu; }
        else if ((c & 0xF0) == 0xE0) { need = 2; cp = c & 0x0Fu; }
        else if ((c & 0xF8) == 0xF0) { need = 3; cp = c & 0x07u; }
        else return 0;

        if (n - i <= need) return 0;      /* truncated sequence */
        for (k = 1; k <= need; k++) {
            uint8_t cc = s[i + k];
            if ((cc & 0xC0) != 0x80) return 0;
            cp = (cp << 6) | (uint32_t)(cc & 0x3F);
        }
        if (need == 1 && cp < 0x80)    return 0;
        if (need == 2 && cp < 0x800)   return 0;
        if (need == 3 && cp < 0x10000) return 0;
        if (cp >= 0xD800 && cp <= 0xDFFF) return 0;
        if (cp > 0x10FFFF) return 0;
        i += need + 1;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* set management                                                      */
/* ------------------------------------------------------------------ */

static char *dup_key(const char *key)
{
    size_t n = strlen(key) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, key, n);
    return p;
}

static uint8_t *dup_val(const void *val, size_t len)
{
    uint8_t *p;
    /* One extra byte so meau_tags_item can hand out a NUL-terminated C
     * string; the terminator is never written to the tag (vlen excludes
     * it).  Kept for binary values too, where it is harmless. */
    p = (uint8_t *)malloc(len + 1);
    if (!p) return NULL;
    if (len) memcpy(p, val, len);
    p[len] = 0;
    return p;
}

static void ent_clear(meau_tag_edit_ent *e)
{
    free(e->key);
    free(e->val);
    e->key = NULL;
    e->val = NULL;
    e->vlen = 0;
}

meau_tags *meau_tags_new(void)
{
    meau_tags *t = (meau_tags *)calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->has_header = 1;               /* what the SPEC 16.10 vector uses */
    return t;
}

void meau_tags_free(meau_tags *t)
{
    int i;
    if (!t) return;
    for (i = 0; i < t->n; i++) ent_clear(&t->it[i]);
    free(t->it);
    free(t);
}

void meau_free(void *p)
{
    free(p);
}

static int ent_reserve(meau_tags *t, int want)
{
    meau_tag_edit_ent *p;
    int cap;
    if (want <= t->cap) return 0;
    cap = t->cap ? t->cap : 8;
    while (cap < want) cap *= 2;
    p = (meau_tag_edit_ent *)realloc(t->it, (size_t)cap * sizeof(*p));
    if (!p) return MEAU_TAG_E_NOMEM;
    t->it = p;
    t->cap = cap;
    return 0;
}

/* Append a deep copy.  Callers have already validated key and value. */
static int ent_append(meau_tags *t, const char *key, int kind,
                      const void *val, size_t vlen, int read_only)
{
    meau_tag_edit_ent *e;
    char *k;
    uint8_t *v;
    if (vlen > U32_MAXv) return MEAU_TAG_E_TOOBIG;
    if (ent_reserve(t, t->n + 1) != 0) return MEAU_TAG_E_NOMEM;
    k = dup_key(key);
    if (!k) return MEAU_TAG_E_NOMEM;
    v = dup_val(val, vlen);
    if (!v) { free(k); return MEAU_TAG_E_NOMEM; }
    e = &t->it[t->n++];
    e->key = k;
    e->val = v;
    e->vlen = (uint32_t)vlen;
    e->kind = kind;
    e->read_only = read_only;
    return 0;
}

int meau_tags_count(const meau_tags *t)
{
    return t ? t->n : 0;
}

int meau_tags_item(const meau_tags *t, int index, const char **key,
                   const char **value, size_t *value_len, int *kind)
{
    const meau_tag_edit_ent *e;
    if (!t || index < 0 || index >= t->n) return 0;
    e = &t->it[index];
    if (key) *key = e->key;
    if (value) *value = (const char *)e->val;   /* NUL-terminated */
    if (value_len) *value_len = e->vlen;
    if (kind) *kind = e->kind;
    return 1;
}

int meau_tags_find(const meau_tags *t, const char *key)
{
    int i;
    if (!t || !key) return -1;
    for (i = 0; i < t->n; i++)
        if (key_eq(t->it[i].key, key)) return i;
    return -1;
}

int meau_tags_set(meau_tags *t, const char *key, int kind,
                  const void *value, size_t len)
{
    int i, rc;
    char *k;
    uint8_t *v;

    if (!t || (!value && len)) return MEAU_TAG_E_ARG;
    if (!key_valid(key)) return MEAU_TAG_E_KEY;
    if (kind < MEAU_TAG_TEXT || kind > MEAU_TAG_EXTERNAL)
        return MEAU_TAG_E_VALUE;
    if (kind != MEAU_TAG_BINARY && len &&
        !utf8_valid((const uint8_t *)value, len))
        return MEAU_TAG_E_VALUE;

    /* allocate everything first so a failure leaves the set unchanged */
    v = dup_val(value, len);
    if (!v) return MEAU_TAG_E_NOMEM;

    i = meau_tags_find(t, key);
    if (i >= 0) {
        free(t->it[i].val);
        t->it[i].val = v;
        t->it[i].vlen = (uint32_t)len;
        t->it[i].kind = kind;
        /* collapse duplicate spellings of the same key */
        i++;
        while (i < t->n) {
            if (key_eq(t->it[i].key, key)) {
                ent_clear(&t->it[i]);
                memmove(&t->it[i], &t->it[i + 1],
                        (size_t)(t->n - i - 1) * sizeof(*t->it));
                t->n--;
            } else {
                i++;
            }
        }
        return MEAU_TAG_OK;
    }

    k = dup_key(key);
    if (!k) { free(v); return MEAU_TAG_E_NOMEM; }
    rc = ent_reserve(t, t->n + 1);
    if (rc != 0) { free(k); free(v); return rc; }
    t->it[t->n].key = k;
    t->it[t->n].val = v;
    t->it[t->n].vlen = (uint32_t)len;
    t->it[t->n].kind = kind;
    t->it[t->n].read_only = 0;
    t->n++;
    return MEAU_TAG_OK;
}

int meau_tags_set_text(meau_tags *t, const char *key, const char *utf8)
{
    if (!utf8) return MEAU_TAG_E_ARG;
    return meau_tags_set(t, key, MEAU_TAG_TEXT, utf8, strlen(utf8));
}

int meau_tags_remove(meau_tags *t, const char *key)
{
    int i = 0, removed = 0;
    if (!t || !key) return 0;
    while (i < t->n) {
        if (key_eq(t->it[i].key, key)) {
            ent_clear(&t->it[i]);
            memmove(&t->it[i], &t->it[i + 1],
                    (size_t)(t->n - i - 1) * sizeof(*t->it));
            t->n--;
            removed++;
        } else {
            i++;
        }
    }
    return removed;
}

int meau_tags_remove_at(meau_tags *t, int index)
{
    if (!t || index < 0 || index >= t->n) return 0;
    ent_clear(&t->it[index]);
    memmove(&t->it[index], &t->it[index + 1],
            (size_t)(t->n - index - 1) * sizeof(*t->it));
    t->n--;
    return 1;
}

void meau_tags_clear(meau_tags *t)
{
    int i;
    if (!t) return;
    for (i = 0; i < t->n; i++) ent_clear(&t->it[i]);
    t->n = 0;
}

/* ------------------------------------------------------------------ */
/* reading                                                             */
/* ------------------------------------------------------------------ */

/* Copy items out of a tag already validated by meau_ape_locate.
 * `base` is the tag base; items run to `total_len - 32` (before the
 * footer).  The header, when present, occupies the first 32 bytes and is
 * reflected in items_off. */
static int read_items(meau_tags *t, const uint8_t *base,
                      const meau_tag_raw *raw)
{
    size_t p = raw->items_off;
    size_t end = (size_t)raw->total_len - APE_STRUCT_SIZE;
    uint32_t i;

    for (i = 0; i < raw->n_items; i++) {
        uint32_t vsize, iflags, kind;
        const uint8_t *key;
        size_t key_len;
        char stack_key[APE_KEY_MAX + 1];
        int rc;

        if (p + 8 > end) return MEAU_TAG_E_BADTAG;
        vsize = rd32le(base + p);
        iflags = rd32le(base + p + 4);
        p += 8;
        kind = (iflags & APE_KIND_MASK) >> APE_KIND_SHIFT;
        if (kind == 3u) return MEAU_TAG_E_BADTAG;

        key = base + p;
        key_len = 0;
        while (p + key_len < end && key[key_len]) key_len++;
        if (p + key_len >= end) return MEAU_TAG_E_BADTAG;
        if (key_len < APE_KEY_MIN || key_len > APE_KEY_MAX)
            return MEAU_TAG_E_BADTAG;
        p += key_len + 1;

        if (p + vsize > end) return MEAU_TAG_E_BADTAG;

        memcpy(stack_key, key, key_len);
        stack_key[key_len] = '\0';
        /* Do not re-validate key/value *content* here: an existing tag that
         * the decoder accepted must round-trip.  ape.c already enforced the
         * structural and key-length rules. */
        rc = ent_append(t, stack_key, (int)kind, base + p, vsize,
                        (iflags & APE_ITEM_READONLY) ? 1 : 0);
        if (rc != 0) return rc;
        p += vsize;
    }
    return 0;
}

/* Classify what the end of the buffer claims to be, independent of
 * whether meau_ape_locate() accepted it:
 *   TAG_NONE     no APEv2 structure at the end
 *   TAG_BARE_HDR a header with no footer (SPEC 16.3: not a tag)
 *   TAG_BROKEN   a footer-like structure that failed validation        */
enum { TAG_NONE = 0, TAG_BARE_HDR = 1, TAG_BROKEN = 2 };

static int trailing_state(const uint8_t *buf, size_t len)
{
    size_t off;
    uint32_t version, flags;

    if (len < APE_STRUCT_SIZE) return TAG_NONE;
    off = len - APE_STRUCT_SIZE;
    if (memcmp(buf + off, APE_SIG, 8) != 0) {
        if (!(len >= 128 + APE_STRUCT_SIZE &&
              memcmp(buf + len - 128, "TAG", 3) == 0 &&
              memcmp(buf + len - 128 - APE_STRUCT_SIZE, APE_SIG, 8) == 0))
            return TAG_NONE;
        off = len - 128 - APE_STRUCT_SIZE;
    }
    version = rd32le(buf + off + 8);
    flags = rd32le(buf + off + 20);
    if (version == APE_VERSION && (flags & APE_FLAG_IS_HEADER))
        return TAG_BARE_HDR;
    return TAG_BROKEN;
}

static int has_magic(const uint8_t *buf, size_t len)
{
    size_t i;
    if (len < MEAU_MAGIC_LEN) return 0;
    if (memcmp(buf, MEAU_MAGIC, MEAU_MAGIC_LEN) == 0) return 1;
    /* Mirror the decoder's tolerance for a junk prefix. */
    for (i = 1; i + MEAU_MAGIC_LEN <= len; i++)
        if (memcmp(buf + i, MEAU_MAGIC, MEAU_MAGIC_LEN) == 0) return 1;
    return 0;
}

meau_tags *meau_tags_read_mem(const uint8_t *buf, size_t len, int *err)
{
    meau_tags *t;
    meau_tag_raw raw;
    int have;

    if (err) *err = MEAU_TAG_OK;
    if (!buf) { if (err) *err = MEAU_TAG_E_ARG; return NULL; }
    if (!has_magic(buf, len)) {
        if (err) *err = MEAU_TAG_E_NOTMEA;
        return NULL;
    }

    t = meau_tags_new();
    if (!t) { if (err) *err = MEAU_TAG_E_NOMEM; return NULL; }

    have = meau_ape_locate(buf, len, &raw);
    if (have == 1) {
        int rc = read_items(t, raw.base, &raw);
        if (rc != 0) {
            meau_tags_free(t);
            if (err) *err = rc;
            return NULL;
        }
        t->has_header = raw.items_off >= APE_STRUCT_SIZE;
    } else if (trailing_state(buf, len) == TAG_BROKEN) {
        meau_tags_free(t);
        if (err) *err = MEAU_TAG_E_BADTAG;
        return NULL;
    }
    /* TAG_NONE or TAG_BARE_HDR: there is no tag, so an empty set. */
    return t;
}

meau_tags *meau_tags_from_dec(const meau_dec *d)
{
    meau_tags *t;
    int rc;

    if (!d) return NULL;
    t = meau_tags_new();
    if (!t) return NULL;
    if (d->tag_ok) {
        rc = read_items(t, d->tag.base, &d->tag);
        if (rc != 0) { meau_tags_free(t); return NULL; }
        t->has_header = d->tag.items_off >= APE_STRUCT_SIZE;
    }
    return t;
}

static int load_file(const char *path, uint8_t **out, size_t *out_len)
{
    FILE *f;
    uint8_t *buf;
    size_t cap = 1 << 20, len = 0;
    if (!path || !out || !out_len) return -1;
    f = fopen(path, "rb");
    if (!f) return -1;
    buf = (uint8_t *)malloc(cap);
    if (!buf) { fclose(f); return -1; }
    for (;;) {
        size_t got;
        if (len == cap) {
            uint8_t *p;
            size_t ncap = cap * 2;
            if (ncap <= cap) { free(buf); fclose(f); return -1; }
            p = (uint8_t *)realloc(buf, ncap);
            if (!p) { free(buf); fclose(f); return -1; }
            buf = p;
            cap = ncap;
        }
        got = fread(buf + len, 1, cap - len, f);
        len += got;
        if (got == 0) break;
    }
    if (ferror(f)) { free(buf); fclose(f); return -1; }
    fclose(f);
    *out = buf;
    *out_len = len;
    return 0;
}

meau_tags *meau_tags_read_file(const char *path, int *err)
{
    uint8_t *buf;
    size_t len;
    meau_tags *t;
    if (err) *err = MEAU_TAG_OK;
    if (!path) { if (err) *err = MEAU_TAG_E_ARG; return NULL; }
    if (load_file(path, &buf, &len) != 0) {
        if (err) *err = MEAU_TAG_E_IO;
        return NULL;
    }
    t = meau_tags_read_mem(buf, len, err);
    free(buf);
    return t;
}

/* ------------------------------------------------------------------ */
/* serialisation                                                       */
/* ------------------------------------------------------------------ */

static size_t item_bytes(const meau_tag_edit_ent *e)
{
    return 8 + strlen(e->key) + 1 + (size_t)e->vlen;
}

int meau_tags_serialize(const meau_tags *t, uint8_t **out, size_t *out_len)
{
    uint64_t items = 0, size, total, off;
    uint8_t *buf;
    int i;

    if (!t || !out || !out_len) return MEAU_TAG_E_ARG;
    *out = NULL;
    *out_len = 0;

    for (i = 0; i < t->n; i++) {
        items += item_bytes(&t->it[i]);
        if (items > U32_MAXv) return MEAU_TAG_E_TOOBIG;
    }
    size = items + APE_STRUCT_SIZE;            /* items + footer */
    if (size > U32_MAXv) return MEAU_TAG_E_TOOBIG;
    total = (t->has_header ? APE_STRUCT_SIZE : 0) + items + APE_STRUCT_SIZE;

    buf = (uint8_t *)malloc((size_t)total);
    if (!buf) return MEAU_TAG_E_NOMEM;

    off = 0;
    if (t->has_header) {
        memset(buf + off, 0, APE_STRUCT_SIZE);
        memcpy(buf + off, APE_SIG, 8);
        wr32le(buf + off + 8, APE_VERSION);
        wr32le(buf + off + 12, (uint32_t)size);
        wr32le(buf + off + 16, (uint32_t)t->n);
        wr32le(buf + off + 20, APE_FLAG_HAS_HEADER | APE_FLAG_IS_HEADER);
        off += APE_STRUCT_SIZE;
    }

    for (i = 0; i < t->n; i++) {
        const meau_tag_edit_ent *e = &t->it[i];
        size_t kl = strlen(e->key);
        wr32le(buf + off, e->vlen);
        wr32le(buf + off + 4,
               ((uint32_t)e->kind << APE_KIND_SHIFT) |
               (e->read_only ? APE_ITEM_READONLY : 0u));
        off += 8;
        memcpy(buf + off, e->key, kl);
        off += kl;
        buf[off++] = 0;
        if (e->vlen) {
            memcpy(buf + off, e->val, e->vlen);
            off += e->vlen;
        }
    }

    memset(buf + off, 0, APE_STRUCT_SIZE);
    memcpy(buf + off, APE_SIG, 8);
    wr32le(buf + off + 8, APE_VERSION);
    wr32le(buf + off + 12, (uint32_t)size);
    wr32le(buf + off + 16, (uint32_t)t->n);
    wr32le(buf + off + 20, t->has_header ? APE_FLAG_HAS_HEADER : 0u);
    off += APE_STRUCT_SIZE;

    *out = buf;
    *out_len = (size_t)total;
    return MEAU_TAG_OK;
}

/* ------------------------------------------------------------------ */
/* applying a set                                                      */
/* ------------------------------------------------------------------ */

int meau_tags_replace_mem(const uint8_t *buf, size_t len, const meau_tags *t,
                          uint8_t **out, size_t *out_len)
{
    meau_tag_raw raw;
    size_t prefix, suffix = 0, tag_len = 0, total;
    uint8_t *tag = NULL;
    uint8_t *dst;
    int have;

    if (!buf || !t || !out || !out_len) return MEAU_TAG_E_ARG;
    *out = NULL;
    *out_len = 0;
    if (!has_magic(buf, len)) return MEAU_TAG_E_NOTMEA;

    have = meau_ape_locate(buf, len, &raw);
    if (have == 1) {
        prefix = (size_t)(raw.base - buf);
        suffix = len - (prefix + raw.total_len);
    } else if (trailing_state(buf, len) == TAG_BROKEN) {
        return MEAU_TAG_E_BADTAG;
    } else if (len >= 128 && memcmp(buf + len - 128, "TAG", 3) == 0) {
        /* No tag yet: keep the APEv2 tag the last structure by placing it
         * before a trailing ID3v1 block. */
        prefix = len - 128;
        suffix = 128;
    } else {
        prefix = len;
        suffix = 0;
    }

    if (t->n > 0) {
        int rc = meau_tags_serialize(t, &tag, &tag_len);
        if (rc != 0) return rc;
    }

    if (prefix > SIZE_MAX - tag_len ||
        prefix + tag_len > SIZE_MAX - suffix) {
        free(tag);
        return MEAU_TAG_E_TOOBIG;
    }
    total = prefix + tag_len + suffix;
    if (total == 0) { free(tag); return MEAU_TAG_E_ARG; }

    dst = (uint8_t *)malloc(total);
    if (!dst) { free(tag); return MEAU_TAG_E_NOMEM; }
    memcpy(dst, buf, prefix);
    if (tag_len) memcpy(dst + prefix, tag, tag_len);
    if (suffix) {
        const uint8_t *src = buf + prefix + (have == 1 ? raw.total_len : 0);
        memcpy(dst + prefix + tag_len, src, suffix);
    }
    free(tag);
    *out = dst;
    *out_len = total;
    return MEAU_TAG_OK;
}

static int write_all(const char *path, const uint8_t *buf, size_t len)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    if (len && fwrite(buf, 1, len, f) != len) { fclose(f); return -1; }
    if (fclose(f) != 0) return -1;
    return 0;
}

int meau_tags_write_file(const meau_tags *t, const char *path)
{
    uint8_t *src = NULL, *dst = NULL;
    size_t src_len = 0, dst_len = 0;
    char *tmp;
    size_t plen;
    int rc;

    if (!t || !path) return MEAU_TAG_E_ARG;
    if (load_file(path, &src, &src_len) != 0) return MEAU_TAG_E_IO;

    rc = meau_tags_replace_mem(src, src_len, t, &dst, &dst_len);
    free(src);
    if (rc != 0) return rc;

    plen = strlen(path);
    tmp = (char *)malloc(plen + 16);
    if (!tmp) { free(dst); return MEAU_TAG_E_NOMEM; }
    memcpy(tmp, path, plen);
    memcpy(tmp + plen, ".meau-tmp", 10);   /* includes the NUL */

    if (write_all(tmp, dst, dst_len) != 0) {
        remove(tmp);
        free(tmp);
        free(dst);
        return MEAU_TAG_E_IO;
    }
    free(dst);

#ifdef _WIN32
    if (!MoveFileExA(tmp, path,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        remove(tmp);
        free(tmp);
        return MEAU_TAG_E_IO;
    }
#else
    if (rename(tmp, path) != 0) {
        remove(tmp);
        free(tmp);
        return MEAU_TAG_E_IO;
    }
#endif
    free(tmp);
    return MEAU_TAG_OK;
}
