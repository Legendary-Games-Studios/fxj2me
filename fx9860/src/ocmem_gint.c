/* fxj2me: on-chip memory backend for the fx-9750GIII (SH-4A).
 *
 * gint's linker script (fx9860g.ld) gives add-ins 4 KB of ILRAM at 0xe5200000
 * and 16 KB of XYRAM at 0xe500e000; defs/attributes.h exposes them as GILRAM
 * and GXRAM. Nothing else in this add-in uses either region, so they are the
 * only memory on the machine that is not already in the 32 KB window or the OS
 * heap.
 *
 * Each region is split into a pool plus a canary at the end. The canary is
 * filled before the first allocation and re-checked whenever the menu draws
 * its RAM line: the OS runs on the same chip and a world switch (Sys_malloc,
 * BFile I/O) may not preserve on-chip memory, so a non-zero count means the
 * OS is using it and the metadata living here is not safe.
 */
#include "ocmem.h"

#include <gint/defs/attributes.h>

#include <stdint.h>

/* 16 KB region: pool + 256-byte canary. 4 KB region: pool + 256-byte canary. */
#define XY_POOL   16128u
#define IL_POOL   3840u
#define CANARY    256u

GXRAM static uint8_t xy_pool[XY_POOL];
GXRAM static volatile uint32_t xy_canary[CANARY / 4];
GILRAM static uint8_t il_pool[IL_POOL];
GILRAM static volatile uint32_t il_canary[CANARY / 4];

static int filled;

static uint32_t canary_word(int region, unsigned i)
{
    return (region ? 0x5a5a0000u : 0xa5a50000u) ^ (i * 2654435761u);
}

static void canary_fill(void)
{
    unsigned i;

    for (i = 0; i < CANARY / 4; i++)
        xy_canary[i] = canary_word(0, i);
    for (i = 0; i < CANARY / 4; i++)
        il_canary[i] = canary_word(1, i);
}

int ocmem_regions(oc_region *out, int max)
{
    int n = 0;

    if (!filled) {
        canary_fill();
        filled = 1;
    }
    if (n < max) {
        out[n].base = xy_pool;
        out[n].size = XY_POOL;
        n++;
    }
    if (n < max) {
        out[n].base = il_pool;
        out[n].size = IL_POOL;
        n++;
    }
    return n;
}

unsigned ocmem_check(void)
{
    unsigned i, bad = 0;

    for (i = 0; i < CANARY / 4; i++)
        if (xy_canary[i] != canary_word(0, i))
            bad++;
    for (i = 0; i < CANARY / 4; i++)
        if (il_canary[i] != canary_word(1, i))
            bad++;
    return bad;
}
