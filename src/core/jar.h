/* fxj2me: minimal ZIP reader for .jar files.
 *
 * Two inputs:
 *   - an image already in memory (jar_open): tests and the built-in self test;
 *   - the jar file in storage (jar_open_path): the install path.
 *
 * The storage form never materialises the file: it reads the central
 * directory up front and one entry at a time when extracting. That is what
 * keeps install independent of jar size — a 63 KB jar does not fit the
 * calculator's ~40 KB malloc heap, a 10 KB central directory does.
 */
#ifndef FXJ2ME_JAR_H
#define FXJ2ME_JAR_H

#include "fxj2me.h"
#include "vfs.h"

/* zip_entry: one archived file. Named to not collide with the shell's
 * jar_entry (scan.h), which is a UI list item. */
typedef struct zip_entry {
    const char *name;      /* NUL-terminated copy                    */
    uint16_t method;       /* 0 = stored, 8 = deflate                */
    uint32_t crc;          /* CRC-32 of the uncompressed data        */
    uint32_t csize;        /* compressed size                        */
    uint32_t usize;        /* uncompressed size                      */
    uint32_t lh_off;       /* offset of the local file header        */
} zip_entry;

typedef struct jar {
    const uint8_t *blob;   /* memory image, or NULL                  */
    size_t len;            /* total jar size                         */
    zip_entry *entries;
    int nentries;
    vfs_file *src;         /* storage file, or NULL                  */
} jar;

/* Parse the central directory of a jar image in memory. */
int jar_open(jar *j, const void *blob, size_t len);

/* Open a jar stored as a file: only the central directory is read, entries
 * are read from storage as they are extracted. */
int jar_open_path(jar *j, const char *path);

void jar_close(jar *j);

/* Find an entry by exact name. Returns index or FX_ERR_NOTFOUND. */
int jar_find(const jar *j, const char *name);

/* Extract an entry into dst. Returns FX_OK and sets *outlen. */
int jar_extract(const jar *j, int idx, void *dst, size_t cap, size_t *outlen);

/* DEFLATE's largest back-reference distance, and the batch size handed to
 * storage. A deflated entry costs min(usize, JAR_WINDOW) + JAR_FLUSH bytes of
 * RAM to unpack, however large it is. */
#define JAR_WINDOW 32768
#define JAR_FLUSH  512

/* Write one entry straight to an open file without buffering it whole: a
 * stored entry is copied through `scratch` (cap bytes), a deflated one is
 * inflated through a back-reference window of JAR_WINDOW + JAR_FLUSH bytes,
 * pulled from storage and pushed to the file as it goes. Returns FX_OK,
 * FX_ERR_NOSPACE (no room for the window), FX_ERR_FORMAT (bad data) or FX_ERR
 * (storage refused the read or the write). */
int jar_extract_to(const jar *j, int idx, vfs_file *out, void *scratch,
                   size_t cap);

#endif /* FXJ2ME_JAR_H */
