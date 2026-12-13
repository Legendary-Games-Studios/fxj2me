/* fxj2me: null on-chip memory backend for hosts and tests.
 *
 * The device backend (fx9860/src/ocmem_gint.c) hands over the SH-4A's ILRAM
 * and XYRAM. A host has no such memory, so this reports no regions and every
 * meta_* allocation falls through to malloc().
 *
 * For testing the routing itself, FJ2ME_OCMEM_KB=N makes N KB available from
 * mmap() instead. That deliberately bypasses malloc: the host device model in
 * tools links with --wrap=malloc, and a pool carved out of the arena it is
 * supposed to relieve would measure nothing.
 */
#define _DEFAULT_SOURCE
#include "ocmem.h"

#include <stdlib.h>
#include <sys/mman.h>

static void *pool;
static size_t pool_size;
static int tried;

int ocmem_regions(oc_region *out, int max)
{
    if (!tried) {
        const char *s = getenv("FJ2ME_OCMEM_KB");
        long kb = s ? atol(s) : 0;

        tried = 1;
        if (kb > 0) {
            size_t n = (size_t)kb * 1024;
            void *p = mmap(NULL, n, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

            if (p != MAP_FAILED) {
                pool = p;
                pool_size = n;
            }
        }
    }
    if (!pool || max < 1)
        return 0;
    out[0].base = pool;
    out[0].size = pool_size;
    return 1;
}

unsigned ocmem_check(void)
{
    return 0;               /* no OS sharing a host's memory */
}
