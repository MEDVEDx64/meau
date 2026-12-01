/* meau.h -- libmeau, a fast conforming MEAv2 decoder. */
#ifndef MEAU_H
#define MEAU_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MEAU_MAX_ELEMENTS 256
#define MEAU_MAX_CHANNELS 512

#define MEAU_VERSION_MAJOR 1
#define MEAU_VERSION_MINOR 1
#define MEAU_VERSION_MICRO 0

typedef struct {
    uint8_t  version;
    uint32_t sample_rate;
    uint8_t  n_elements;
    uint8_t  element_type[MEAU_MAX_ELEMENTS];
    uint16_t layout;
    uint8_t  default_blocks;
    uint8_t  n_max;
    uint8_t  source_bits;
    uint8_t  source_flags;
    uint8_t  index_group;
    uint64_t total_samples;
    uint32_t skip_samples;
    uint32_t nominal_bitrate;
    uint16_t preroll_blocks;

    uint64_t n_samples;
    uint32_t n_channels;
    uint64_t n_frames;
    int      seekable;
    int      tagged;
} meau_info;

typedef struct meau_dec meau_dec;

meau_dec *meau_open_mem(const uint8_t *buf, size_t len);
meau_dec *meau_open_file(const char *path);
void      meau_close(meau_dec *d);

const char *meau_open_error(void);

int meau_get_info(const meau_dec *d, meau_info *info);
int meau_can_seek(const meau_dec *d);
int meau_seek(meau_dec *d, uint64_t sample);
uint64_t meau_tell(const meau_dec *d);

size_t meau_read_f64(meau_dec *d, double *out, size_t frames);
size_t meau_read_f32(meau_dec *d, float *out, size_t frames);
size_t meau_read_s16(meau_dec *d, int16_t *out, size_t frames);
size_t meau_read_s24(meau_dec *d, int32_t *out, size_t frames);
size_t meau_read_s32(meau_dec *d, int32_t *out, size_t frames);

int meau_default_bits(const meau_dec *d);
uint64_t meau_errors(const meau_dec *d);

int meau_tag_count(const meau_dec *d);
int meau_tag_item(const meau_dec *d, int index, const char **key,
                  const char **value, size_t *value_len, int *kind);

/* ------------------------------------------------------------------ */
/* Tag editing (APEv2)                                                 */
/*                                                                     */
/* Editing works on a standalone, caller-owned tag set (meau_tags) and */
/* is entirely separate from decoding: a meau_dec is never modified,   */
/* and nothing here is invoked implicitly.  Only the trailing tag is   */
/* ever rewritten; audio bytes before it are never touched, so decoded */
/* output is identical before and after an edit.                       */
/*                                                                     */
/* Typical use:                                                        */
/*     meau_tags *t = meau_tags_read_file(path, NULL);                 */
/*     meau_tags_set_text(t, "TITLE", "New title");                    */
/*     meau_tags_remove(t, "COMMENT");                                 */
/*     meau_tags_write_file(t, path);                                  */
/*     meau_tags_free(t);                                              */
/* ------------------------------------------------------------------ */

typedef struct meau_tags meau_tags;

/* Item value kinds (same values meau_tag_item reports). */
#define MEAU_TAG_TEXT     0   /* UTF-8 text */
#define MEAU_TAG_BINARY   1   /* opaque bytes (e.g. cover art) */
#define MEAU_TAG_EXTERNAL 2   /* UTF-8 locator */

/* Result codes: 0 on success, negative on failure. */
#define MEAU_TAG_OK        0
#define MEAU_TAG_E_ARG    (-1)  /* NULL / out-of-range argument */
#define MEAU_TAG_E_NOMEM  (-2)
#define MEAU_TAG_E_KEY    (-3)  /* key not 2..255 printable ASCII, or reserved */
#define MEAU_TAG_E_VALUE  (-4)  /* bad kind, or text value is not valid UTF-8 */
#define MEAU_TAG_E_TOOBIG (-5)  /* tag would exceed the 32-bit APEv2 limits */
#define MEAU_TAG_E_IO     (-6)  /* file could not be read / written */
#define MEAU_TAG_E_NOTMEA (-7)  /* input does not start with the MEA magic */
#define MEAU_TAG_E_BADTAG (-8)  /* existing trailing tag is malformed; it is
                                   left untouched rather than overwritten */

const char *meau_tags_strerror(int err);

/* Creation.  meau_tags_new returns an empty, header-carrying set (or NULL
 * on allocation failure).  The *_read_* / from_dec functions return a deep
 * copy of the trailing tag; an input with no tag yields an empty set.  On
 * failure the *_read_* functions return NULL and store a MEAU_TAG_E_* code
 * in *err (which may be NULL); meau_tags_from_dec returns NULL. */
meau_tags *meau_tags_new(void);
meau_tags *meau_tags_from_dec(const meau_dec *d);
meau_tags *meau_tags_read_file(const char *path, int *err);
meau_tags *meau_tags_read_mem(const uint8_t *buf, size_t len, int *err);
void       meau_tags_free(meau_tags *t);

/* Inspection.  meau_tags_item returns 1 and fills the non-NULL outputs, or
 * 0 if index is out of range.  Values are always NUL-terminated (the
 * terminator is not counted in value_len) and stay valid until the set is
 * next modified.  meau_tags_find is case-insensitive (ASCII) and returns
 * the first matching index, or -1. */
int meau_tags_count(const meau_tags *t);
int meau_tags_item(const meau_tags *t, int index, const char **key,
                   const char **value, size_t *value_len, int *kind);
int meau_tags_find(const meau_tags *t, const char *key);

/* Modification.  set* replaces the value of an existing item (matched
 * case-insensitively; the stored key spelling and item order are kept and
 * any duplicate keys are dropped) or appends a new item.  A failed call
 * leaves the set unchanged.  Text/external values must be valid UTF-8;
 * embedded NULs are allowed (APEv2 multi-value). */
int meau_tags_set(meau_tags *t, const char *key, int kind,
                  const void *value, size_t len);
int meau_tags_set_text(meau_tags *t, const char *key, const char *utf8);
int meau_tags_remove(meau_tags *t, const char *key);   /* returns #removed */
int meau_tags_remove_at(meau_tags *t, int index);      /* 1 removed, 0 none */
void meau_tags_clear(meau_tags *t);

/* Serialisation: header + items + footer, as a malloc'd buffer the caller
 * releases with meau_free(). */
int  meau_tags_serialize(const meau_tags *t, uint8_t **out, size_t *out_len);
void meau_free(void *p);

/* Apply the set to a MEA file in place: the existing trailing tag (if any)
 * is replaced, otherwise a tag is appended.  An empty set removes the tag.
 * A trailing ID3v1 block that follows an APEv2 tag is preserved.  The file
 * must start with the MEA magic.  If the existing tag is malformed, or the
 * file is not MEA, the file is left untouched and an error is returned.
 *
 * The write is atomic: the new image is built in "<path>.meau-tmp" and
 * renamed over the original, so a failure never leaves a truncated file. */
int meau_tags_write_file(const meau_tags *t, const char *path);

/* Same, on a memory image: *out is a new malloc'd buffer (meau_free). */
int meau_tags_replace_mem(const uint8_t *buf, size_t len, const meau_tags *t,
                          uint8_t **out, size_t *out_len);

#ifdef __cplusplus
}
#endif
#endif
