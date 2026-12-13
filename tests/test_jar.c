/* fxj2me tests: ZIP/jar reader against a generated test.jar. */
#include "jar.h"
#include "vfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void hostvfs_set_root(const char *root);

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

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "fixtures";
    char path[512];
    unsigned char *blob;
    size_t len = 0;
    jar j;
    int idx;
    unsigned char out[65536];
    size_t outlen = 0;

    snprintf(path, sizeof path, "%s/test.jar", dir);
    blob = read_file(path, &len);
    if (!blob) {
        printf("FAIL: cannot read %s\n", path);
        return 1;
    }

    check(jar_open(&j, blob, len) == FX_OK, "jar_open");
    check(j.nentries >= 3, "entry count");

    idx = jar_find(&j, "hello.txt");
    check(idx >= 0, "find hello.txt");
    if (idx >= 0) {
        check(jar_extract(&j, idx, out, sizeof out, &outlen) == FX_OK,
              "extract hello.txt");
        check(outlen > 0 && out[0] == 'h', "hello.txt contents");
    }

    idx = jar_find(&j, "plain.txt");
    check(idx >= 0, "find plain.txt (stored)");
    if (idx >= 0) {
        check(jar_extract(&j, idx, out, sizeof out, &outlen) == FX_OK,
              "extract plain.txt");
        check(outlen == 13 && memcmp(out, "stored entry\n", 13) == 0,
              "plain.txt contents");
    }

    idx = jar_find(&j, "Fib.class");
    check(idx >= 0, "find Fib.class (deflated class)");
    if (idx >= 0) {
        check(jar_extract(&j, idx, out, sizeof out, &outlen) == FX_OK,
              "extract Fib.class");
        check(outlen > 4 && out[0] == 0xCA && out[1] == 0xFE &&
              out[2] == 0xBA && out[3] == 0xBE, "class magic");
    }

    check(jar_find(&j, "nope.txt") == FX_ERR_NOTFOUND, "missing entry");

    /* The install path reads the same jar from storage: only the central
     * directory is parsed up front, entries are read on demand. */
    {
        char vpath[64];
        vfs_file *vf;
        jar fs;
        int i;

        hostvfs_set_root(".");
        snprintf(vpath, sizeof vpath, "/jartmp-%d.jar", (int)getpid());
        vfs_remove(vpath);
        vf = vfs_open(vpath, 1);
        check(vf != NULL, "storage jar created");
        if (vf) {
            /* vfs_write may write short (HOSTVFS_CHUNK simulates the device
             * filesystem), so copy the whole image in a loop. */
            size_t done = 0;
            int ok = 1;

            while (done < len) {
                long w = vfs_write(vf, (const char *)blob + done,
                                   (long)(len - done));
                if (w <= 0) {
                    ok = 0;
                    break;
                }
                done += (size_t)w;
            }
            check(ok && done == len, "storage jar written");
            vfs_close(vf);
        }

        check(jar_open_path(&fs, vpath) == FX_OK, "jar_open_path");
        check(fs.nentries == j.nentries, "storage entry count matches");
        for (i = 0; i < fs.nentries && i < j.nentries; i++) {
            const zip_entry *em = &j.entries[i], *es = &fs.entries[i];
            unsigned char a[65536], b2[65536];
            size_t al = 0, bl = 0;

            check(strcmp(em->name, es->name) == 0, "storage entry name");
            check(em->usize == es->usize, "storage entry size");
            if (em->usize == 0 || em->usize > sizeof a)
                continue;
            check(jar_extract(&j, i, a, sizeof a, &al) == FX_OK,
                  "memory extract");
            check(jar_extract(&fs, i, b2, sizeof b2, &bl) == FX_OK,
                  "storage extract");
            check(al == bl && memcmp(a, b2, al) == 0,
                  "storage extract is byte-identical");
        }
        /* The install writer: a deflated entry is inflated through the
         * window straight into a file, and reads back byte-identically. */
        {
            int mi = jar_find(&j, "hello.txt");
            int si = jar_find(&fs, "hello.txt");
            unsigned char scratch[16], mem[4096], got[4096];
            size_t ml = 0;
            uint32_t fsz = 0;
            vfs_file *of;

            check(mi >= 0 && si >= 0, "install-writer entry found");
            if (mi >= 0 && si >= 0 && j.entries[mi].usize <= sizeof mem) {
                vfs_remove("/extract.tmp");
                of = vfs_open("/extract.tmp", 1);
                check(of != NULL, "install target opened");
                if (of) {
                    check(jar_extract_to(&fs, si, of, scratch,
                                         sizeof scratch) == FX_OK,
                          "extract_to deflated entry");
                    vfs_close(of);
                    check(vfs_stat("/extract.tmp", NULL, &fsz) == 0 &&
                              fsz == fs.entries[si].usize,
                          "extract_to wrote the whole entry");
                    check(jar_extract(&j, mi, mem, sizeof mem, &ml) == FX_OK,
                          "memory extract for comparison");
                    of = vfs_open("/extract.tmp", 0);
                    if (of) {
                        size_t rd = 0;
                        int okr = 1;

                        while (rd < ml) {
                            long n = vfs_read(of, got + rd,
                                              (long)(ml - rd));
                            if (n <= 0) {
                                okr = 0;
                                break;
                            }
                            rd += (size_t)n;
                        }
                        check(okr && rd == ml && memcmp(got, mem, ml) == 0,
                              "extract_to bytes match");
                        vfs_close(of);
                    }
                }
                vfs_remove("/extract.tmp");
            }
        }

        check(jar_find(&fs, "nope.txt") == FX_ERR_NOTFOUND,
              "storage missing entry");
        idx = jar_find(&fs, "plain.txt");
        if (idx >= 0)
            check(jar_extract(&fs, idx, out, 4, &outlen) == FX_ERR_NOSPACE,
                  "storage undersized buffer refused");
        jar_close(&fs);

        /* a short copy in storage must fail, not read past the end */
        vf = vfs_open("/jartrunc.tmp", 1);
        check(vf != NULL, "truncated jar created");
        if (vf) {
            size_t done = 0;

            while (done < 40) {
                long w = vfs_write(vf, (const char *)blob + done,
                                   (long)(40 - done));
                if (w <= 0)
                    break;
                done += (size_t)w;
            }
            check(done == 40, "truncated jar written");
            vfs_close(vf);
        }
        check(jar_open_path(&fs, "/jartrunc.tmp") != FX_OK,
              "truncated storage jar rejected");
        check(jar_open_path(&fs, "/jarmissing.tmp") == FX_ERR_NOTFOUND,
              "missing storage jar reported");
        vfs_remove("/jartrunc.tmp");
        vfs_remove(vpath);
    }

    jar_close(&j);

    /* truncated blob must fail gracefully */
    check(jar_open(&j, blob, 40) != FX_OK, "truncated jar rejected");

    free(blob);
    if (failures) {
        printf("test_jar: %d failures\n", failures);
        return 1;
    }
    printf("test_jar: OK\n");
    return 0;
}
