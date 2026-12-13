/* fxj2me: raw DEFLATE (RFC 1951) decompressor. ZIP "method 8" data is raw
 * deflate with no zlib wrapper, which is what .jar entries use.
 *
 * Two forms:
 *   - inf_init: whole input in memory, whole output in a caller buffer.
 *   - inf_init_window: input pulled through a read callback and output pushed
 *     through a fixed ring to a sink, so peak RAM is the ring, not
 *     compressed + unpacked. That is what lets a 48 KB entry install in a
 *     ~40 KB heap. */
#ifndef FXJ2ME_INFLATE_H
#define FXJ2ME_INFLATE_H

#include "fxj2me.h"

/* Pull up to `n` compressed bytes; a short count is fine, 0 means end. */
typedef size_t (*inf_read_fn)(void *ctx, uint8_t *dst, size_t n);
/* Hand `n` unpacked bytes to the caller; 0 = ok, non-zero = fatal. */
typedef int (*inf_sink_fn)(void *ctx, const uint8_t *p, size_t n);

#define INF_INBUF 256

typedef struct inf_ctx {
    /* memory input */
    const uint8_t *src;
    size_t srclen, srcpos;
    /* linear output */
    uint8_t *dst;
    size_t dstcap, dstpos;
    /* bit reader */
    uint32_t bitbuf;
    int bitcnt;
    /* windowed output (win != NULL): ring of win_cap bytes, flushed in
     * win_flush chunks once bytes fall out of back-reference range. */
    uint8_t *win;
    size_t win_cap, win_pos, win_flush, maxdist;
    uint32_t out_total, flushed;
    inf_sink_fn sink;
    void *skctx;
    /* streamed input (fill != NULL) */
    inf_read_fn fill;
    void *fillctx;
    uint8_t inbuf[INF_INBUF];
    size_t inpos, inlen;
} inf_ctx;

void inf_init(inf_ctx *c, const void *src, size_t srclen,
              void *dst, size_t dstcap);

/* Windowed form: `window` must hold `cap` bytes, and `cap - flush` (the
 * largest back-reference distance that can appear) must be >= the stream's
 * real maximum distance, normally 32768. `flush` is the smallest batch handed
 * to `sink`, and must leave room in the ring (cap > flush). On success every
 * produced byte has been passed to `sink`. */
void inf_init_window(inf_ctx *c, inf_read_fn read, void *rctx,
                     uint8_t *window, size_t cap, size_t flush,
                     inf_sink_fn sink, void *sctx);

/* Inflate one deflate stream. Returns FX_OK, or a negative status on error
 * (FX_ERR when the sink or input refused). On success c->dstpos (linear) or
 * c->out_total (windowed) is the number of bytes produced. */
int inf_run(inf_ctx *c);

#endif /* FXJ2ME_INFLATE_H */
