/* prims.c -- tables, CRC, primitives. */
#include "common.h"

#include <math.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <pthread.h>
#endif

double meau_scale_table[128];
double meau_s3[128];
double meau_inv_p2[MEAU_NMAX + 1];
double meau_m2t[MEAU_NMAX + 1];
double meau_multt[MEAU_NMAX + 1];
double meau_coeff[512];
double meau_ct[32][64];

static const int meau_pasc_cof[512] = {
          0,      -1,      -1,      -1,      -1,      -1,      -1,      -2,
         -2,      -2,      -2,      -3,      -3,      -4,      -4,      -5,
         -5,      -6,      -7,      -7,      -8,      -9,     -10,     -11,
        -13,     -14,     -16,     -17,     -19,     -21,     -24,     -26,
        -29,     -31,     -35,     -38,     -41,     -45,     -49,     -53,
        -58,     -63,     -68,     -73,     -79,     -85,     -91,     -97,
       -104,    -111,    -117,    -125,    -132,    -139,    -147,    -154,
       -161,    -169,    -176,    -183,    -190,    -196,    -202,    -208,
        213,     218,     222,     225,     227,     228,     228,     227,
        224,     221,     215,     208,     200,     189,     177,     163,
        146,     127,     106,      83,      57,      29,      -2,     -36,
        -72,    -111,    -153,    -197,    -244,    -294,    -347,    -401,
       -459,    -519,    -581,    -645,    -711,    -779,    -848,    -919,
       -991,   -1064,   -1137,   -1210,   -1283,   -1356,   -1428,   -1498,
      -1567,   -1634,   -1698,   -1759,   -1817,   -1870,   -1919,   -1962,
      -2001,   -2032,   -2057,   -2075,   -2085,   -2087,   -2080,   -2063,
       2037,    2000,    1952,    1893,    1822,    1739,    1644,    1535,
       1414,    1280,    1131,     970,     794,     605,     402,     185,
        -45,    -288,    -545,    -814,   -1095,   -1388,   -1692,   -2006,
      -2330,   -2663,   -3004,   -3351,   -3705,   -4063,   -4425,   -4788,
      -5153,   -5517,   -5879,   -6237,   -6589,   -6935,   -7271,   -7597,
      -7910,   -8209,   -8491,   -8755,   -8998,   -9219,   -9416,   -9585,
      -9727,   -9838,   -9916,   -9959,   -9966,   -9935,   -9863,   -9750,
      -9592,   -9389,   -9139,   -8840,   -8492,   -8092,   -7640,   -7134,
       6574,    5959,    5288,    4561,    3776,    2935,    2037,    1082,
         70,    -998,   -2122,   -3300,   -4533,   -5818,   -7154,   -8540,
      -9975,  -11455,  -12980,  -14548,  -16155,  -17799,  -19478,  -21189,
     -22929,  -24694,  -26482,  -28289,  -30112,  -31947,  -33791,  -35640,
     -37489,  -39336,  -41176,  -43006,  -44821,  -46617,  -48390,  -50137,
     -51853,  -53534,  -55178,  -56778,  -58333,  -59838,  -61289,  -62684,
     -64019,  -65290,  -66494,  -67629,  -68692,  -69679,  -70590,  -71420,
     -72169,  -72835,  -73415,  -73908,  -74313,  -74630,  -74856,  -74992,
      75038,   74992,   74856,   74630,   74313,   73908,   73415,   72835,
      72169,   71420,   70590,   69679,   68692,   67629,   66494,   65290,
      64019,   62684,   61289,   59838,   58333,   56778,   55178,   53534,
      51853,   50137,   48390,   46617,   44821,   43006,   41176,   39336,
      37489,   35640,   33791,   31947,   30112,   28289,   26482,   24694,
      22929,   21189,   19478,   17799,   16155,   14548,   12980,   11455,
       9975,    8540,    7154,    5818,    4533,    3300,    2122,     998,
        -70,   -1082,   -2037,   -2935,   -3776,   -4561,   -5288,   -5959,
       6574,    7134,    7640,    8092,    8492,    8840,    9139,    9389,
       9592,    9750,    9863,    9935,    9966,    9959,    9916,    9838,
       9727,    9585,    9416,    9219,    8998,    8755,    8491,    8209,
       7910,    7597,    7271,    6935,    6589,    6237,    5879,    5517,
       5153,    4788,    4425,    4063,    3705,    3351,    3004,    2663,
       2330,    2006,    1692,    1388,    1095,     814,     545,     288,
         45,    -185,    -402,    -605,    -794,    -970,   -1131,   -1280,
      -1414,   -1535,   -1644,   -1739,   -1822,   -1893,   -1952,   -2000,
       2037,    2063,    2080,    2087,    2085,    2075,    2057,    2032,
       2001,    1962,    1919,    1870,    1817,    1759,    1698,    1634,
       1567,    1498,    1428,    1356,    1283,    1210,    1137,    1064,
        991,     919,     848,     779,     711,     645,     581,     519,
        459,     401,     347,     294,     244,     197,     153,     111,
         72,      36,       2,     -29,     -57,     -83,    -106,    -127,
       -146,    -163,    -177,    -189,    -200,    -208,    -215,    -221,
       -224,    -227,    -228,    -228,    -227,    -225,    -222,    -218,
        213,     208,     202,     196,     190,     183,     176,     169,
        161,     154,     147,     139,     132,     125,     117,     111,
        104,      97,      91,      85,      79,      73,      68,      63,
         58,      53,      49,      45,      41,      38,      35,      31,
         29,      26,      24,      21,      19,      17,      16,      14,
         13,      11,      10,       9,       8,       7,       7,       6,
          5,       5,       4,       4,       3,       3,       2,       2,
          2,       2,       1,       1,       1,       1,       1,       1
};

static uint16_t crc16_tab[256];
static uint32_t crc32_tab[8][256];

/* Builds every lookup table.  Runs exactly once, via meau_tables_init(). */
static void tables_build(void)
{
    int i, k, m, sf;
    const double base[3] = {
        1.0,
        0x1.965fea53d6e3dp-1,
        0x1.428a2f98d728bp-1
    };
    for (sf = 0; sf < 128; sf++) {
        meau_scale_table[sf] = ldexp(base[sf % 3], 1 - sf / 3);
        meau_s3[sf] = 1.7320508075688772 * meau_scale_table[sf];
    }
    /* n is validated to 2..NMAX everywhere; fill only the used range so
     * the 1u << (n-1) shift never goes negative. */
    meau_inv_p2[0] = 0.0;
    meau_inv_p2[1] = 0.0;
    meau_m2t[0] = 0.0;
    meau_m2t[1] = 0.0;
    meau_multt[0] = 0.0;
    meau_multt[1] = 0.0;
    for (i = MEAU_NMIN; i <= MEAU_NMAX; i++) {
        meau_inv_p2[i] = 1.0 / (double)(1u << (i - 1));
        meau_m2t[i] = 2.0 / (double)(1u << i);
        meau_multt[i] = 1.0 + 1.0 / ((double)(1u << i) - 1.0);
    }
    for (i = 0; i < 512; i++)
        meau_coeff[i] = (double)meau_pasc_cof[i] / 65536.0;
    for (m = 0; m < 32; m++)
        for (k = 0; k < 64; k++)
            meau_ct[m][k] = cos((double)(k + 16) * (double)(2 * m + 1) *
                                3.14159265358979323846 / 64.0);
    {
        int b, r;
        for (b = 0; b < 256; b++) {
            uint16_t c = (uint16_t)(b << 8);
            for (r = 0; r < 8; r++)
                c = (uint16_t)((c & 0x8000u) ? ((c << 1) ^ 0x1021u) : (c << 1));
            crc16_tab[b] = c;
        }
        for (b = 0; b < 256; b++) {
            uint32_t c = (uint32_t)b;
            for (r = 0; r < 8; r++)
                c = (c & 1u) ? ((c >> 1) ^ 0xEDB88320u) : (c >> 1);
            crc32_tab[0][b] = c;
        }
        for (k = 1; k < 8; k++)
            for (b = 0; b < 256; b++)
                crc32_tab[k][b] = (crc32_tab[k - 1][b] >> 8) ^ crc32_tab[0][crc32_tab[k - 1][b] & 0xFF];
    }
}

/* Thread-safe one-time initialisation: concurrent callers block until the
 * tables are fully built, so no thread can observe a partial table. */
#if defined(_WIN32)
static INIT_ONCE g_tables_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK tables_once_cb(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
    (void)once; (void)param; (void)ctx;
    tables_build();
    return TRUE;
}

void meau_tables_init(void)
{
    InitOnceExecuteOnce(&g_tables_once, tables_once_cb, NULL, NULL);
}
#else
static pthread_once_t g_tables_once = PTHREAD_ONCE_INIT;

void meau_tables_init(void)
{
    pthread_once(&g_tables_once, tables_build);
}
#endif

uint16_t meau_crc16(const uint8_t *d, size_t n)
{
    const uint16_t *tab = crc16_tab;
    uint16_t crc = 0xFFFF;
    size_t i;
    meau_tables_init();
    for (i = 0; i < n; i++)
        crc = (uint16_t)((crc << 8) ^ tab[((crc >> 8) ^ d[i]) & 0xFF]);
    return crc;
}

uint32_t meau_crc32(const uint8_t *d, size_t n)
{
    uint32_t (*tab)[256] = crc32_tab;
    uint32_t crc = 0xFFFFFFFFu;
    size_t i = 0;
    (void)i;
    meau_tables_init();
    while (n >= 8) {
        uint32_t a = crc ^ ((uint32_t)d[0] | ((uint32_t)d[1] << 8) |
                   ((uint32_t)d[2] << 16) | ((uint32_t)d[3] << 24));
        crc = tab[7][a & 0xFF] ^ tab[6][(a >> 8) & 0xFF] ^
              tab[5][(a >> 16) & 0xFF] ^ tab[4][(a >> 24) & 0xFF] ^
              tab[3][d[4]] ^ tab[2][d[5]] ^ tab[1][d[6]] ^ tab[0][d[7]];
        d += 8; n -= 8; i += 8;
    }
    while (n--)
        crc = (crc >> 8) ^ tab[0][(crc ^ *d++) & 0xFF];
    return crc ^ 0xFFFFFFFFu;
}

uint32_t meau_lowbias32(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}
