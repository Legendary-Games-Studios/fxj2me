/* fxj2me: no-filesystem stubs for the boot-image generator.
 *
 * gen_bootimg links jar.c and parses jars that are already in memory
 * (jar_open), so the storage-backed reader is unreachable there — but the vfs
 * calls live in the same translation unit as the memory path, so the symbols
 * have to exist at link time.
 */
#include "vfs.h"

#include <stddef.h>

int vfs_stat(const char *path, int *is_dir, uint32_t *size)
{
    (void)path;
    (void)is_dir;
    (void)size;
    return -1;
}

vfs_file *vfs_open(const char *path, int write)
{
    (void)path;
    (void)write;
    return NULL;
}

long vfs_read(vfs_file *f, void *buf, long len)
{
    (void)f;
    (void)buf;
    (void)len;
    return -1;
}

long vfs_write(vfs_file *f, const void *buf, long len)
{
    (void)f;
    (void)buf;
    (void)len;
    return -1;
}

long vfs_seek(vfs_file *f, long off)
{
    (void)f;
    (void)off;
    return -1;
}

void vfs_close(vfs_file *f)
{
    (void)f;
}
