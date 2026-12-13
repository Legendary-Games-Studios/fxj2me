/* fxj2me: installed-suite package (jar unpacked to files in storage). */
#include "pkg.h"
#include "scan.h"
#include "vfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Storage transfers can be short (Fugue moves data in OS-sized chunks), so
 * every read/write is looped until it completes. */
static int read_full(vfs_file *f, void *dst, long n)
{
    uint8_t *p = dst;
    long got = 0;

    while (got < n) {
        long r = vfs_read(f, p + got, n - got);
        if (r <= 0)
            return -1;
        got += r;
    }
    return 0;
}

int pkg_encode(char *dst, size_t cap, const char *name)
{
    size_t n = strlen(name), i;

    if (n + 1 > cap || n > PKG_NAME_MAX)
        return -1;
    for (i = 0; i < n; i++)
        dst[i] = name[i] == '/' ? '%' : name[i];
    dst[n] = 0;
    return 0;
}

static int entry_path(char *dst, size_t cap, const char *dir, const char *name)
{
    char file[PKG_NAME_MAX + 1];

    if (pkg_encode(file, sizeof file, name) != 0)
        return -1;
    return path_join(dst, (long)cap, dir, file);
}

int pkg_path(char *dst, size_t cap, const char *dir, const char *name)
{
    return entry_path(dst, cap, dir, name);
}

int pkg_build(const jar *j, const char *dir, char *err, size_t errcap)
{
    uint8_t window[512];
    int i;

    if (err && errcap)
        err[0] = 0;
    if (!j || !dir)
        return -1;

    for (i = 0; i < j->nentries; i++) {
        const zip_entry *e = &j->entries[i];
        vfs_file *f;
        char path[160];
        int st;

        if (e->name[0] == 0 || e->name[strlen(e->name) - 1] == '/')
            continue;                   /* directories have no content */
        if (e->usize == 0)
            continue;
        if (entry_path(path, sizeof path, dir, e->name) != 0) {
            if (err && errcap)
                snprintf(err, errcap, "name too long: %.40s", e->name);
            return -1;
        }

        vfs_remove(path);
        f = vfs_open(path, 1);
        if (!f) {
            if (err && errcap)
                snprintf(err, errcap, "cannot write: %.40s", e->name);
            return -1;
        }
        /* Stream the entry out: a stored one costs the window above, a
         * deflated one its unpacked size. */
        st = jar_extract_to(j, i, f, window, sizeof window);
        vfs_close(f);
        if (st != FX_OK) {
            vfs_remove(path);
            if (err && errcap) {
                if (st == FX_ERR_NOSPACE) {
                    /* Report what the unpacker actually needs: a stored entry
                     * its size, a deflated one its back-reference window. */
                    unsigned long need = e->usize;

                    if (e->method == 8)
                        need = (e->usize < JAR_WINDOW ? e->usize
                                                      : JAR_WINDOW) + JAR_FLUSH;
                    snprintf(err, errcap, "no RAM for %.28s (needs %luK)",
                             e->name, (need + 1023) / 1024);
                } else if (st == FX_ERR_FORMAT)
                    snprintf(err, errcap, "bad entry: %.40s", e->name);
                else
                    snprintf(err, errcap, "write failed: %.40s", e->name);
            }
            return -1;
        }
    }
    return 0;
}

long pkg_size(const char *dir, const char *name)
{
    char path[160];
    uint32_t size = 0;

    if (!dir || entry_path(path, sizeof path, dir, name) != 0)
        return -1;
    if (vfs_stat(path, NULL, &size) != 0)
        return -1;
    return (long)size;
}

long pkg_read(const char *dir, const char *name, void *dst, size_t cap)
{
    char path[160];
    vfs_file *f;
    uint32_t size = 0;
    long n;

    if (!dir || !dst || entry_path(path, sizeof path, dir, name) != 0)
        return -1;
    if (vfs_stat(path, NULL, &size) != 0 || size == 0)
        return -1;
    if (size > cap)
        return -2;
    f = vfs_open(path, 0);
    if (!f)
        return -2;
    n = read_full(f, dst, (long)size) == 0 ? (long)size : -2;
    vfs_close(f);
    return n;
}

int pkg_open_entry(const char *dir, const char *name, struct vfs_file **f,
                   size_t *len, char *path, size_t pathcap)
{
    uint32_t size = 0;

    if (!dir || !f || !len || !path)
        return -1;
    if (entry_path(path, pathcap, dir, name) != 0)
        return -1;
    if (vfs_stat(path, NULL, &size) != 0 || size == 0)
        return -1;
    *f = vfs_open(path, 0);
    if (!*f)
        return -1;
    *len = size;
    return 0;
}

int pkg_extract(const char *dir, const char *name, uint8_t **buf, size_t *len)
{
    char path[160];
    uint32_t size = 0;
    vfs_file *f;
    uint8_t *b;

    if (!buf || !len || !dir)
        return FX_ERR_FORMAT;
    if (entry_path(path, sizeof path, dir, name) != 0)
        return FX_ERR_NOTFOUND;
    if (vfs_stat(path, NULL, &size) != 0 || size == 0)
        return FX_ERR_NOTFOUND;
    b = malloc(size);
    if (!b)
        return FX_ERR_NOSPACE;
    f = vfs_open(path, 0);
    if (!f) {
        free(b);
        return FX_ERR_FORMAT;
    }
    if (read_full(f, b, (long)size) != 0) {
        vfs_close(f);
        free(b);
        return FX_ERR_FORMAT;
    }
    vfs_close(f);
    *buf = b;
    *len = size;
    return FX_OK;
}
