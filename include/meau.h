/* meau.h -- libmeau, a fast conforming MEAv2 decoder. */
#ifndef MEAU_H
#define MEAU_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Format limits. */
#define MEAU_MAX_ELEMENTS 256   /* max coding elements in one stream */
#define MEAU_MAX_CHANNELS 512   /* max total output channels */

/* Library version (not the MEA bitstream version; for that see
 * meau_info.version). */
#define MEAU_VERSION_MAJOR 1
#define MEAU_VERSION_MINOR 2
#define MEAU_VERSION_MICRO 0

/* ------------------------------------------------------------------- */
/* Stream information                                                  */
/*                                                                     */
/* Filled by meau_get_info().  The first group of fields is copied     */
/* from the CONFIG packet (with the END packet's total, if present);   */
/* the second group is derived by the decoder when the stream is       */
/* opened.  All values are fixed after open.                           */
/*                                                                     */
/* Terminology: a "sample" is one value for EACH channel at one time   */
/* instant, i.e. an array of n_channels values (as in PCM).  A "block" */
/* is 32 samples; the bitstream is organised in blocks.  A bitstream   */
/* "frame" packet is a group of blocks; n_frames counts those packets. */
/* ------------------------------------------------------------------- */
typedef struct {
    /* --- from CONFIG --- */
    uint8_t  version;          /* MEA bitstream version (2) */
    uint32_t sample_rate;      /* Hz, never 0 */
    uint8_t  n_elements;       /* number of coding elements, 1..255 */
    uint8_t  element_type[MEAU_MAX_ELEMENTS];
                               /* per element: 0 = single channel,
                                * 1 = channel pair (2 channels).  Only
                                * the first n_elements entries are valid. */
    uint16_t layout;           /* channel layout code, exactly as stored in
                                * CONFIG (e.g. 0x0003 for stereo); the
                                * library does not interpret it */
    uint8_t  default_blocks;   /* default frame length in blocks, used by
                                * frame packets that do not carry their own */
    uint8_t  n_max;            /* largest quantiser width used, 2..15 */
    uint8_t  source_bits;      /* bit depth of the original audio: 8, 16, 24
                                * or 32; 0 if unknown/unrecognised.  See
                                * meau_default_bits() for a usable value. */
    uint8_t  source_flags;     /* bit 0 set: original was floating point;
                                * other bits are format-defined and are not
                                * interpreted by the library */
    uint8_t  index_group;      /* seek-index grouping value from CONFIG,
                                * informational only */
    uint64_t total_samples;    /* stream length in samples as declared
                                * by CONFIG, replaced by the END packet's
                                * value when that is non-zero.  0 = unknown */
    uint32_t skip_samples;     /* encoder/filterbank delay: samples at the
                                * start of the decoded stream that are
                                * discarded and never returned by the read
                                * functions.  Clamped to what the stream can
                                * actually synthesise. */
    uint32_t nominal_bitrate;  /* bits per second; 0 = not specified */
    uint16_t preroll_blocks;   /* blocks the decoder must run before a seek
                                * target to warm up the filterbank; 0 means
                                * "use the default of 16" */

    /* --- derived by the decoder --- */
    uint64_t n_samples;        /* length of the decoded output in samples
                                * (one per time instant): total_samples when
                                * known, otherwise estimated from the frame
                                * table minus skip_samples */
    uint32_t n_channels;       /* total output channels (a pair counts 2);
                                * at most MEAU_MAX_CHANNELS.  Output buffers
                                * are interleaved, with this many values per
                                * sample. */
    uint64_t n_frames;         /* number of frame packets found in the
                                * stream (not audio samples) */
    int      seekable;         /* non-zero if meau_seek() can be used */
    int      tagged;           /* non-zero if a valid trailing APEv2 tag
                                * was found */
} meau_info;

/* ------------------------------------------------------------------- */
/* Decoding                                                            */
/*                                                                     */
/* A meau_dec is an opaque decoder handle.  It is NOT thread-safe:     */
/* do not use one handle from several threads at once.                 */
/*                                                                     */
/* Typical use:                                                        */
/*     meau_dec *d = meau_open_file(path);                             */
/*     if (!d) { fprintf(stderr, "%s\n", meau_open_error()); ... }     */
/*     meau_info info;                                                 */
/*     meau_get_info(d, &info);                                        */
/*     double *pcm = malloc(4096 * info.n_channels * sizeof *pcm);     */
/*     size_t got;                                                     */
/*     while ((got = meau_read_f64(d, pcm, 4096)) > 0)                 */
/*         consume(pcm, got);          // got is in samples            */
/*     meau_close(d);                                                  */
/* ------------------------------------------------------------------- */

typedef struct meau_dec meau_dec;

/* Open a stream held in memory.
 *
 *   buf, len  the complete MEA file image.  Leading junk before the MEA
 *             magic is skipped.  len must be at least 16.
 *
 * Returns a new decoder, or NULL on failure (see meau_open_error()).
 * The whole stream is scanned here (CONFIG, seek table, frame index,
 * trailing tag), so the cost is linear in len; damaged packets are
 * skipped and counted in meau_errors().
 *
 * Ownership: the decoder does NOT copy buf.  The caller must keep buf
 * allocated and unmodified until meau_close() has been called; tag
 * strings returned by meau_tag_item() also point into it.  The caller
 * remains responsible for freeing buf afterwards. */
meau_dec *meau_open_mem(const uint8_t *buf, size_t len);

/* Open a stream from a file.  The whole file is read into memory, which
 * the decoder owns and frees in meau_close(); the file itself is closed
 * before this function returns.  Returns NULL on failure (cannot open,
 * out of memory, or not a valid MEA stream); see meau_open_error(). */
meau_dec *meau_open_file(const char *path);

/* Release a decoder and everything it owns.  d may be NULL (no-op).
 * After this call every pointer obtained from d (tag keys and values)
 * is invalid.  For meau_open_mem() handles the caller's buffer is not
 * freed. */
void      meau_close(meau_dec *d);

/* Human-readable reason for the most recent failed meau_open_mem() or
 * meau_open_file() call.  Returns a pointer to a static 256-byte buffer
 * that is overwritten by the next failure and is NOT cleared by
 * success, so only call it right after an open returned NULL.  The
 * buffer is shared by all threads; do not free it. */
const char *meau_open_error(void);

/* Copy the stream information into *info (see meau_info).
 * Returns 0 on success, -1 if d or info is NULL. */
int meau_get_info(const meau_dec *d, meau_info *info);

/* Non-zero if meau_seek() can be used on this stream (same as
 * meau_info.seekable), 0 otherwise or if d is NULL. */
int meau_can_seek(const meau_dec *d);

/* Reposition the decoder so the next read starts at `sample`.
 *
 *   sample  zero-based position in OUTPUT samples, i.e. after
 *           skip_samples has been discounted.  0 rewinds to the start.
 *
 * Returns 0 on success and -1 if d is NULL or the stream has no frames.
 * A sample at or beyond the end of the stream is not an error: the call
 * returns 0 and the following reads return 0 (end of stream); seek to a
 * valid position to resume.  Seeking restarts the synthesis filter some
 * blocks before the target (meau_info.preroll_blocks) and discards the
 * excess, so a seek costs a little decoding work but is sample-exact
 * and gives the same output as decoding straight through. */
int meau_seek(meau_dec *d, uint64_t sample);

/* Current position: the index, in output samples, of the next
 * sample that a read function will return.  Starts at 0, advances
 * with every read, and is set by meau_seek().  Returns 0 if d is NULL. */
uint64_t meau_tell(const meau_dec *d);

/* ------------------------------------------------------------------- */
/* Reading PCM                                                         */
/*                                                                     */
/* meau_read_* functions share the contract:                           */
/*                                                                     */
/*   d        decoder handle                                           */
/*   out      caller buffer for at least `samples * n_channels` values */
/*            Output is interleaved: sample 0 ch 0, sample 0 ch 1,     */
/*            ..., sample 1 ch 0, ...                                  */
/*   samples  maximum number of samples to produce                     */
/*                                                                     */
/* Return value: the number of samples actually written to out.        */
/* It is less than `samples` only at end of the stream (or after an    */
/* unrecoverable error), and 0 means end of stream (also returned if d */
/* is NULL).  Call in a loop until 0 to decode a whole stream.  After  */
/* the end, reads keep returning 0 until meau_seek() is called.        */
/*                                                                     */
/* Output starts after skip_samples and ends at total_samples, so the  */
/* total returned equals meau_info.n_samples (when the stream is       */
/* intact).  A damaged frame is skipped, produces no output and is     */
/* counted by meau_errors().  The decoded signal is the same whichever */
/* read function is used; only the sample format differs.              */
/*                                                                     */
/* Thread safety: not safe on one handle from several threads.  The    */
/* f32/s16/s24/s32 variants additionally use a static scratch buffer,  */
/* so they must not run concurrently even on different handles.        */
/* ------------------------------------------------------------------- */

/* 64-bit float, nominal full scale +-1.0.  Values are not clipped, so
 * they may slightly exceed +-1.0. */
size_t meau_read_f64(meau_dec *d, double *out, size_t samples);

/* 32-bit float, nominal full scale +-1.0; the f64 value converted to
 * float.  Not clipped. */
size_t meau_read_f32(meau_dec *d, float *out, size_t samples);

/* Signed 16-bit PCM: value * 32768, rounded to nearest (halves away
 * from zero) and clamped to -32768..32767. */
size_t meau_read_s16(meau_dec *d, int16_t *out, size_t samples);

/* Signed 24-bit PCM stored in the low 24 bits of an int32_t (not
 * shifted up): value * 8388608, rounded and clamped to
 * -8388608..8388607. */
size_t meau_read_s24(meau_dec *d, int32_t *out, size_t samples);

/* Signed 32-bit PCM: value * 2147483648, rounded and clamped to
 * -2147483648..2147483647. */
size_t meau_read_s32(meau_dec *d, int32_t *out, size_t samples);

/* Suggested integer output bit depth for this stream: meau_info.
 * source_bits if it is 8, 16 or 24, otherwise 24 (including for 32-bit
 * and unknown sources, and when d is NULL).  Only a hint: there is no
 * 8-bit read function, so use meau_read_s16() for a result of 8. */
int meau_default_bits(const meau_dec *d);

/* Number of damaged or unusable packets/frames met so far, counted
 * during open (scan) and during reading, cumulative since open.  0
 * means the stream decoded cleanly.  Check it after the last read.
 * Returns 0 if d is NULL. */
uint64_t meau_errors(const meau_dec *d);

/* ------------------------------------------------------------------- */
/* Tags of an open decoder (read-only view)                            */
/*                                                                     */
/* These expose the trailing APEv2 tag found when the stream was       */
/* opened.  They cannot modify anything; to edit tags use meau_tags    */
/* below (meau_tags_from_dec() makes an editable copy).                */
/* ------------------------------------------------------------------- */

/* Number of tag items, 0 if the stream has no valid tag or d is NULL. */
int meau_tag_count(const meau_dec *d);

/* Fetch tag item `index` (0 .. meau_tag_count()-1).
 *
 *   key        out: NUL-terminated key, ASCII (may be NULL to skip)
 *   value      out: the item's bytes (may be NULL to skip)
 *   value_len  out: length of value in bytes (may be NULL to skip)
 *   kind       out: MEAU_TAG_TEXT / _BINARY / _EXTERNAL (may be NULL)
 *
 * Returns 1 and fills the non-NULL outputs, or 0 (outputs untouched) if
 * d is NULL or index is out of range.
 *
 * Unlike meau_tags_item(), value is NOT guaranteed to be
 * NUL-terminated: it points straight into the stream data, so always
 * use value_len.  Text values are not validated as UTF-8 here, and may
 * contain embedded NULs (multi-value).  key and value stay valid until
 * meau_close(), and, for meau_open_mem(), as long as the caller's
 * buffer does. */
int meau_tag_item(const meau_dec *d, int index, const char **key,
                  const char **value, size_t *value_len, int *kind);

/* ------------------------------------------------------------------- */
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
/* ------------------------------------------------------------------- */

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

/* Short English description of a MEAU_TAG_* code ("ok" for 0).  Returns
 * a pointer to a static string that must not be freed or modified; an
 * unrecognised code gives "unknown error". */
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

/* meau_tags_set: key is a NUL-terminated ASCII string, 2..255 printable
 * characters (0x20..0x7E), and must not be "OggS", "TAG", "ID3" or
 * "MP+" (case-insensitive).  kind is MEAU_TAG_TEXT, _BINARY or
 * _EXTERNAL.  value points to len bytes, which are COPIED; value may be
 * NULL only when len is 0 (empty value).  For TEXT and EXTERNAL the
 * bytes must be strict UTF-8 (no overlongs, surrogates or code points
 * above U+10FFFF); BINARY accepts anything.  Returns MEAU_TAG_OK or a
 * negative MEAU_TAG_E_* code (E_ARG, E_KEY, E_VALUE, E_NOMEM, E_TOOBIG);
 * on failure the set is unchanged. */
int meau_tags_set(meau_tags *t, const char *key, int kind,
                  const void *value, size_t len);

/* Convenience for a text item: utf8 is a NUL-terminated string (copied,
 * terminator not stored).  Returns MEAU_TAG_E_ARG if utf8 is NULL;
 * otherwise as meau_tags_set() with kind MEAU_TAG_TEXT. */
int meau_tags_set_text(meau_tags *t, const char *key, const char *utf8);

/* Remove every item whose key matches (ASCII case-insensitive).
 * Returns the number removed (0 if none, or if t or key is NULL). */
int meau_tags_remove(meau_tags *t, const char *key);

/* Remove the item at `index`.  Returns 1 if removed, 0 if t is NULL or
 * index is out of range.  Later items shift down by one, so indices
 * (and pointers from meau_tags_item) obtained earlier are invalidated. */
int meau_tags_remove_at(meau_tags *t, int index);

/* Remove all items.  The set stays usable; writing an empty set to a
 * file or memory image removes the tag from it. */
void meau_tags_clear(meau_tags *t);

/* Serialisation: header + items + footer, as a malloc'd buffer the caller
 * releases with meau_free(). */
/* On success returns MEAU_TAG_OK, with *out set to the new buffer and
 * *out_len to its size.  On failure *out is NULL and *out_len is 0.
 * Errors: MEAU_TAG_E_ARG (NULL argument), _TOOBIG, _NOMEM.  An empty
 * set still serialises to a valid tag containing zero items (header and
 * footer only); to remove a tag from a file use meau_tags_write_file()
 * or meau_tags_replace_mem(), which treat an empty set as "no tag".
 * The same ownership rule (release with meau_free()) applies to every
 * buffer returned through an `out` parameter in this API. */
int  meau_tags_serialize(const meau_tags *t, uint8_t **out, size_t *out_len);

/* Release memory returned by this library (e.g. from
 * meau_tags_serialize or meau_tags_replace_mem).  NULL is allowed.  Use
 * this rather than free() so the library and caller may use different
 * C runtimes (as on Windows). */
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
