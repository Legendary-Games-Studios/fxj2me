/* fxj2me: minimal ZIP reader for .jar files. */
#include "jar.h"
#include "inflate.h"
#include "vfs.h"

#include <stdlib.h>
#include <string.h>

#define SIG_EOCD 0x06054b50u
#define SIG_CD   0x02014b50u
#define SIG_LH   0x04034b50u

#define CD_HDR   46                     /* central directory file header */
#define LH_HDR   30                     /* local file header             */
#define EOCD_MIN 22                     /* end-of-central-directory      */
#define EOCD_MAX 65536                  /* largest archive comment       */

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* CRC-32 (IEEE) in nibble-table form: 64 B of flash, not 1 kB. Streamed
 * entries update it as they are copied, so no entry is held to checksum it. */
static uint32_t crc32_step(uint32_t crc, const uint8_t *p, size_t n)
{
    static const uint32_t tbl[16] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac,
        0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
        0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c
    };
    while (n--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ tbl[crc & 15];
        crc = (crc >> 4) ^ tbl[crc & 15];
    }
    return crc;
}

static uint32_t crc32_bytes(const uint8_t *p, size_t n)
{
    return crc32_step(0xffffffffu, p, n) ^ 0xffffffffu;
}

/*--- input reader -------------------------------------------------------
 * One parsing path, two sources: a jar image already in memory, or the jar
 * file in storage. Storage transfers can be short (Fugue moves data in
 * OS-sized chunks), so reads are looped until they complete.
 */
typedef struct {
    const uint8_t *blob;    /* memory image, or NULL  */
    vfs_file *f;            /* storage file, or NULL  */
    size_t len, pos;
} reader;

static int rd_seek(reader *r, size_t off)
{
    if (off > r->len)
        return -1;
    if (r->f && vfs_seek(r->f, (long)off) != (long)off)
        return -1;
    r->pos = off;
    return 0;
}

static int rd_read(reader *r, void *dst, size_t n)
{
    uint8_t *p = dst;
    size_t left = n;

    if (r->pos > r->len || n > r->len - r->pos)
        return -1;
    if (!r->f) {
        memcpy(dst, r->blob + r->pos, n);
    } else {
        while (left) {
            long got = vfs_read(r->f, p, (long)left);
            if (got <= 0)
                return -1;
            p += got;
            left -= (size_t)got;
        }
    }
    r->pos += n;
    return 0;
}

/* Fill j->entries from the central directory at cd_off. */
static int parse_cd(reader *r, jar *j, size_t cd_off, size_t nentries)
{
    uint8_t hdr[CD_HDR];
    size_t pos = cd_off, k;

    j->nentries = (int)nentries;   /* before the allocation: callers report it */
    j->entries = calloc(nentries ? nentries : 1, sizeof(zip_entry));
    if (!j->entries)
        return FX_ERR_NOSPACE;

    for (k = 0; k < nentries; k++) {
        zip_entry *e = &j->entries[k];
        uint16_t nlen, elen, cmtlen;
        char *name;

        if (rd_seek(r, pos) != 0 || rd_read(r, hdr, CD_HDR) != 0 ||
            rd32(hdr) != SIG_CD)
            return FX_ERR_FORMAT;
        e->method = rd16(hdr + 10);
        e->crc = rd32(hdr + 16);
        e->csize = rd32(hdr + 20);
        e->usize = rd32(hdr + 24);
        nlen = rd16(hdr + 28);
        elen = rd16(hdr + 30);
        cmtlen = rd16(hdr + 32);
        e->lh_off = rd32(hdr + 42);

        name = malloc((size_t)nlen + 1);
        if (!name)
            return FX_ERR_NOSPACE;
        if (rd_read(r, name, nlen) != 0) {
            free(name);
            return FX_ERR_FORMAT;
        }
        name[nlen] = 0;
        e->name = name;

        pos += CD_HDR + (size_t)nlen + elen + cmtlen;
        if (pos > r->len)
            return FX_ERR_FORMAT;
    }
    return FX_OK;
}

/* Locate the end-of-central-directory record in storage. The tail is read in
 * growing windows: a jar without an archive comment costs ~256 bytes, not a
 * copy of the file. */
static int find_eocd(reader *r, uint16_t *nentries, size_t *cd_off,
                     size_t *cd_size)
{
    const size_t maxtail = (size_t)EOCD_MAX + EOCD_MIN;
    size_t window = 256, base, i, w;

    for (;;) {
        uint8_t *buf;

        w = window > maxtail ? maxtail : window;
        if (w > r->len)
            w = r->len;
        base = r->len - w;

        buf = malloc(w);
        if (!buf)
            return FX_ERR_NOSPACE;
        if (rd_seek(r, base) != 0 || rd_read(r, buf, w) != 0) {
            free(buf);
            return FX_ERR_FORMAT;
        }
        if (w >= EOCD_MIN) {
            for (i = w - EOCD_MIN + 1; i-- > 0; ) {
                uint16_t n;
                size_t off, size;

                if (rd32(buf + i) != SIG_EOCD)
                    continue;
                n = rd16(buf + i + 10);
                size = rd32(buf + i + 12);
                off = rd32(buf + i + 16);
                /* A signature inside entry data is not a record: the fields
                 * must describe a central directory that fits the file. */
                if (n == 0xffff || off >= r->len || size > r->len - off ||
                    (size_t)n * CD_HDR > size)
                    continue;
                free(buf);
                *nentries = n;
                *cd_off = off;
                *cd_size = size;
                return FX_OK;
            }
        }
        free(buf);
        if (base == 0 || w == maxtail)
            return FX_ERR_FORMAT;
        window = w * 2;
    }
}

int jar_open(jar *j, const void *blob, size_t len)
{
    const uint8_t *b = blob;
    reader r;
    size_t i, min_i, cd_off, cd_size;
    uint16_t nentries;
    int st;

    memset(j, 0, sizeof *j);
    if (!blob || len < EOCD_MIN)
        return FX_ERR_FORMAT;

    /* Locate the end-of-central-directory record (bounded 64K scan back). */
    min_i = (len - EOCD_MIN > EOCD_MAX) ? len - EOCD_MIN - EOCD_MAX : 0;
    for (i = len - EOCD_MIN; ; i--) {
        if (rd32(b + i) == SIG_EOCD)
            break;
        if (i == min_i)
            return FX_ERR_FORMAT;
    }

    nentries = rd16(b + i + 10);
    cd_size = rd32(b + i + 12);
    cd_off = rd32(b + i + 16);
    if (nentries == 0xffff || cd_off >= len || cd_size > len - cd_off ||
        (size_t)nentries * CD_HDR > cd_size)
        return FX_ERR_FORMAT;

    j->blob = b;
    j->len = len;
    r.blob = b;
    r.f = NULL;
    r.len = len;
    r.pos = 0;
    st = parse_cd(&r, j, cd_off, nentries);
    if (st != FX_OK)
        jar_close(j);
    return st;
}

int jar_open_path(jar *j, const char *path)
{
    reader r;
    int is_dir = 0, st;
    uint32_t size = 0;
    uint16_t nentries;
    size_t cd_off, cd_size;

    memset(j, 0, sizeof *j);
    if (!path || vfs_stat(path, &is_dir, &size) != 0 || is_dir || size == 0)
        return FX_ERR_NOTFOUND;

    r.f = vfs_open(path, 0);
    if (!r.f)
        return FX_ERR_NOTFOUND;
    r.blob = NULL;
    r.len = size;
    r.pos = 0;

    st = find_eocd(&r, &nentries, &cd_off, &cd_size);
    if (st == FX_OK)
        st = parse_cd(&r, j, cd_off, nentries);
    if (st != FX_OK) {
        jar_close(j);
        vfs_close(r.f);
        return st;
    }
    j->len = size;
    j->src = r.f;
    return FX_OK;
}

void jar_close(jar *j)
{
    int i;

    if (j->entries) {
        for (i = 0; i < j->nentries; i++)
            free((void *)j->entries[i].name);
        free(j->entries);
    }
    if (j->src)
        vfs_close(j->src);
    memset(j, 0, sizeof *j);
}

int jar_find(const jar *j, const char *name)
{
    int i;
    for (i = 0; i < j->nentries; i++)
        if (strcmp(j->entries[i].name, name) == 0)
            return i;
    return FX_ERR_NOTFOUND;
}

/* Locate an entry's data: it starts after the local file header + its
 * name/extra fields. */
static int find_data(reader *r, const zip_entry *e, size_t *off)
{
    uint8_t hdr[LH_HDR];
    uint16_t nlen, elen;

    if (rd_seek(r, e->lh_off) != 0 || rd_read(r, hdr, LH_HDR) != 0 ||
        rd32(hdr) != SIG_LH)
        return FX_ERR_FORMAT;
    nlen = rd16(hdr + 26);
    elen = rd16(hdr + 28);
    *off = (size_t)e->lh_off + LH_HDR + nlen + elen;
    if (*off > r->len || e->csize > r->len - *off)
        return FX_ERR_FORMAT;
    return FX_OK;
}

/* Read one entry's data: `dst` receives e->usize bytes. */
static int extract_entry(reader *r, const zip_entry *e, void *dst, size_t cap)
{
    size_t off;
    int st;

    if (e->usize > cap)
        return FX_ERR_NOSPACE;
    st = find_data(r, e, &off);
    if (st != FX_OK)
        return st;

    if (e->method == 0) {
        if (e->csize != e->usize)
            return FX_ERR_FORMAT;
        if (rd_seek(r, off) != 0 || rd_read(r, dst, e->usize) != 0)
            return FX_ERR_FORMAT;
    } else if (e->method == 8) {
        uint8_t *src = malloc(e->csize ? e->csize : 1);
        inf_ctx c;
        int st;

        if (!src)
            return FX_ERR_NOSPACE;
        if (rd_seek(r, off) != 0 || rd_read(r, src, e->csize) != 0) {
            free(src);
            return FX_ERR_FORMAT;
        }
        inf_init(&c, src, e->csize, dst, cap);
        st = inf_run(&c);
        free(src);
        if (st != FX_OK || c.dstpos != e->usize)
            return FX_ERR_FORMAT;
    } else {
        return FX_ERR_UNIMPL;
    }
    /* Catch damaged copies (bad USB transfers) at the source. */
    if (crc32_bytes((const uint8_t *)dst, e->usize) != e->crc)
        return FX_ERR_FORMAT;
    return FX_OK;
}

int jar_extract(const jar *j, int idx, void *dst, size_t cap, size_t *outlen)
{
    reader r;
    const zip_entry *e;
    int st;

    if (!j || idx < 0 || idx >= j->nentries)
        return FX_ERR_NOTFOUND;
    e = &j->entries[idx];
    r.blob = j->blob;
    r.f = j->src;
    r.len = j->len;
    r.pos = 0;

    st = extract_entry(&r, e, dst, cap);
    if (st == FX_OK && outlen)
        *outlen = e->usize;
    return st;
}

/* Storage writes can be short (Fugue moves data in OS-sized chunks). */
static int write_all(vfs_file *f, const void *src, size_t n)
{
    const uint8_t *p = src;

    while (n) {
        long w = vfs_write(f, p, (long)n);
        if (w <= 0)
            return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

/* --- windowed inflate plumbing -----------------------------------------
 * The compressed stream is pulled from the jar one small block at a time and
 * every JAR_FLUSH unpacked bytes are checksummed and written straight to the
 * package file, so an entry larger than the whole heap still installs. */
typedef struct {
    reader *r;              /* sequential compressed input           */
    size_t left;            /* compressed bytes still to read        */
    vfs_file *out;          /* package file being written            */
    uint32_t crc;
    int bad;                /* storage refused a read or a write     */
} inflate_io;

static size_t inflate_read_cb(void *ctx, uint8_t *dst, size_t n)
{
    inflate_io *io = ctx;

    if (n > io->left)
        n = io->left;
    if (n == 0)
        return 0;
    if (rd_read(io->r, dst, n) != 0) {
        io->bad = 1;
        return 0;
    }
    io->left -= n;
    return n;
}

static int inflate_write_cb(void *ctx, const uint8_t *p, size_t n)
{
    inflate_io *io = ctx;

    io->crc = crc32_step(io->crc, p, n);
    if (write_all(io->out, p, n) != 0) {
        io->bad = 1;
        return -1;
    }
    return 0;
}

int jar_extract_to(const jar *j, int idx, vfs_file *out, void *scratch,
                   size_t cap)
{
    reader r;
    const zip_entry *e;
    size_t off;
    uint32_t crc = 0xffffffffu;
    int st;

    if (!j || !out || !scratch || cap == 0 || idx < 0 || idx >= j->nentries)
        return FX_ERR;
    e = &j->entries[idx];
    r.blob = j->blob;
    r.f = j->src;
    r.len = j->len;
    r.pos = 0;

    st = find_data(&r, e, &off);
    if (st != FX_OK)
        return st;

    if (e->method == 0) {
        /* Stored: copy through the caller's window, so entry size costs no
         * RAM at all. */
        size_t left = e->usize;

        if (e->csize != e->usize)
            return FX_ERR_FORMAT;
        if (rd_seek(&r, off) != 0)
            return FX_ERR_FORMAT;
        while (left) {
            size_t n = left < cap ? left : cap;

            if (rd_read(&r, scratch, n) != 0)
                return FX_ERR_FORMAT;
            crc = crc32_step(crc, scratch, n);
            if (write_all(out, scratch, n) != 0)
                return FX_ERR;         /* storage refused the write */
            left -= n;
        }
    } else if (e->method == 8) {
        /* Windowed: no compressed buffer and no unpacked buffer, so the entry
         * size stops being a RAM cost. A distance can never exceed the bytes
         * already produced, so min(usize, JAR_WINDOW) is a full window. */
        size_t win_cap =
            (e->usize < JAR_WINDOW ? e->usize : JAR_WINDOW) + JAR_FLUSH;
        uint8_t *win = malloc(win_cap);
        inflate_io io;
        inf_ctx c;
        int infl;

        if (!win)
            return FX_ERR_NOSPACE;
        if (rd_seek(&r, off) != 0) {
            free(win);
            return FX_ERR_FORMAT;
        }
        io.r = &r;
        io.left = e->csize;
        io.out = out;
        io.crc = 0xffffffffu;
        io.bad = 0;
        inf_init_window(&c, inflate_read_cb, &io, win, win_cap, JAR_FLUSH,
                        inflate_write_cb, &io);
        infl = inf_run(&c);
        {
            uint32_t total = c.out_total;

            free(win);
            if (io.bad)
                return FX_ERR;         /* storage refused the read or write */
            if (infl != FX_OK || total != e->usize)
                return FX_ERR_FORMAT;
        }
        crc = io.crc;
    } else {
        return FX_ERR_UNIMPL;
    }

    if ((crc ^ 0xffffffffu) != e->crc)
        return FX_ERR_FORMAT;
    return FX_OK;
}
