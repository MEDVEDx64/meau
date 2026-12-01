/* difftest.c -- differential test driver.
 *
 * Generates randomised valid MEA v2 streams with gentest (built against the
 * reference implementation), decodes each with the libmeau CLI and with the
 * reference meatool CLI, and requires byte-identical WAV output.  Additionally
 * checks that libmeau's --seek output equals its own sequential decode
 * truncated at the seek point (SPEC 12: seek must be bit-identical).
 *
 * usage: difftest GENTEST MEATOOL MEAUCLI TMPDIR [SEEDS]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
static const char SEP = '\\';
#else
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
static const char SEP = '/';
#endif

static int run_cmd(char *const argv[])
{
#ifdef _WIN32
    return (int)_spawnv(_P_WAIT, argv[0], argv);
#else
    pid_t pid = fork();
    int status = 0;
    if (pid < 0) return -1;
    if (pid == 0) {
        execvp(argv[0], argv);
        _exit(127);
    }
    if (waitpid(pid, &status, 0) < 0) return -1;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return 1;
#endif
}

/* WAV geometry: frames and bytes/frame from the fmt chunk; -1 on error */
static long wav_frames(const char *path, long *bytes_per_frame)
{
    FILE *f = fopen(path, "rb");
    unsigned char h[44];
    int nch, bits;
    long sz;
    *bytes_per_frame = 0;
    if (!f) return -1;
    if (fread(h, 1, 44, f) != 44) { fclose(f); return -1; }
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fclose(f);
    if (memcmp(h, "RIFF", 4) != 0) return -1;
    nch = h[22] | (h[23] << 8);
    bits = h[34] | (h[35] << 8);
    if (nch < 1 || (bits != 16 && bits != 24 && bits != 32) || sz < 44)
        return -1;
    *bytes_per_frame = nch * (bits / 8);
    return (sz - 44) / (*bytes_per_frame);
}

static int wav_cmp_range(const char *seek_wav, const char *full_wav,
                         long first_sample, int bytes_per_sample)
{
    /* require seek_wav's PCM == full_wav's PCM starting at first_sample */
    FILE *a = fopen(seek_wav, "rb"), *b = fopen(full_wav, "rb");
    long off = 44 + first_sample * bytes_per_sample;
    int ca, cb, ok = 1;
    if (!a || !b) { if (a) fclose(a); if (b) fclose(b); return 0; }
    fseek(a, 44, SEEK_SET);
    fseek(b, off, SEEK_SET);
    for (;;) {
        ca = fgetc(a); cb = fgetc(b);
        if (ca == EOF && cb == EOF) break;
        if (ca != cb) { ok = 0; break; }
    }
    fclose(a); fclose(b);
    return ok;
}

static void make_path(char *buf, size_t cap, const char *dir, const char *name)
{
    snprintf(buf, cap, "%s%c%s", dir, SEP, name);
}

int main(int argc, char **argv)
{
    const char *gentest, *meatool, *meaucli, *dir;
    int seeds = 40, i, fails = 0;
    long skip;

    if (argc < 5) {
        fprintf(stderr, "usage: difftest GENTEST MEATOOL MEAUCLI TMPDIR [SEEDS]\n");
        return 2;
    }
    gentest = argv[1];
    meatool = argv[2];
    meaucli = argv[3];
    dir = argv[4];
    if (argc > 5) seeds = atoi(argv[5]);
    if (seeds < 1) seeds = 1;

    for (i = 0; i < seeds; i++) {
        int seed = 1 + (i * 7919) % 100000;
        char dt_mea[4096], mine[4096], ref[4096], seekw[4096];
        char seedbuf[16], seekbuf[32];
        long S, n_mine, n_ref;

        skip = (i % 4 == 0) ? 481 : (i % 4 == 1) ? 0 : (i % 4 == 2) ? 32 : 100;
        {
            static char gen_env[64];
            snprintf(gen_env, sizeof gen_env, "GEN_SKIP=%ld", skip);
#ifdef _WIN32
            _putenv(gen_env);
#else
            putenv(gen_env);
#endif
        }
        snprintf(seedbuf, sizeof seedbuf, "%d", seed);
        make_path(dt_mea, sizeof dt_mea, dir, "dt.mea");

        {
            char *gen_argv[] = { (char *)gentest, seedbuf, dt_mea, NULL };
            if (run_cmd(gen_argv) != 0) {
                printf("gen fail seed %d\n", seed);
                fails++;
                continue;
            }
        }

        make_path(mine, sizeof mine, dir, "dt_mine.wav");
        make_path(ref, sizeof ref, dir, "dt_ref.wav");

        {
            char *meau_argv[] = { (char *)meaucli, dt_mea, mine, NULL };
            if (run_cmd(meau_argv) != 0) {
                printf("meau fail seed %d\n", seed);
                fails++;
                continue;
            }
        }
        {
            char *ref_argv[] = { (char *)meatool, dt_mea, ref, NULL };
            if (run_cmd(ref_argv) != 0) {
                printf("meatool fail seed %d\n", seed);
                fails++;
                continue;
            }
        }

        {
            long bf;
            n_mine = wav_frames(mine, &bf);
            n_ref  = wav_frames(ref, &bf);
        }
        if (n_mine != n_ref) {
            printf("MISMATCH seed %d: frames %ld vs %ld\n", seed, n_mine, n_ref);
            fails++;
            continue;
        }
        {
            FILE *a = fopen(mine, "rb"), *b = fopen(ref, "rb");
            int ca, cb, same = 1;
            while (a && b) {
                ca = fgetc(a); cb = fgetc(b);
                if (ca != cb) { same = (ca == EOF && cb == EOF); break; }
                if (ca == EOF) break;
            }
            if (a) fclose(a);
            if (b) fclose(b);
            if (!same) { printf("MISMATCH seed %d (bytes)\n", seed); fails++; continue; }
        }

        /* seek property: --seek S == full decode from sample S */
        if (n_mine > 4) {
            long bpf;
            wav_frames(mine, &bpf);
            make_path(seekw, sizeof seekw, dir, "dt_seek.wav");

            S = n_mine / 3;
            snprintf(seekbuf, sizeof seekbuf, "%ld", S);
            {
                char *seek_argv[] = {
                    (char *)meaucli, "--seek", seekbuf, dt_mea, seekw, NULL
                };
                if (run_cmd(seek_argv) != 0) {
                    printf("seek fail seed %d at %ld\n", seed, S);
                    fails++;
                    continue;
                }
            }
            if (!wav_cmp_range(seekw, mine, S, bpf)) {
                printf("SEEK MISMATCH seed %d at %ld\n", seed, S);
                fails++;
                continue;
            }

            S = (2 * n_mine) / 3;
            snprintf(seekbuf, sizeof seekbuf, "%ld", S);
            {
                char *seek_argv[] = {
                    (char *)meaucli, "--seek", seekbuf, dt_mea, seekw, NULL
                };
                if (run_cmd(seek_argv) != 0) {
                    printf("seek fail seed %d at %ld\n", seed, S);
                    fails++;
                    continue;
                }
            }
            if (!wav_cmp_range(seekw, mine, S, bpf)) {
                printf("SEEK MISMATCH seed %d at %ld\n", seed, S);
                fails++;
            }
        }
    }
    if (fails) { printf("difftest: %d failure(s)\n", fails); return 1; }
    printf("difftest: %d seeds identical (decode + seek)\n", seeds);
    return 0;
}
