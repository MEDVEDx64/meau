/* kernel_scalar.c -- portable reference-order kernels. */
#include "common.h"

#include <string.h>

#define VEC_W 0
#define KNAME(n) meau_kern_scalar_##n

#include "kernels.inc"

const meau_kern meau_kern_scalar = {
    KNAME(synth),
    KNAME(dequant),
    KNAME(noise)
};
