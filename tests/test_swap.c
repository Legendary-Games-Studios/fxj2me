/* fxj2me tests: session swap file (extent reuse, page cache, lifetime).
 *
 * The device's short reads/writes are simulated by a second ctest run with
 * HOSTVFS_CHUNK set, so every transfer path has to loop. */
#include "mem.h"
#include "swap.h"
#include "vm.h"
#include "vfs.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

void hostvfs_set_root(const char *root);

static int failures = 0;

/* Extents are page-rounded, so the bookkeeping checks use the rounded size. */
#define ALIGNED(n) ((((size_t)(n)) + SWAP_PAGE - 1) / SWAP_PAGE * SWAP_PAGE)

static void check(int ok, const char *what)
{
    if (!ok) {
        printf("FAIL: %s\n", what);
        failures++;
    }
}

static unsigned char pat(size_t i, int seed)
{
    return (unsigned char)((i * 31u + (unsigned)seed * 97u) & 0xffu);
}

static void fill(unsigned char *b, size_t n, int seed)
{
    size_t i;
    for (i = 0; i < n; i++)
        b[i] = pat(i, seed);
}

static void write_pattern(long off, size_t n, int seed)
{
    unsigned char buf[256];
    size_t done = 0;

    while (done < n) {
        size_t chunk = n - done;
        if (chunk > sizeof buf)
            chunk = sizeof buf;
        fill(buf, chunk, seed + (int)(done / sizeof buf));
        check(swap_write(off + (long)done, buf, (long)chunk) == (long)chunk,
              "swap_write");
        done += chunk;
    }
}

static int read_pattern(long off, size_t n, int seed)
{
    unsigned char buf[256];
    size_t done = 0;

    while (done < n) {
        size_t chunk = n - done;
        if (chunk > sizeof buf)
            chunk = sizeof buf;
        if (swap_read(off + (long)done, buf, (long)chunk) != (long)chunk)
            return 0;
        {
            size_t i;
            int base = seed + (int)(done / sizeof buf);
            for (i = 0; i < chunk; i++)
                if (buf[i] != pat(i, base))
                    return 0;
        }
        done += chunk;
    }
    return 1;
}

static uint32_t file_size(void)
{
    uint32_t sz = 0;
    if (vfs_stat(SWAP_PATH, NULL, &sz) != 0)
        return 0xffffffffu;
    return sz;
}

/* End to end: a Java heap too small for the array, so the body moves to the
 * file while the 16-byte header stays in the heap. */
static void test_vm_swap(void)
{
    static unsigned char block[2048];
    vm V;
    jref a, small;
    unsigned char in[700], out[700];
    size_t i;

    check(vm_init(&V, block, sizeof block, NULL, NULL) == FX_OK, "vm_init");
    check(swap_begin(SWAP_PATH) == 0, "swap_begin for vm");

    small = vm_alloc(&V, 64, NULL, JBLK_ARRAY, 64);
    check(small != JREF_NULL, "small array allocated");
    check(!vm_arr_swapped(&V, small), "small array stays in RAM");

    a = vm_alloc(&V, 4096, NULL, JBLK_ARRAY, 4096);
    check(a != JREF_NULL, "large array allocated through the swap");
    check(vm_arr_swapped(&V, a), "large array body is in the file");
    check(heap_hdr(&V.heap, a)->aux == 4096, "swapped array keeps its length");

    for (i = 0; i < sizeof in; i++) {
        in[i] = pat(i, 7);
        out[i] = 0;
    }
    check(vm_arr_write(&V, a, 300, in, (uint32_t)sizeof in) ==
              (long)sizeof in,
          "write into a swapped array");
    check(vm_arr_read(&V, a, 300, out, (uint32_t)sizeof out) ==
              (long)sizeof out,
          "read from a swapped array");
    check(memcmp(in, out, sizeof in) == 0, "swapped bytes round-trip");

    /* Bounds are still the JVM's: one byte past the end is refused. */
    check(vm_arr_read(&V, a, 4096, out, 1) == -1, "read past the end fails");

    heap_free(&V.heap, a);
    check(swap_used() == 0, "freeing the array releases its extent");
    swap_end();
}

int main(void)
{
    char host_root[64], vfs_root[64];
    long a, b, c;

    snprintf(vfs_root, sizeof vfs_root, "/swaptmp-%d", (int)getpid());
    snprintf(host_root, sizeof host_root, "swaptmp-%d", (int)getpid());
    hostvfs_set_root(".");
    check(vfs_mkdir(vfs_root) == 0, "create test root");
    hostvfs_set_root(host_root);

    /* Lifetime: begin creates, end deletes. */
    check(swap_begin(SWAP_PATH) == 0, "swap_begin");
    check(swap_active(), "active after begin");
    check(file_size() == 0, "new file is empty");

    /* Extents are page-aligned and do not overlap. */
    a = swap_alloc(2000);
    check(a == 0, "first extent at 0");
    b = swap_alloc(5000);
    check(b == (long)ALIGNED(2000), "second extent page-aligned");
    check(swap_used() == ALIGNED(2000) + ALIGNED(5000),
          "used counts page-rounded extents");

    /* Two live extents, written in full: this evicts cache pages between
     * them, so it also proves dirty pages are written back. */
    write_pattern(a, 2000, 1);
    write_pattern(b, 5000, 2);
    check(read_pattern(a, 2000, 1), "first extent intact");
    check(read_pattern(b, 5000, 2), "second extent intact");

    /* A third extent shares the cache with both. */
    c = swap_alloc(3000);
    check(c == (long)(ALIGNED(2000) + ALIGNED(5000)),
          "third extent after the bump");
    write_pattern(c, 3000, 3);
    check(read_pattern(a, 2000, 1), "first extent intact after third");
    check(read_pattern(c, 3000, 3), "third extent intact");

    /* Reuse: a released extent goes back to the free list and is zeroed. */
    swap_release(a, 2000);
    check(swap_used() == ALIGNED(5000) + ALIGNED(3000),
          "release drops used bytes");
    {
        long d = swap_alloc(1500);
        unsigned char zero[1500];
        check(d == 0, "released extent reused");
        check(swap_read(d, zero, (long)sizeof zero) == (long)sizeof zero,
              "reused extent readable");
        check(zero[0] == 0 && zero[SWAP_PAGE - 1] == 0 && zero[1499] == 0,
              "reused extent is zeroed");
        swap_release(d, 1500);
    }

    /* Reset drops everything without deleting the file. */
    swap_reset();
    check(swap_used() == 0, "reset clears used bytes");
    check(file_size() != 0xffffffffu, "file survives reset");

    swap_end();
    check(!swap_active(), "inactive after end");
    check(file_size() == 0xffffffffu, "end deletes the file");

    /* Crash recovery: a file left behind is removed and recreated empty. */
    {
        vfs_file *f = vfs_open(SWAP_PATH, 1);
        check(f != NULL, "plant stale file");
        if (f) {
            vfs_write(f, "stale", 5);
            vfs_close(f);
        }
    }
    check(swap_begin(SWAP_PATH) == 0, "begin after a crash");
    check(file_size() == 0, "stale file removed on begin");
    swap_end();

    test_vm_swap();

    if (failures) {
        printf("test_swap: %d failures\n", failures);
        return 1;
    }
    printf("test_swap: OK\n");
    return 0;
}
