/* fxj2me: session swap file.
 *
 * The calculator's storage memory is flash, not RAM, so this cannot make the
 * machine bigger. What it can do is give the VM somewhere to put a large
 * primitive array when the Java heap is already full: the array keeps only a
 * 16-byte header plus its file offset in RAM, and its bytes live in
 * /FXJ2ME/session.tmp. A two-page RAM cache (2 KB) serves accesses; the file
 * is only read or written when a different page is touched.
 *
 * Scope rules, all enforced by the callers:
 *   - only primitive arrays (never reference arrays: the GC must not chase
 *     bytes that are not in the heap);
 *   - only after heap_alloc() and heap_gc() have failed, so a suite that fits
 *     in RAM never swaps and its behaviour is unchanged;
 *   - pages are addressed by absolute file offset, so the cache needs no
 *     knowledge of which array owns a page.
 *
 * Lifetime: swap_begin() at start-up (removing a stale file left by a crash),
 * swap_end() when the add-in quits (close and delete). Nothing keeps the file
 * alive across sessions.
 */
#ifndef FXJ2ME_SWAP_H
#define FXJ2ME_SWAP_H

#include <stddef.h>
#include <stdint.h>

#define SWAP_PATH "/FXJ2ME/session.tmp"

/* Allocation granularity (extents are page-aligned) and cache page size.
 * Small on purpose: the calculator's static RAM is a hard budget. */
#define SWAP_PAGE 512u

/* Create (or recreate) the swap file. Returns 0 on success, -1 when storage
 * is unavailable (read-only, full, no filesystem): the VM then runs exactly
 * as before, with no swap. A stale file from a previous crash is removed
 * first. */
int swap_begin(const char *path);

/* Flush, close and delete the swap file. Safe to call when inactive. */
void swap_end(void);

int swap_active(void);

/* Drop every extent and the page cache (a new run's heap starts empty). The
 * file itself is kept; freed space is zeroed when it is allocated again. */
void swap_reset(void);

/* Reserve `n` bytes. Returns the file offset, or -1 when the extent table or
 * the file is exhausted. The space is zero-filled. */
long swap_alloc(size_t n);

/* Return an extent to the file's free space. */
void swap_release(long off, size_t n);

/* Byte-exact read/write of a file range through the page cache. Return the
 * byte count, or -1 on I/O error. */
long swap_read(long off, void *dst, long n);
long swap_write(long off, const void *src, long n);

/* Bytes currently reserved by live extents, and the file's size. */
size_t swap_used(void);
size_t swap_file_size(void);

#endif /* FXJ2ME_SWAP_H */
