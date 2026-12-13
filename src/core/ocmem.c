/* fxj2me: first-fit allocator over the platform's on-chip memory.
 *
 * Two regions (16 KB XYRAM, 4 KB ILRAM on this machine) are managed with
 * boundary-tagged blocks and coalesced on free. Anything that does not fit
 * falls back to malloc(), so a full on-chip pool costs speed and heap space,
 * never correctness — and metadata that was allocated on-chip is freed through
 * meta_free(), which routes by address range.
 *
 * Sizes are kept a multiple of 8 so every payload is 8-byte aligned whatever
 * its offset inside a block. The VM is single-threaded, so there is no lock.
 */
#include "ocmem.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define OC_MAX_REGIONS 4
#define OC_HDR 8u          /* block header: size + flags */
#define OC_ALIGN 8u
#define OC_INUSE 1u
#define OC_MIN_SPLIT (sizeof(oc_blk) + OC_ALIGN)

typedef struct oc_blk {
    uint32_t size;         /* total block bytes, header included */
    uint32_t flags;        /* OC_INUSE */
} oc_blk;

static oc_region regions[OC_MAX_REGIONS];
static int nregions;
static int ready;

static size_t align_up(size_t n)
{
    return (n + (OC_ALIGN - 1)) & ~(size_t)(OC_ALIGN - 1);
}

static void oc_init(void)
{
    int i;

    if (ready)
        return;
    ready = 1;
    nregions = ocmem_regions(regions, OC_MAX_REGIONS);
    if (nregions < 0)
        nregions = 0;
    for (i = 0; i < nregions; i++) {
        size_t size = regions[i].size & ~(size_t)(OC_ALIGN - 1);
        oc_blk *b;

        if (!regions[i].base || size < OC_HDR + OC_ALIGN) {
            regions[i].size = 0;
            continue;
        }
        regions[i].size = size;
        b = (oc_blk *)regions[i].base;
        b->size = (uint32_t)size;
        b->flags = 0;
    }
}

static oc_blk *blk_at(const oc_region *r, size_t off)
{
    return (oc_blk *)(void *)((uint8_t *)r->base + off);
}

static int in_region(const oc_region *r, const void *p)
{
    const uint8_t *b = (const uint8_t *)r->base;

    return b && (const uint8_t *)p >= b && (const uint8_t *)p < b + r->size;
}

static void *region_alloc(oc_region *r, size_t need)
{
    size_t off = 0;

    while (off + sizeof(oc_blk) <= r->size) {
        oc_blk *b = blk_at(r, off);

        if (!b->size)
            break;
        if (!(b->flags & OC_INUSE) && b->size >= need) {
            if (b->size >= need + OC_MIN_SPLIT) {
                oc_blk *n = blk_at(r, off + need);
                n->size = b->size - (uint32_t)need;
                n->flags = 0;
                b->size = (uint32_t)need;
            }
            b->flags |= OC_INUSE;
            return (uint8_t *)b + sizeof(oc_blk);
        }
        off += b->size;
    }
    return NULL;
}

/* Merge adjoining free blocks; called on every release. Linear, and the pool
 * is 20 KB, so the walk is never the cost that matters. */
static void region_coalesce(oc_region *r)
{
    size_t off = 0;

    while (off + sizeof(oc_blk) <= r->size) {
        oc_blk *b = blk_at(r, off);
        size_t next;

        if (!b->size)
            break;
        next = off + b->size;
        /* Only a free block may absorb its successors: merging into an
         * allocated one would swallow live memory and hand it out twice. */
        if (!(b->flags & OC_INUSE)) {
            while (next + sizeof(oc_blk) <= r->size) {
                oc_blk *n = blk_at(r, next);

                if (!n->size || (n->flags & OC_INUSE))
                    break;
                b->size += n->size;
                next += n->size;
            }
        }
        off = next;
    }
}

void *meta_alloc(size_t n)
{
    size_t need;
    int i;

    if (n == 0)
        return NULL;
    need = align_up(n) + OC_HDR;
    oc_init();
    for (i = 0; i < nregions; i++) {
        void *p;

        if (!regions[i].size)
            continue;
        p = region_alloc(&regions[i], need);
        if (p)
            return p;
    }
    return malloc(n);
}

void *meta_zalloc(size_t count, size_t size)
{
    size_t n = count * size;
    void *p = meta_alloc(n);

    if (p)
        memset(p, 0, n);
    return p;
}

void meta_free(void *p)
{
    int i;

    if (!p)
        return;
    oc_init();
    for (i = 0; i < nregions; i++) {
        oc_region *r = &regions[i];

        if (r->size && in_region(r, p)) {
            oc_blk *b = (oc_blk *)(void *)((uint8_t *)p - sizeof(oc_blk));

            b->flags &= ~OC_INUSE;
            region_coalesce(r);
            return;
        }
    }
    free(p);
}

void *meta_realloc(void *p, size_t n)
{
    int i;

    if (!p)
        return meta_alloc(n);
    if (n == 0) {
        meta_free(p);
        return NULL;
    }
    oc_init();
    for (i = 0; i < nregions; i++) {
        oc_region *r = &regions[i];

        if (r->size && in_region(r, p)) {
            oc_blk *b = (oc_blk *)(void *)((uint8_t *)p - sizeof(oc_blk));
            size_t old = b->size - OC_HDR;
            void *q;

            if (old >= n && old - n < OC_MIN_SPLIT)
                return p;               /* shrink in place: not worth a move */
            q = meta_alloc(n);
            if (!q)
                return NULL;
            memcpy(q, p, old < n ? old : n);
            meta_free(p);
            return q;
        }
    }
    return realloc(p, n);
}

size_t ocmem_capacity(void)
{
    size_t total = 0;
    int i;

    oc_init();
    for (i = 0; i < nregions; i++)
        total += regions[i].size;
    return total;
}

size_t ocmem_used(void)
{
    size_t used = 0;
    int i;

    oc_init();
    for (i = 0; i < nregions; i++) {
        oc_region *r = &regions[i];
        size_t off = 0;

        while (r->size && off + sizeof(oc_blk) <= r->size) {
            oc_blk *b = blk_at(r, off);

            if (!b->size)
                break;
            if (b->flags & OC_INUSE)
                used += b->size - OC_HDR;
            off += b->size;
        }
    }
    return used;
}
