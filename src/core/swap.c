/* fxj2me: session swap file (see swap.h).
 *
 * Space: a small extent table (first fit, coalescing on release) in RAM; the
 * rest of the file is a bump region. The file grows lazily and is zeroed as
 * it grows, because a freed extent must not leak its old contents into the
 * next array.
 *
 * Caching: two 1 KB pages, addressed by absolute file offset. All transfers
 * go through them, so a caller reading an array sequentially pays one file
 * read per kilobyte. Dirty pages are written back when evicted and at
 * swap_end(). A page flush is a real flash write: the design keeps writes to
 * the one-off fill of a swapped array.
 */
#include "swap.h"
#include "vfs.h"

#include <string.h>

/* Static RAM on the calculator is a hard budget (the add-in links against a
 * fixed 32 KB window; the linker refuses an oversized .bss), so the cache and
 * the extent table are deliberately small: 2 x 512 B of page cache and 16
 * extents. Pages are the unit of flash I/O, so 512 B means an 11 KB array
 * costs 22 reads the first time it is scanned. */
#define SWAP_SLOTS    2
#define SWAP_MAX_EXT  16
#define SWAP_GROW     512
/* Never take more than this from storage memory. The measured requirement of
 * the largest suite here is ~30 KB of arrays; 128 KB leaves room for a bigger
 * one without letting a runaway MIDlet fill the calculator's flash. */
#define SWAP_MAX      (128u * 1024u)

typedef struct {
    uint32_t off;
    uint32_t len;
    uint8_t used;
} ext_t;

typedef struct {
    long page;              /* page index, -1 = empty */
    uint8_t dirty;
    uint8_t buf[SWAP_PAGE];
} page_t;

static vfs_file *sfile;
static char spath[64];
static int active;
static ext_t ext[SWAP_MAX_EXT];
static uint32_t bump;       /* next never-used offset */
static uint32_t fsize;      /* file size in bytes */
static size_t used_bytes;
static page_t pages[SWAP_SLOTS];
static int victim;

static long fread_at(void *dst, long off, long n)
{
    long done = 0;

    if (!sfile || off < 0 || off >= (long)fsize)
        return 0;
    if (n > (long)fsize - off)
        n = (long)fsize - off;
    if (vfs_seek(sfile, off) != off)
        return -1;
    while (done < n) {
        long r = vfs_read(sfile, (uint8_t *)dst + done, n - done);
        if (r <= 0)
            return done ? done : -1;
        done += r;
    }
    return done;
}

static long fwrite_at(const void *src, long off, long n)
{
    long done = 0;

    if (!sfile || off < 0)
        return -1;
    if (vfs_seek(sfile, off) != off)
        return -1;
    while (done < n) {
        long r = vfs_write(sfile, (const uint8_t *)src + done, n - done);
        if (r <= 0)
            return done ? done : -1;
        done += r;
    }
    return done;
}

/* Zero the range [fsize, end) and extend the file over it. */
static int extend_to(uint32_t end)
{
    uint8_t zeros[SWAP_GROW];

    memset(zeros, 0, sizeof zeros);
    while (fsize < end) {
        uint32_t chunk = end - fsize;
        if (chunk > sizeof zeros)
            chunk = sizeof zeros;
        if (fwrite_at(zeros, (long)fsize, (long)chunk) != (long)chunk)
            return -1;
        fsize += chunk;
    }
    return 0;
}

/*--- page cache --------------------------------------------------------*/

static page_t *page_get(long pno)
{
    page_t *p = NULL;
    int i;

    for (i = 0; i < SWAP_SLOTS; i++)
        if (pages[i].page == pno)
            return &pages[i];

    /* evict round-robin; a dirty page is written back first */
    p = &pages[victim];
    victim = (victim + 1) % SWAP_SLOTS;
    if (p->dirty && p->page >= 0) {
        long off = p->page * SWAP_PAGE;
        long len = (long)fsize - off;
        if (len > (long)SWAP_PAGE)
            len = (long)SWAP_PAGE;
        if (len > 0 && fwrite_at(p->buf, off, len) != len) {
            p->page = -1;
            p->dirty = 0;
            return NULL;
        }
    }
    p->page = pno;
    p->dirty = 0;
    memset(p->buf, 0, sizeof p->buf);
    /* Always read: a partially covered page may be shared with live data (the
     * allocator keeps extents page-aligned, but a short extent at the end of
     * the file still needs its zero tail). */
    {
        long off = pno * SWAP_PAGE;
        long len = (long)fsize - off;

        if (len > 0) {
            if (len > (long)SWAP_PAGE)
                len = (long)SWAP_PAGE;
            if (fread_at(p->buf, off, len) < 0) {
                p->page = -1;
                return NULL;
            }
        }
    }
    return p;
}

static void flush_all(void)
{
    int i;

    for (i = 0; i < SWAP_SLOTS; i++) {
        page_t *p = &pages[i];
        if (p->page >= 0 && p->dirty) {
            long off = p->page * SWAP_PAGE;
            long len = (long)fsize - off;
            if (len > (long)SWAP_PAGE)
                len = (long)SWAP_PAGE;
            if (len > 0)
                fwrite_at(p->buf, off, len);
        }
        p->page = -1;
        p->dirty = 0;
    }
}

/* Drop cached pages overlapping a range; dirty data there is dead. */
static void invalidate(uint32_t off, size_t n)
{
    uint32_t first = off / SWAP_PAGE;
    uint32_t last = (uint32_t)((off + n + SWAP_PAGE - 1) / SWAP_PAGE);
    int i;

    for (i = 0; i < SWAP_SLOTS; i++) {
        if (pages[i].page >= 0 && (uint32_t)pages[i].page >= first &&
            (uint32_t)pages[i].page < last)
            pages[i].page = -1;
    }
}

/*--- public ------------------------------------------------------------*/

int swap_begin(const char *path)
{
    int i;

    if (active)
        swap_end();

    /* A file here means a previous session died before it could clean up. */
    vfs_mkdir("/FXJ2ME");
    vfs_remove(path);
    sfile = vfs_open_rw(path);
    if (!sfile)
        return -1;
    {
        size_t k = strlen(path);
        if (k >= sizeof spath)
            k = sizeof spath - 1;
        memcpy(spath, path, k);
        spath[k] = 0;
    }

    for (i = 0; i < SWAP_MAX_EXT; i++)
        ext[i].used = 0;
    for (i = 0; i < SWAP_SLOTS; i++)
        pages[i].page = -1;
    bump = 0;
    fsize = 0;
    used_bytes = 0;
    victim = 0;
    active = 1;
    return 0;
}

void swap_end(void)
{
    if (!active)
        return;
    flush_all();
    vfs_close(sfile);
    sfile = NULL;
    vfs_remove(spath);
    active = 0;
    used_bytes = 0;
    fsize = 0;
    bump = 0;
}

int swap_active(void)
{
    return active;
}

void swap_reset(void)
{
    int i;

    if (!active)
        return;
    for (i = 0; i < SWAP_SLOTS; i++) {
        pages[i].page = -1;
        pages[i].dirty = 0;
    }
    for (i = 0; i < SWAP_MAX_EXT; i++)
        ext[i].used = ext[i].len = ext[i].off = 0;
    bump = 0;
    used_bytes = 0;
}

long swap_alloc(size_t n)
{
    /* Page-aligned extents: an extent never shares a page with another, so a
     * page cache slot belongs to exactly one array. */
    uint32_t want = (uint32_t)((n + SWAP_PAGE - 1) / SWAP_PAGE * SWAP_PAGE);
    uint32_t off = 0;
    int i, slot = -1;

    if (!active || want == 0)
        return -1;
    if (want > SWAP_MAX)
        return -1;

    /* first fit over freed extents */
    for (i = 0; i < SWAP_MAX_EXT; i++) {
        if (!ext[i].used && ext[i].len >= want) {
            slot = i;
            break;
        }
    }
    if (slot >= 0) {
        off = ext[slot].off;
        if (ext[slot].len - want >= 64) {
            /* keep the remainder as a smaller free extent */
            int free_slot = -1;
            for (i = 0; i < SWAP_MAX_EXT; i++)
                if (!ext[i].used) {
                    free_slot = i;
                    break;
                }
            if (free_slot >= 0) {
                ext[free_slot].off = off + want;
                ext[free_slot].len = ext[slot].len - want;
                ext[free_slot].used = 0;
                ext[slot].len = want;
            }
        }
        ext[slot].used = 1;
    } else {
        for (i = 0; i < SWAP_MAX_EXT; i++)
            if (!ext[i].used && ext[i].len == 0)
                slot = i;
        if (slot < 0)
            return -1;              /* extent table full */
        off = bump;
        if (off + want > SWAP_MAX)
            return -1;
        if (extend_to(off + want) != 0)
            return -1;
        fsize = off + want;
        bump = off + want;
        ext[slot].off = off;
        ext[slot].len = want;
        ext[slot].used = 1;
    }

    used_bytes += want;
    /* new space must read as zeros: a reused extent holds an old array */
    invalidate(off, want);
    {
        uint8_t zeros[SWAP_GROW];
        uint32_t done = 0;
        memset(zeros, 0, sizeof zeros);
        while (done < want) {
            uint32_t chunk = want - done;
            if (chunk > sizeof zeros)
                chunk = sizeof zeros;
            if (swap_write((long)off + done, zeros, (long)chunk) !=
                (long)chunk)
                return -1;
            done += chunk;
        }
    }
    return (long)off;
}

void swap_release(long off, size_t n)
{
    uint32_t want = (uint32_t)((n + SWAP_PAGE - 1) / SWAP_PAGE * SWAP_PAGE);
    int i, j;

    if (!active)
        return;
    invalidate((uint32_t)off, want);
    used_bytes = used_bytes > want ? used_bytes - want : 0;

    for (i = 0; i < SWAP_MAX_EXT; i++) {
        if (ext[i].used && ext[i].off == (uint32_t)off) {
            ext[i].used = 0;
            /* merge with the extent that starts where this one ends */
            for (j = 0; j < SWAP_MAX_EXT; j++) {
                if (!ext[j].used && ext[j].len && ext[j].off == ext[i].off + ext[i].len) {
                    ext[i].len += ext[j].len;
                    ext[j].len = 0;
                    ext[j].off = 0;
                    break;
                }
            }
            /* merge with the free extent that ends where this one starts */
            for (j = 0; j < SWAP_MAX_EXT; j++) {
                if (!ext[j].used && ext[j].len && ext[j].off + ext[j].len == ext[i].off) {
                    ext[j].len += ext[i].len;
                    ext[i].len = 0;
                    ext[i].off = 0;
                    break;
                }
            }
            return;
        }
    }
}

long swap_read(long off, void *dst, long n)
{
    uint8_t *d = dst;
    long done = 0;

    if (!active || off < 0 || n < 0)
        return -1;
    while (done < n) {
        long abs = off + done;
        long pno = abs / SWAP_PAGE;
        long in = abs % SWAP_PAGE;
        long chunk = SWAP_PAGE - in;
        page_t *p;

        if (chunk > n - done)
            chunk = n - done;
        p = page_get(pno);
        if (!p)
            return -1;
        memcpy(d + done, p->buf + in, (size_t)chunk);
        done += chunk;
    }
    return done;
}

long swap_write(long off, const void *src, long n)
{
    const uint8_t *s = src;
    long done = 0;

    if (!active || off < 0 || n < 0)
        return -1;
    if ((uint32_t)(off + n) > fsize && extend_to((uint32_t)(off + n)) != 0)
        return -1;
    while (done < n) {
        long abs = off + done;
        long pno = abs / SWAP_PAGE;
        long in = abs % SWAP_PAGE;
        long chunk = SWAP_PAGE - in;
        page_t *p;

        if (chunk > n - done)
            chunk = n - done;
        p = page_get(pno);
        if (!p)
            return -1;
        memcpy(p->buf + in, s + done, (size_t)chunk);
        p->dirty = 1;
        done += chunk;
    }
    return done;
}

size_t swap_used(void)
{
    return used_bytes;
}

size_t swap_file_size(void)
{
    return fsize;
}
