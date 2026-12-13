/* fxj2me: allocator for class metadata, backed by on-chip memory when the
 * platform has any.
 *
 * The SH-4A in the fx-9750GIII/9860G family has 4 KB of ILRAM and 16 KB of
 * XYRAM that gint exposes to add-ins (GILRAM/GXRAM). That memory is not part
 * of the 32 KB userspace window or the OS heap, so metadata parked there is
 * budget the VM did not have before. Hosts have no such memory: the null
 * backend reports no regions and every allocation falls through to malloc().
 *
 * The contract is deliberately malloc-shaped: a failed meta_alloc() is a
 * caller bug, not a hint, because meta_* never returns NULL when the regular
 * heap can serve the request. */
#ifndef FJ2ME_OCMEM_H
#define FJ2ME_OCMEM_H

#include <stddef.h>

typedef struct oc_region {
    void *base;
    size_t size;
} oc_region;

/* Platform backend: fill up to `max` regions and return how many (0 when the
 * platform has no usable on-chip memory). Called once. */
int ocmem_regions(oc_region *out, int max);

/* Platform backend: count of corrupted canary words, 0 when intact. The OS
 * shares the chip, so this is the only way to know the region is still ours. */
unsigned ocmem_check(void);

void *meta_alloc(size_t n);
void *meta_zalloc(size_t count, size_t size);
void *meta_realloc(void *p, size_t n);
void meta_free(void *p);

size_t ocmem_capacity(void);
size_t ocmem_used(void);

#endif
