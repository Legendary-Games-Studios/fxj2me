/* fxj2me tests: interpreter smoke test against javac-generated classes. */
#include "vm.h"
#include "mem.h"
#include "natives.h"
#include "pkg.h"
#include "vfs.h"
#include <math.h>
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

static vm V;
static jthread T;
static char errbuf[256];

static int call(const char *m, const char *desc, const jslot *args, jslot *ret)
{
    int r = vm_call_static(&V, &T, "Fib", m, desc, args, ret);
    if (r != FX_OK) {
        snprintf(errbuf, sizeof errbuf, "call %s%s -> %d (%s)", m, desc, r,
                 T.error ? T.error : "?");
        check(0, errbuf);
    }
    return r;
}

static int32_t call_i(const char *m, const char *desc, const jslot *args)
{
    jslot ret[2];
    ret[0].i = 0xDEAD;
    if (call(m, desc, args, ret) != FX_OK)
        return 0;
    return ret[0].i;
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "fixtures";
    char path[512];
    unsigned char *blob;
    size_t len = 0;
    jar j;
    static unsigned char heap[512 * 1024];
    jslot args[8], ret[2];

    snprintf(path, sizeof path, "%s/test.jar", dir);
    blob = read_file(path, &len);
    if (!blob) {
        printf("FAIL: cannot read %s\n", path);
        return 1;
    }
    check(jar_open(&j, blob, len) == FX_OK, "jar_open");
    {
        /* Optional tighter budget (FXJ2ME_TEST_HEAP=<bytes>) to simulate the
         * calculator's malloc heap on the host. */
        size_t hsz = sizeof heap;
        const char *env = getenv("FXJ2ME_TEST_HEAP");
        if (env && *env)
            hsz = (size_t)strtoul(env, NULL, 0);
        if (hsz < 1024 || hsz > sizeof heap)
            hsz = sizeof heap;
        /* no boot class library here: core-level interpreter test */
        check(vm_init(&V, heap, hsz, NULL, &j) == FX_OK, "vm_init");
    }
    memset(&T, 0, sizeof T);
    T.vm = &V;
    V.thread = &T;

    /* integer recursion + branches */
    args[0].i = 15;
    check(call_i("fib", "(I)I", args) == 610, "fib(15)");
    args[0].i = 1;
    check(call_i("fib", "(I)I", args) == 1, "fib(1)");

    /* loops + iinc */
    args[0].i = 100;
    check(call_i("sumLoop", "(I)I", args) == 5050, "sumLoop(100)");

    /* long arithmetic */
    args[0].i = 12;
    check(call("factLong", "(I)J", args, ret) == FX_OK &&
          jslot_get_long(ret) == 479001600LL, "factLong(12)");
    args[0].i = 20;
    check(call("factLong", "(I)J", args, ret) == FX_OK &&
          jslot_get_long(ret) == 2432902008176640000LL, "factLong(20)");

    /* arrays */
    args[0].i = 10;
    check(call_i("arraySum", "(I)I", args) == 285, "arraySum(10)");
    args[0].i = 4;
    check(call_i("matrix", "(I)I", args) == 36, "matrix(4)");

    /* byte array passed from C */
    {
        jref ba = heap_alloc(&V.heap, 5, NULL, JBLK_ARRAY, 5);
        int8_t *p;
        check(ba != JREF_NULL, "byte array alloc");
        p = (int8_t *)heap_ptr(&V.heap, ba);
        p[0] = 1; p[1] = 2; p[2] = 3; p[3] = 4; p[4] = -5;
        args[0].r = ba;
        check(call_i("bytes", "([B)I", args) == 5, "bytes()");
    }

    /* switches */
    args[0].i = 0;
    check(call_i("switchy", "(I)I", args) == 100, "switchy(0)");
    args[0].i = 5;
    check(call_i("switchy", "(I)I", args) == 500, "switchy(5)");
    args[0].i = 3;
    check(call_i("switchy", "(I)I", args) == -1, "switchy(3) default");
    args[0].i = -7;
    check(call_i("lookupSwitchy", "(I)I", args) == 7, "lookupSwitchy(-7)");
    args[0].i = 1000;
    check(call_i("lookupSwitchy", "(I)I", args) == 1000, "lookupSwitchy(1000)");
    args[0].i = 1;
    check(call_i("lookupSwitchy", "(I)I", args) == 0, "lookupSwitchy default");

    /* A method body four times the VM's code window, resident whole here
     * (this class came out of a jar, not from storage), so the interpreter
     * walks it with one offset base from start to end. */
    {
        int32_t last = 0;

        args[0].i = 0;
        check(vm_call_static(&V, &T, "Big", "last", "()I", args, ret) ==
                  FX_OK,
              "Big.last()");
        last = ret[0].i;
        args[0].i = 0;
        check(vm_call_static(&V, &T, "Big", "run", "(I)I", args, ret) ==
                      FX_OK && ret[0].i == 1000,
              "big() loop not entered, switch default");
        args[0].i = 3;
        check(vm_call_static(&V, &T, "Big", "run", "(I)I", args, ret) ==
                      FX_OK && ret[0].i == 3009 + last,
              "big() body spanning windows, whole");
        args[0].i = 3;
        check(vm_call_static(&V, &T, "Big", "runDeep", "(I)I", args, ret) ==
                      FX_OK && ret[0].i == 9,
              "recursion inside a 4k body, whole");
    }

    /* Multidimensional arrays: a 2-D array the level loader's shape, a 2-D
     * array with a null first dimension, and a 3-D array whose per-dimension
     * sizes differ (so a reversed count pop cannot pass). */
    check(vm_call_static(&V, &T, "Multi", "run", "()I", args, ret) == FX_OK &&
              ret[0].i == 27,
          "multianewarray 2-D and 3-D");

    /* An array that multianewarray is still filling is not reachable from
     * Java, and allocating its children can run the GC. Fill the heap so the
     * last child only fits after a collection, and check both that the array
     * came back intact and that the collection actually happened (so a heap
     * or allocator change cannot quietly stop testing this). */
    {
        static uint8_t heap3[20 * 1024];
        vm V3;
        jthread T3;
        int gc0;

        check(vm_init(&V3, heap3, sizeof heap3, NULL, &j) == FX_OK,
              "tight-heap vm_init");
        memset(&T3, 0, sizeof T3);
        T3.vm = &V3;
        V3.thread = &T3;
        gc0 = V3.heap.gc_count;
        check(vm_call_static(&V3, &T3, "Multi", "tight", "()I", args,
                             ret) == FX_OK && ret[0].i == 7,
              "multianewarray parent survives a mid-construction GC");
        check(V3.heap.gc_count > gc0,
              "tight-heap construction really collected");
        vm_free(&V3);
    }

    /* bit/arith mix */
    args[0].i = 7;
    args[1].i = 3;
    check(call_i("arithmetic", "(II)I", args) == 56, "arithmetic(7,3)");

    /* floats */
    args[0].f = 2.0f;
    check(call("floats", "(F)F", args, ret) == FX_OK &&
          fabsf(ret[0].f - 6.0f) < 1e-6f, "floats(2.0)");

    /* doubles */
    args[0].f = 0;   /* placeholder, real value below */
    jslot_set_double(args, 1.0);
    args[2].i = 4;
    check(call("doubles", "(DI)D", args, ret) == FX_OK &&
          fabs(jslot_get_double(ret) - 2.0833333333333335) < 1e-9,
          "doubles(1.0, 4)");

    /* statics */
    args[0].i = 5;
    check(call_i("statics", "(I)I", args) == 5, "statics(5)");
    args[0].i = 7;
    check(call_i("statics", "(I)I", args) == 12, "statics(7) accumulates");

    /* objects: new + <init> + invokevirtual + fields */
    args[0].i = 4;
    check(call_i("objects", "(I)I", args) == 10, "objects(4)");
    args[0].i = 500;
    check(call_i("objects", "(I)I", args) == 125250, "objects(500)");

    /* wide args */
    jslot_set_long(args, 100);
    args[2].i = 3;
    check(call_i("wideArgs", "(JI)I", args) == 381, "wideArgs(100, 3)");

    /* mixed wide locals */
    jslot_set_long(args, 10);
    jslot_set_double(&args[2], 2.0);
    args[4].i = 3;
    check(call_i("mixes", "(JDI)I", args) == 18, "mixes(10, 2.0, 3)");

    /* runtime faults propagate as errors */
    args[0].i = -1;
    check(vm_call_static(&V, &T, "Fib", "arraySum", "(I)I", args, ret) ==
              FX_ERR_JAVA, "negative array size raises Java error");

    /* load failures name the offending class (surfaced on the Run screen) */
    check(vm_load_class(&V, "com/ea/nowhere/Gone") == NULL,
          "missing class load fails");
    check(strstr(V.errbuf, "com/ea/nowhere/Gone") != NULL,
          "missing class name in error");
    check(vm_load_class(&V, "HasMissingParent") == NULL,
          "missing superclass load fails");
    check(strstr(V.errbuf, "Stub") != NULL,
          "missing superclass name in error");

    /* A class that is listed but cannot be read must not claim to be missing
     * (that exact lie sent a real MIDlet debug down the wrong path). */
    {
        static vm V2;
        static jthread T2;
        static unsigned char heap2[64 * 1024];
        unsigned char *bad = malloc(len);
        jar j2;
        size_t eocd = 0, pos;
        uint32_t cd_off;
        int nentries, e, patched = 0;

        check(bad != NULL, "corrupt-jar copy");
        if (bad && len > 22) {
            memcpy(bad, blob, len);
            /* locate the end-of-central-directory record */
            for (eocd = len - 22;; eocd--) {
                if (bad[eocd] == 0x50 && bad[eocd + 1] == 0x4b &&
                    bad[eocd + 2] == 0x05 && bad[eocd + 3] == 0x06)
                    break;
                if (eocd == 0)
                    break;
            }
            cd_off = (uint32_t)bad[eocd + 16] |
                     ((uint32_t)bad[eocd + 17] << 8) |
                     ((uint32_t)bad[eocd + 18] << 16) |
                     ((uint32_t)bad[eocd + 19] << 24);
            nentries = bad[eocd + 10] | (bad[eocd + 11] << 8);

            /* break Fib.class's local-header offset: the entry stays listed
             * in the directory but extraction now fails */
            pos = cd_off;
            for (e = 0; e < nentries; e++) {
                int nlen = bad[pos + 28] | (bad[pos + 29] << 8);
                if (memcmp(bad + pos + 46, "Fib.class", 9) == 0) {
                    uint32_t broken = (uint32_t)len - 30;
                    bad[pos + 42] = (unsigned char)broken;
                    bad[pos + 43] = (unsigned char)(broken >> 8);
                    bad[pos + 44] = (unsigned char)(broken >> 16);
                    bad[pos + 45] = (unsigned char)(broken >> 24);
                    patched = 1;
                    break;
                }
                pos += 46 + (size_t)nlen;
            }
            check(patched, "corrupt-jar target entry found");

            check(jar_open(&j2, bad, len) == FX_OK, "corrupt-jar jar_open");
            check(vm_init(&V2, heap2, sizeof heap2, NULL, &j2) == FX_OK,
                  "corrupt-jar vm_init");
            memset(&T2, 0, sizeof T2);
            T2.vm = &V2;
            V2.thread = &T2;

            check(vm_load_class(&V2, "Fib") == NULL, "unreadable entry fails");
            check(strstr(V2.errbuf, "unreadable") != NULL,
                  "unreadable entry says unreadable");
            check(strstr(V2.errbuf, "Fib") != NULL,
                  "unreadable entry names the class");
            check(strstr(V2.errbuf, "missing") == NULL,
                  "unreadable entry does not say missing");
            check(vm_load_class(&V2, "Nope") == NULL,
                  "missing in corrupt jar fails");
            check(strstr(V2.errbuf, "missing class") != NULL,
                  "genuinely missing class still says missing");

            vm_free(&V2);
            jar_close(&j2);
        }
        free(bad);
    }

    /* Class bytes that extract cleanly but are not a class file say "bad
     * class file" (never "out of memory"); a wrong CRC is caught in the jar
     * reader and reported as an unreadable entry. Minimal stored-entry zip:
     * one "Bad.class" entry holding 8 garbage bytes (crc32 0x4df50f33). */
    {
        static const unsigned char tinyzip[] = {
            /* local file header (30 bytes) */
            0x50, 0x4b, 0x03, 0x04, 0x14, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x33, 0x0f, 0xf5, 0x4d,                 /* crc32        */
            0x08, 0x00, 0x00, 0x00,                 /* compressed   */
            0x08, 0x00, 0x00, 0x00,                 /* uncompressed */
            0x09, 0x00, 0x00, 0x00,                 /* name len,ext */
            'B', 'a', 'd', '.', 'c', 'l', 'a', 's', 's',
            0xde, 0xad, 0xbe, 0xef, 0x01, 0x02, 0x03, 0x04,
            /* central directory (46 + 9 bytes) */
            0x50, 0x4b, 0x01, 0x02, 0x14, 0x00, 0x14, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x33, 0x0f, 0xf5, 0x4d,                 /* crc32        */
            0x08, 0x00, 0x00, 0x00,                 /* compressed   */
            0x08, 0x00, 0x00, 0x00,                 /* uncompressed */
            0x09, 0x00, 0x00, 0x00, 0x00, 0x00,     /* nlen,ext,cmt */
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00,                 /* local offset */
            'B', 'a', 'd', '.', 'c', 'l', 'a', 's', 's',
            /* end of central directory */
            0x50, 0x4b, 0x05, 0x06, 0x00, 0x00, 0x00, 0x00,
            0x01, 0x00, 0x01, 0x00, 0x37, 0x00, 0x00, 0x00,
            0x2f, 0x00, 0x00, 0x00, 0x00, 0x00
        };
        static vm V3;
        static jthread T3;
        static unsigned char heap3[64 * 1024];
        unsigned char copy[sizeof tinyzip];
        jar j3;

        memcpy(copy, tinyzip, sizeof tinyzip);
        check(jar_open(&j3, copy, sizeof copy) == FX_OK, "tiny-zip jar_open");
        check(vm_init(&V3, heap3, sizeof heap3, NULL, &j3) == FX_OK,
              "tiny-zip vm_init");
        memset(&T3, 0, sizeof T3);
        T3.vm = &V3;
        V3.thread = &T3;

        check(vm_load_class(&V3, "Bad") == NULL, "garbage class bytes fail");
        check(strstr(V3.errbuf, "bad class file") != NULL,
              "garbage class bytes say bad class file");
        check(strstr(V3.errbuf, "out of memory") == NULL,
              "garbage class bytes do not claim OOM");
        vm_free(&V3);
        jar_close(&j3);

        copy[63] ^= 0x01;          /* flip one bit of the entry's CRC */
        check(jar_open(&j3, copy, sizeof copy) == FX_OK, "badcrc jar_open");
        check(vm_init(&V3, heap3, sizeof heap3, NULL, &j3) == FX_OK,
              "badcrc vm_init");
        check(vm_load_class(&V3, "Bad") == NULL, "bad crc load fails");
        check(strstr(V3.errbuf, "unreadable") != NULL,
              "bad crc says unreadable entry");
        check(strstr(V3.errbuf, "bad class file") == NULL,
              "crc damage caught before parse");
        vm_free(&V3);
        jar_close(&j3);
    }

    /* Installed-suite path: the class file is parsed out of storage in a
     * stream and a method's bytecode is fetched only while a frame runs it —
     * the way the calculator loads a MIDlet's classes. */
    {
        static unsigned char heap2[512 * 1024];
        static vm V2;
        static jthread T2;
        char vroot[64], hroot[64];
        jslot r2[2];

        snprintf(vroot, sizeof vroot, "/vmtmp-%d", (int)getpid());
        snprintf(hroot, sizeof hroot, "vmtmp-%d", (int)getpid());
        hostvfs_set_root(".");
        vfs_mkdir(vroot);
        hostvfs_set_root(hroot);
        check(vfs_mkdir("/CLS") == 0, "package dir");
        check(pkg_build(&j, "/CLS", NULL, 0) == 0, "test.jar unpacks to CLS");
        check(vm_init(&V2, heap2, sizeof heap2, NULL, NULL) == FX_OK,
              "vm_init over the package");
        snprintf(V2.app_dir, sizeof V2.app_dir, "%s", "/CLS");
        memset(&T2, 0, sizeof T2);
        T2.vm = &V2;
        V2.thread = &T2;

        args[0].i = 15;
        r2[0].i = 0;
        check(vm_call_static(&V2, &T2, "Fib", "fib", "(I)I", args, r2) ==
                      FX_OK &&
                  r2[0].i == 610,
              "fib(15) streamed from the package");
        args[0].i = 20;
        check(vm_call_static(&V2, &T2, "Fib", "factLong", "(I)J", args, r2) ==
                  FX_OK,
              "factLong(20) streamed from the package");

        {
            jclass *fc = NULL;
            int i;

            for (i = 0; i < V2.nclasses; i++)
                if (strcmp(V2.classes[i]->name, "Fib") == 0)
                    fc = V2.classes[i];
            check(fc && fc->stored && fc->src_path != NULL,
                  "Fib parsed from its class file");
            if (fc) {
                int live = 0, huge = 0;

                for (i = 0; i < fc->nmethods; i++) {
                    if (!fc->methods[i].code)
                        continue;
                    live++;
                    if (fc->methods[i].code_len > 2048)
                        huge++;
                }
                check(fc->cp_count > 0 && fc->codes == NULL,
                      "only metadata is resident");
                /* one small method stays cached; nothing large does */
                check(huge == 0 && live <= 1,
                      "bytecode dropped except the cached helper");

                /* A failed load retries after releasing every body no frame
                 * is running (it may be the block between two free runs), so
                 * the release must not lose anything: the body is read back
                 * from the class file on the next call. */
                class_drop_idle_code(fc);
                live = 0;
                for (i = 0; i < fc->nmethods; i++)
                    if (fc->methods[i].code)
                        live++;
                check(live == 0, "idle bodies released");
                args[0].i = 15;
                check(vm_call_static(&V2, &T2, "Fib", "fib", "(I)I", args,
                                     r2) == FX_OK && r2[0].i == 610,
                      "body fetched again after a release");
            }
        }
        check(vm_load_class(&V2, "Fib$Cell") != NULL,
              "inner class streamed from the package");

        /* A streamed body larger than one code window is paged: only a window
         * is resident, and the interpreter must cross it in both directions
         * (the loop jumps back over the whole body every iteration) and read a
         * switch table that sits in a later window. */
        {
            jclass *bc = vm_load_class(&V2, "Big");
            jmethod *bm = NULL;
            int32_t last = 0;

            check(bc != NULL, "Big streams from the package");
            if (bc)
                bm = class_find_method(bc, "big", "([II)I");
            check(bm != NULL && bm->code_len > CLASS_CODE_WIN,
                  "big() is longer than one code window");
            args[0].i = 0;
            check(vm_call_static(&V2, &T2, "Big", "last", "()I", args, r2) ==
                      FX_OK,
                  "Big.last() streamed");
            last = r2[0].i;
            if (bm && bm->code_len > CLASS_CODE_WIN) {
                check(class_load_code(bc, bm) == FX_OK, "big() loads");
                check(bm->code_win_len == CLASS_CODE_WIN &&
                          bm->code_len > bm->code_win_len,
                      "only one window of big() is resident");
                check(class_code_seek(bc, bm, bm->code_len - 1) == FX_OK &&
                          bm->code_win == bm->code_len - CLASS_CODE_WIN,
                      "the last window ends with the body");
                class_put_code(bc, bm);
            }
            args[0].i = 0;
            check(vm_call_static(&V2, &T2, "Big", "run", "(I)I", args, r2) ==
                          FX_OK && r2[0].i == 1000,
                  "paged big(): loop not entered");
            args[0].i = 3;
            check(vm_call_static(&V2, &T2, "Big", "run", "(I)I", args, r2) ==
                          FX_OK && r2[0].i == 3009 + last,
                  "paged big(): three passes over the body");
            args[0].i = 77;
            check(vm_call_static(&V2, &T2, "Big", "run", "(I)I", args, r2) ==
                          FX_OK && r2[0].i == 7157 + last,
                  "paged big(): switch table in a later window");
            args[0].i = 3;
            check(vm_call_static(&V2, &T2, "Big", "runDeep", "(I)I", args,
                                 r2) == FX_OK && r2[0].i == 9,
                  "paged body: recursion sharing one window");
        }

        /* Resources stream out of the package: the bytes stay in flash, so an
         * asset larger than the heap can be read, and the position a skip()
         * lands on counts only what the MIDlet has actually consumed (read()
         * looks ahead into its own window). */
        {
            static unsigned char big[40000];
            char buf[96];
            vfs_file *wf;
            size_t i;
            jref ris;
            jslot a[2], r[2];
            size_t free_before, free_after;
            int ok = 1;

            for (i = 0; i < sizeof big; i++)
                big[i] = (unsigned char)(i * 7 + (i >> 8));
            wf = vfs_open("/CLS/big.bin", 1);
            check(wf && vfs_write(wf, big, (long)sizeof big) ==
                            (long)sizeof big,
                  "write a 40 KB resource");
            vfs_close(wf);

            a[0].r = vm_make_cstring(&V2, "/big.bin");
            free_before = heap_free_bytes(&V2.heap);
            snprintf(buf, sizeof buf, "open");
            check(vm_call_static(&V2, &T2, "java/io/ResourceInputStream",
                                 "open",
                                 "(Ljava/lang/String;)Ljava/io/ResourceInputStream;",
                                 a, r) == FX_OK && r[0].r != JREF_NULL,
                  "open a 40 KB resource");
            ris = r[0].r;
            free_after = heap_free_bytes(&V2.heap);
            check(free_before - free_after < 1024,
                  "opening a resource copies no bytes");

            for (i = 0; i < 3; i++) {
                if (vm_call(&V2, &T2,
                            vm_load_class(&V2,
                                          "java/io/ResourceInputStream"),
                            "read", "()I", ris, NULL, r) != FX_OK ||
                    r[0].i != big[i])
                    ok = 0;
            }
            check(ok, "read() returns the resource's bytes");

            jslot_set_long(args, 1000);    /* skip from what was consumed */
            if (vm_call(&V2, &T2,
                        vm_load_class(&V2, "java/io/ResourceInputStream"),
                        "skip", "(J)J", ris, args, r) != FX_OK)
                ok = 0;
            if (vm_call(&V2, &T2,
                        vm_load_class(&V2, "java/io/ResourceInputStream"),
                        "read", "()I", ris, NULL, r) != FX_OK ||
                r[0].i != big[1003])
                ok = 0;
            check(ok, "skip() counts from the consumed position");

            if (vm_call(&V2, &T2,
                        vm_load_class(&V2, "java/io/ResourceInputStream"),
                        "available", "()I", ris, NULL, r) == FX_OK)
                check(r[0].i == (int)(sizeof big) - 1004,
                      "available() reports what is left");

            /* The trace a failure screen reads: which resource was touched,
             * how much of it was consumed, and whether any open was refused. */
            {
                char name[24], fname[24];
                long size = 0, pos = 0;
                int opened = 0;

                natives_res_last(name, sizeof name, &size, &pos, &opened);
                check(opened && size == (long)sizeof big &&
                          strcmp(name, "big.bin") == 0 && pos == 1004,
                      "the trace names the last resource, its size and position");
                check(natives_res_failures(fname, sizeof fname) == 0,
                      "no failed opens yet");

                a[0].r = vm_make_cstring(&V2, "/absent.bin");
                check(vm_call_static(&V2, &T2,
                                     "java/io/ResourceInputStream", "open",
                                     "(Ljava/lang/String;)Ljava/io/ResourceInputStream;",
                                     a, r) == FX_OK && r[0].r == JREF_NULL,
                      "a missing resource opens as null");
                check(natives_res_failures(fname, sizeof fname) == 1 &&
                          strcmp(fname, "absent.bin") == 0,
                      "a refused open is counted with its name");
                natives_res_clear();
                check(natives_res_failures(fname, sizeof fname) == 0 &&
                          (natives_res_last(name, sizeof name, &size, &pos,
                                            &opened),
                           name[0] == 0),
                      "a new attempt starts with an empty trace");
            }

            vm_call(&V2, &T2, vm_load_class(&V2, "java/io/ResourceInputStream"),
                    "close", "()V", ris, NULL, r);
            vfs_remove("/CLS/big.bin");
        }

        vm_free(&V2);

        /* tidy up: the unpacked files, then the directories */
        hostvfs_set_root(hroot);
        {
            vfs_dir *d = vfs_opendir("/CLS");
            vfs_dirent de;
            char p[128];

            while (d && vfs_readdir(d, &de) == 1) {
                if (de.is_dir)
                    continue;
                snprintf(p, sizeof p, "/CLS/%s", de.name);
                vfs_remove(p);
            }
            if (d)
                vfs_closedir(d);
        }
        vfs_remove("/CLS");
        hostvfs_set_root(".");
        vfs_remove(vroot);
    }

    /* Instruction lengths drive the constant-pool compactor's operand rewrite:
     * a mismeasured instruction shifts every later operand by a byte or more,
     * which shows up much later as a wrong method call. The switch forms are
     * the only variable-length ones that depend on the instruction's offset. */
    {
        /* off 1: opcode, 2 pad, default, npairs=2, two pairs -> 27 bytes */
        uint8_t looks[28] = { 0x1b, 0xab, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2 };
        /* off 2: opcode, 1 pad, default, low=0, high=2, three jumps -> 26 */
        uint8_t tables[28] = { 0x00, 0x00, 0xaa, 0,
                               0, 0, 0, 0,        /* default */
                               0, 0, 0, 0,        /* low = 0 */
                               0, 0, 0, 2 };      /* high = 2 */
        uint32_t w = 99;

        check(class_insn_len(looks, sizeof looks, 1, &w) == 27,
              "lookupswitch length is measured from its opcode");
        check(w == 0, "a switch carries no pool operand");
        check(class_insn_len(tables, sizeof tables, 2, &w) == 26,
              "tableswitch length is measured from its opcode");
        check(class_insn_len(tables, 14, 2, &w) == 0,
              "a switch with a truncated header is malformed");
        check(class_insn_len(tables, 2, 2, &w) == 0,
              "an offset outside the body is malformed");
        check(class_insn_len(looks, sizeof looks, 0, &w) == 1 && w == 0,
              "ordinary instructions are one byte");
    }

    if (failures) {
        printf("test_vm: %d failures\n", failures);
        return 1;
    }
    printf("test_vm: OK\n");
    return 0;
}
