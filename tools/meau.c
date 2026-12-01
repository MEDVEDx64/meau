/* meau.c -- CLI frontend for libmeau. */
#include "meau.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _MSC_VER
#   include <io.h>
#   include <fcntl.h>
#   define access _access
#   define F_OK 0
#else
#   include <unistd.h>
#endif

#define MEAU_CLI_VER "1.0"

static void wr_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
}
static void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static void version(void) {
    fprintf(stderr,
        "meau " MEAU_CLI_VER "\n"
        "MEAv2 decoder libmeau %d.%d.%d\n",
        MEAU_VERSION_MAJOR,
        MEAU_VERSION_MINOR,
        MEAU_VERSION_MICRO);
    exit(0);
}

static void usage(void)
{
    fprintf(stderr,
        "usage: meau [options] INPUT [OUTPUT]\n"
        "  OUTPUT defaults to pipe '-'\n"
        "  -d, --decode  quick decode INPUT to wav\n"
        "  -f, --force   force overwrite\n"
        "  --info        print stream information and exit\n"
        "  --tags        list APEv2 tags\n"
        "  --float       output 32-bit float WAV\n"
        "  --bits N      PCM bits: 16, 24 or 32 (default: from stream)\n"
        "  --seek N      start decoding at user sample N\n"
        "\n"
        "  --version     print meau/libmeau version then exit\n"
        "  --help        print usage then exit\n");
    exit(1);
}

void graceful_exit(void) {
    exit(0);
}

int main(int argc, char **argv)
{
    int i, do_quick_dec = 0, force = 0, do_info = 0, do_tags = 0, is_float = 0, bits = 0;
    long long seek_sample = -1;
    const char *in = NULL, *out = NULL;
    char *outbuf = NULL;
    meau_dec *d;
    meau_info info;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--version"))
            version();
        else if (!strcmp(argv[i], "--help")) {
            atexit(graceful_exit);
            usage();
        } else if (!strcmp(argv[i], "-d") || !strcmp(argv[i], "--decode"))
            do_quick_dec = 1;
        else if (!strcmp(argv[i], "-f") || !strcmp(argv[i], "--force"))
            force = 1;
        else if (!strcmp(argv[i], "--info")) do_info = 1;
        else if (!strcmp(argv[i], "--tags")) do_tags = 1;
        else if (!strcmp(argv[i], "--float")) is_float = 1;
        else if (!strcmp(argv[i], "--bits")) {
            if (++i >= argc) usage();
            bits = atoi(argv[i]);
        } else if (!strcmp(argv[i], "--seek")) {
            if (++i >= argc) usage();
            seek_sample = atoll(argv[i]);
        } else if (argv[i][0] == '-' && argv[i][1]) usage();
        else if (!in) in = argv[i];
        else out = argv[i];
    }
    if (!in) usage();
    if (bits && bits != 16 && bits != 24 && bits != 32) usage();
    
    if (!out) {
        if (do_quick_dec) {
            size_t len = strlen(in);
            outbuf = malloc(len + 5);
            if (!outbuf) { fprintf(stderr, "meau: out of memory\n"); return 1; }
            out = outbuf;
            if (len < 5
                || !(in[len - 4] == '.'
                    && (in[len - 3] == 'm' || in[len - 3] == 'M')
                    && (in[len - 2] == 'e' || in[len - 2] == 'E')
                    && (in[len - 1] == 'a' || in[len - 1] == 'A')))
                sprintf(outbuf, "%s.wav", in);
            else {
                memcpy(outbuf, in, len - 3);
                strcpy(outbuf + len - 4, ".wav");
            }
            if (!access(out, F_OK) && !force) {
                fprintf(stderr, "Refusing to overwrite existing file (use -f/--force)\n");
                return 1;
            }
        }
        else out = "-";
    }
    else if (do_quick_dec) {
        fprintf(stderr, "Ambiguous input: both '-d' and OUTPUT present\n");
        return 1;
    }

    if (!strcmp(in, "-")) {
        uint8_t *buf = NULL;
#ifdef _MSC_VER
        _setmode(_fileno(stdin), _O_BINARY);
#endif
        size_t cap = 1 << 20, len = 0;
        buf = (uint8_t *)malloc(cap);
        if (!buf) { fprintf(stderr, "meau: out of memory\n"); return 1; }
        for (;;) {
            size_t got;
            if (len == cap) {
                uint8_t *p;
                cap *= 2;
                p = (uint8_t *)realloc(buf, cap);
                if (!p) { fprintf(stderr, "meau: out of memory\n"); return 1; }
                buf = p;
            }
            got = fread(buf + len, 1, cap - len, stdin);
            len += got;
            if (got == 0) break;
        }
        d = meau_open_mem(buf, len);
        if (!d) { fprintf(stderr, "meau: %s\n", meau_open_error()); return 1; }
    } else {
        d = meau_open_file(in);
        if (!d) { fprintf(stderr, "meau: %s\n", meau_open_error()); return 1; }
    }

    if (meau_get_info(d, &info) != 0) {
        fprintf(stderr, "meau: cannot read info\n");
        meau_close(d);
        return 1;
    }

    if (do_info || do_tags) {
        if (do_info) {
            printf("format      : MEA v%u\n", info.version);
            printf("sample rate : %u Hz\n", info.sample_rate);
            printf("channels    : %u\n", info.n_channels);
            printf("bits        : %u%s\n", info.source_bits,
                (info.source_flags & 0x01u) ? " (float)" : "");
            printf("total       : %llu samples\n",
                (unsigned long long)info.n_samples);
            printf("bitrate     : %u bit/s\n", info.nominal_bitrate);
            printf("seekable    : %s\n", info.seekable ? "yes" : "no");
            printf("tagged      : %s\n", info.tagged ? "yes" : "no");
            printf("frames      : %llu\n", (unsigned long long)info.n_frames);
        }

        if (do_tags) {
            int n = meau_tag_count(d), k;
            if (n == 0) {
                printf("no APEv2 tag\n");
            } else {
                for (k = 0; k < n; k++) {
                    const char *key, *val;
                    size_t vlen;
                    int kind;
                    if (meau_tag_item(d, k, &key, &val, &vlen, &kind)) {
                        if (kind == 0) {
                            fputs(key, stdout);
                            fputc('=', stdout);
                            fwrite(val, 1, vlen, stdout);
                            fputc('\n', stdout);
                        } else {
                            printf("%s=<%s, %u bytes>\n", key,
                                   kind == 1 ? "binary" : "external",
                                   (unsigned)vlen);
                        }
                    }
                }
            }
        }
        
        meau_close(d);
        return 0;
    }

    if (bits == 0 && !is_float) bits = meau_default_bits(d);
    if (bits == 8) bits = 16; /* WAV path: no 8-bit writer */
    if (bits == 0) bits = is_float ? 32 : 24;
    if (seek_sample >= 0) {
        if (meau_seek(d, (uint64_t)seek_sample) != 0) {
            fprintf(stderr, "meau: cannot seek to %lld\n", seek_sample);
            meau_close(d);
            return 1;
        }
    }

    {
        FILE *f = (!strcmp(out, "-")) ? stdout : fopen(out, "wb");
        if (f == stdout) {
#ifdef _MSC_VER
            _setmode(_fileno(stdout), _O_BINARY);
#endif
        }
        uint8_t h[44];
        uint64_t total_bytes = 0;
        long header_pos;
        static double pcm[4096];
        if (!f) {
            fprintf(stderr, "meau: cannot write '%s'\n", out);
            meau_close(d);
            return 1;
        }
        memset(h, 0, sizeof h);
        memcpy(h, "RIFF", 4);
        wr_le32(h + 4, 0xFFFFFFFFu);
        memcpy(h + 8, "WAVE", 4);
        memcpy(h + 12, "fmt ", 4);
        wr_le32(h + 16, 16);
        wr_le16(h + 20, (uint16_t)(is_float ? 3 : 1));
        wr_le16(h + 22, (uint16_t)info.n_channels);
        wr_le32(h + 24, info.sample_rate);
        wr_le32(h + 28, info.sample_rate * info.n_channels *
                       (uint32_t)(is_float ? 4 : bits / 8));
        wr_le16(h + 32, (uint16_t)(info.n_channels *
                                   (is_float ? 4 : bits / 8)));
        wr_le16(h + 34, (uint16_t)(is_float ? 32 : bits));
        memcpy(h + 36, "data", 4);
        wr_le32(h + 40, 0xFFFFFFFFu);
        if (fwrite(h, 1, 44, f) != 44) {
            fprintf(stderr, "meau: write error\n");
            meau_close(d);
            return 1;
        }
        header_pos = ftell(f);

        for (;;) {
            size_t got = meau_read_f64(d, pcm, 128), i2, c2;
            if (got == 0) break;
            for (i2 = 0; i2 < got; i2++) {
                for (c2 = 0; c2 < info.n_channels; c2++) {
                    double s = pcm[i2 * info.n_channels + c2];
                    uint8_t b[4];
                    if (is_float) {
                        float fv = (float)s;
                        uint32_t u;
                        memcpy(&u, &fv, 4);
                        wr_le32(b, u);
                        fwrite(b, 1, 4, f);
                        total_bytes += 4;
                    } else if (bits == 24) {
                        double t = s * 8388608.0;
                        long v;
                        if (t > 8388607.0) t = 8388607.0;
                        if (t < -8388608.0) t = -8388608.0;
                        v = (long)(t >= 0 ? t + 0.5 : t - 0.5);
                        b[0] = (uint8_t)(v & 0xFF);
                        b[1] = (uint8_t)((v >> 8) & 0xFF);
                        b[2] = (uint8_t)((v >> 16) & 0xFF);
                        fwrite(b, 1, 3, f);
                        total_bytes += 3;
                    } else if (bits == 32) {
                        double t = s * 2147483648.0;
                        long long v;
                        if (t > 2147483647.0) t = 2147483647.0;
                        if (t < -2147483648.0) t = -2147483648.0;
                        v = (long long)(t >= 0 ? t + 0.5 : t - 0.5);
                        wr_le32(b, (uint32_t)v);
                        fwrite(b, 1, 4, f);
                        total_bytes += 4;
                    } else {
                        double t = s * 32768.0;
                        long v;
                        if (t > 32767.0) t = 32767.0;
                        if (t < -32768.0) t = -32768.0;
                        v = (long)(t >= 0 ? t + 0.5 : t - 0.5);
                        wr_le16(b, (uint16_t)(v & 0xFFFF));
                        fwrite(b, 1, 2, f);
                        total_bytes += 2;
                    }
                }
            }
        }
        if (meau_errors(d))
            fprintf(stderr, "meau: %llu packet/frame errors\n",
                    (unsigned long long)meau_errors(d));
        if (fseek(f, 4, SEEK_SET) == 0) {
            wr_le32(h, (uint32_t)(total_bytes + 36));
            fwrite(h, 1, 4, f);
        }
        if (fseek(f, 40, SEEK_SET) == 0) {
            wr_le32(h, (uint32_t)total_bytes);
            fwrite(h, 1, 4, f);
        }
        (void)header_pos;
        if (f != stdout) fclose(f);
        meau_close(d);
        return 0;
    }
}
