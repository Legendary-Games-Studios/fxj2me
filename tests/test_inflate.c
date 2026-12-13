/* fxj2me tests: DEFLATE decompressor against zlib-generated vectors.
 *
 * Two forms of the same streams are checked: the whole-input/whole-output one
 * and the windowed streaming one the installer uses (short input pulls,
 * output handed to a sink in batches as it leaves the back-reference ring).
 */
#include "inflate.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NVEC 11

static int failures = 0;

static void check(int ok, const char *what)
{
    if (!ok) {
        printf("FAIL: %s\n", what);
        failures++;
    }
}

static unsigned char *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    unsigned char *buf;
    long sz;
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = malloc(sz ? (size_t)sz : 1);
    if (buf && fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    if (buf)
        *len = (size_t)sz;
    return buf;
}

/* Compressed input that arrives in short pulls, like the device's vfs. */
typedef struct {
    const unsigned char *p;
    size_t left, pos;
} feed;

static size_t pull_cb(void *ctx, unsigned char *dst, size_t n)
{
    feed *f = ctx;

    if (n > 7)
        n = 7;
    if (n > f->left)
        n = f->left;
    memcpy(dst, f->p + f->pos, n);
    f->pos += n;
    f->left -= n;
    return n;
}

typedef struct {
    unsigned char *p;
    size_t cap, len;
    int over;
} capture;

static int sink_cb(void *ctx, const unsigned char *p, size_t n)
{
    capture *c = ctx;

    if (c->len + n > c->cap) {
        c->over = 1;
        return -1;
    }
    memcpy(c->p + c->len, p, n);
    c->len += n;
    return 0;
}

static int fail_sink(void *ctx, const unsigned char *p, size_t n)
{
    (void)ctx;
    (void)p;
    (void)n;
    return -1;
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "fixtures";
    static const char *modes[] = { "fast", "best", "stored" };
    unsigned char *win = malloc(32768 + 512);   /* install window */
    int i, m;

    check(win != NULL, "window allocated");
    if (!win)
        return 1;

    for (i = 0; i < NVEC; i++) {
        for (m = 0; m < 3; m++) {
            char dp[512], cp[512];
            unsigned char *data, *comp, *out;
            size_t dlen = 0, clen = 0;
            inf_ctx c;
            int r;

            snprintf(dp, sizeof dp, "%s/data_%d_%s.bin", dir, i, modes[m]);
            snprintf(cp, sizeof cp, "%s/comp_%d_%s.bin", dir, i, modes[m]);
            data = read_file(dp, &dlen);
            comp = read_file(cp, &clen);
            if (!data || !comp) {
                printf("FAIL: missing fixtures %s / %s\n", dp, cp);
                failures++;
                free(data);
                free(comp);
                continue;
            }

            /* whole input, whole output */
            out = malloc(dlen + 16);
            inf_init(&c, comp, clen, out, dlen + 16);
            r = inf_run(&c);
            check(r == FX_OK, dp);
            if (r == FX_OK) {
                check(c.dstpos == dlen, "output length");
                check(memcmp(out, data, dlen) == 0, "output bytes");
            }
            free(out);

            /* streamed input, windowed output */
            {
                feed f;
                capture g;

                f.p = comp;
                f.left = clen;
                f.pos = 0;
                g.p = malloc(dlen ? dlen : 1);
                g.cap = dlen;
                g.len = 0;
                g.over = 0;
                check(g.p != NULL, "capture buffer");
                if (g.p) {
                    inf_init_window(&c, pull_cb, &f, win, 32768 + 512, 512,
                                    sink_cb, &g);
                    r = inf_run(&c);
                    check(r == FX_OK, "windowed stream");
                    check(!g.over && g.len == dlen, "windowed length");
                    check(g.len == dlen && memcmp(g.p, data, dlen) == 0,
                          "windowed bytes");
                    check(c.out_total == dlen, "windowed total");
                    free(g.p);
                }
            }

            free(data);
            free(comp);
        }
    }

    /* error cases: truncated and corrupted streams must not succeed */
    {
        unsigned char junk[64];
        unsigned char out[64];
        inf_ctx c;
        memset(junk, 0xFF, sizeof junk);
        inf_init(&c, junk, sizeof junk, out, sizeof out);
        check(inf_run(&c) != FX_OK, "corrupt stream rejected");
    }

    /* a sink that refuses must abort the run, not report success */
    {
        char cp[512];
        size_t clen = 0;
        unsigned char *comp;
        feed f;
        inf_ctx c;

        snprintf(cp, sizeof cp, "%s/comp_3_fast.bin", dir);
        comp = read_file(cp, &clen);
        if (comp) {
            f.p = comp;
            f.left = clen;
            f.pos = 0;
            inf_init_window(&c, pull_cb, &f, win, 32768 + 512, 512,
                            fail_sink, NULL);
            check(inf_run(&c) == FX_ERR, "sink failure aborts the run");
            free(comp);
        }
    }

    free(win);
    if (failures) {
        printf("test_inflate: %d failures\n", failures);
        return 1;
    }
    printf("test_inflate: OK\n");
    return 0;
}
