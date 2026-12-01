/* ape.c -- trailing APEv2 tag location/parsing (read side). */
#include "common.h"

#include <stdlib.h>
#include <string.h>

#define APE_FOOTER_SIZE 32
#define APE_VERSION     2000u
#define APE_KEY_MAX     255u
#define APE_FLAG_HAS_HEADER (1u << 31)
#define APE_FLAG_IS_HEADER  (1u << 29)

static uint32_t rd32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int parse_struct(const uint8_t *p, uint32_t *version, uint32_t *size,
                        uint32_t *count, uint32_t *flags)
{
    if (memcmp(p, "APETAGEX", 8) != 0) return -1;
    *version = rd32le(p + 8);
    *size    = rd32le(p + 12);
    *count   = rd32le(p + 16);
    *flags   = rd32le(p + 20);
    return 0;
}

int meau_ape_locate(const uint8_t *mem, size_t len, meau_tag_raw *t)
{
    size_t footer_off, tag_start, items_off, p, hdr_off = 0;
    uint32_t version, size, count, flags;
    int has_header = 0;

    memset(t, 0, sizeof(*t));
    if (len < APE_FOOTER_SIZE) return 0;

    footer_off = len - APE_FOOTER_SIZE;
    if (memcmp(mem + footer_off, "APETAGEX", 8) != 0) {
        if (len >= 128 + APE_FOOTER_SIZE &&
            memcmp(mem + len - 128, "TAG", 3) == 0) {
            footer_off = len - 128 - APE_FOOTER_SIZE;
            if (memcmp(mem + footer_off, "APETAGEX", 8) != 0) return 0;
        } else {
            return 0;
        }
    }

    if (parse_struct(mem + footer_off, &version, &size, &count, &flags) != 0)
        return 0;
    if (version != APE_VERSION) return 0;
    if (flags & APE_FLAG_IS_HEADER) return 0;
    if (size < APE_FOOTER_SIZE) return 0;
    if (size > footer_off + APE_FOOTER_SIZE) return 0;

    tag_start = footer_off + APE_FOOTER_SIZE - size;
    items_off = tag_start;

    if ((flags & APE_FLAG_HAS_HEADER) && tag_start >= APE_FOOTER_SIZE) {
        uint32_t hversion, hsize, hcount, hflags;
        hdr_off = tag_start - APE_FOOTER_SIZE;
        if (parse_struct(mem + hdr_off, &hversion, &hsize, &hcount,
                         &hflags) == 0 &&
            hversion == APE_VERSION && (hflags & APE_FLAG_IS_HEADER)) {
            has_header = 1;
            tag_start = hdr_off;
        }
    }
    (void)has_header;

    {
        uint64_t total = (uint64_t)(footer_off + APE_FOOTER_SIZE) -
                         (uint64_t)tag_start;
        if (total > UINT32_MAX) return 0;
        t->base = mem + tag_start;
        t->items_off = (uint32_t)(items_off - tag_start);
        t->n_items = count;
        t->total_len = (uint32_t)total;
    }

    /* validate item stream */
    p = t->items_off;
    {
        uint32_t i;
        for (i = 0; i < count; i++) {
            uint32_t vsize, iflags, kind, klen = 0;
            const uint8_t *key_end;
            if (p + 8 > footer_off + APE_FOOTER_SIZE - tag_start) return 0;
            vsize = rd32le(mem + tag_start + p);
            iflags = rd32le(mem + tag_start + p + 4);
            p += 8;
            kind = (iflags >> 1) & 3u;
            if (kind == 3u) return 0;   /* SPEC 16.6: kind 3 is invalid */
            key_end = (const uint8_t *)memchr(mem + tag_start + p, 0,
                                              footer_off - (tag_start + p));
            if (!key_end) return 0;
            klen = (uint32_t)(key_end - (mem + tag_start + p));
            if (klen < 2 || klen > APE_KEY_MAX) return 0;
            p += klen + 1;
            if (p + vsize > footer_off - tag_start) return 0;
            p += vsize;
        }
    }
    return 1;
}

int meau_tag_items(meau_dec *d)
{
    const uint8_t *start = d->tag.base;
    size_t p = d->tag.items_off;
    uint32_t i;
    d->items = (meau_tag_ent *)calloc(d->tag.n_items ? d->tag.n_items : 1,
                                      sizeof(meau_tag_ent));
    if (!d->items) return -1;
    for (i = 0; i < d->tag.n_items; i++) {
        uint32_t vsize, flags, klen;
        const char *key;
        vsize = rd32le(start + p);
        flags = rd32le(start + p + 4);
        p += 8;
        key = (const char *)(start + p);
        klen = 0;
        while (start[p + klen]) klen++;
        p += klen + 1;
        d->items[d->n_items].key = key;
        d->items[d->n_items].val = start + p;
        d->items[d->n_items].vlen = vsize;
        d->items[d->n_items].kind = (int)((flags >> 1) & 3u);
        d->items[d->n_items].read_only = (flags & 0x80000000u) ? 1 : 0;
        d->n_items++;
        p += vsize;
    }
    return 0;
}
