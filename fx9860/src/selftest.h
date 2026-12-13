/* fxj2me device: on-calc VM self-test (diagnostics screen). */
#ifndef FXJ2ME_SELFTEST_H
#define FXJ2ME_SELFTEST_H

/* Boot the VM against the embedded test jar, run the interpreter battery and
 * show results. Returns to the caller when the user presses EXIT. All memory
 * is released before returning. */
void selftest_run(void);

/* Find the largest block malloc() can give (2k-granular, 4k..384k), split to
 * leave at least `class_reserve` bytes for the class-loading mallocs that
 * follow (at most half the block). Returns the block (caller frees) or NULL;
 * *out receives its size. Shared with the MIDlet run screen. */
void *probe_largest(size_t *out, size_t class_reserve);

/* Same measurement, but the returned heap is `pct` percent of the largest
 * block (clamped to 88 so the class mallocs keep a share). A suite that holds
 * its levels in RAM at once can need far more than half; the launcher retries
 * a failed launch with a larger share instead of guessing up front. */
void *probe_share(size_t *out, unsigned pct);

/* Take the heap `keep` bytes short of the largest block, for the launcher's
 * last attempt: measured class need, everything else to the objects. Falls
 * back to an even split when the block is too small to owe anyone a reserve. */
void *probe_reserve(size_t *out, size_t keep);

#endif /* FXJ2ME_SELFTEST_H */
