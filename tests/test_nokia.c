/* fxj2me tests: Nokia UI API — FullCanvas (the superclass Asphalt needs) and
 * DirectGraphics pixel access, end to end through the MIDP launcher.
 *
 * usage: test_nokia <boot.jar> <nokia.jar>
 */
#include "classfile.h"
#include "manifest.h"
#include "midp.h"
#include "vm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;
static vm V;
static jthread T;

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

static int px(const uint8_t *f, int x, int y)
{
    return (f[y * (MIDP_FRAME_W / 8) + (x >> 3)] >> (7 - (x & 7))) & 1;
}

static int32_t get_si(const char *cls, const char *field, const char *desc)
{
    jclass *c = vm_load_class(&V, cls);
    uint32_t slot;

    if (!c || class_find_field(c, field, desc, true, &slot, NULL) != FX_OK)
        return -1;
    return c->static_vals[slot].i;
}

int main(int argc, char **argv)
{
    const char *boot_path = argc > 1 ? argv[1] : "boot.jar";
    const char *app_path = argc > 2 ? argv[2] : "nokia.jar";
    static unsigned char heap[2 * 1024 * 1024];
    unsigned char *boot_blob, *app_blob;
    size_t boot_len = 0, app_len = 0;
    jar boot, app;
    midlet_info info;
    const uint8_t *f;

    boot_blob = read_file(boot_path, &boot_len);
    app_blob = read_file(app_path, &app_len);
    if (!boot_blob || !app_blob) {
        printf("SKIP: missing %s / %s\n", boot_path, app_path);
        return 77;
    }
    check(jar_open(&boot, boot_blob, boot_len) == FX_OK, "jar_open boot");
    check(jar_open(&app, app_blob, app_len) == FX_OK, "jar_open app");
    check(manifest_parse(&app, &info) == FX_OK, "manifest_parse");
    check(strcmp(info.cls, "NokiaMidlet") == 0, "MIDlet-1 class");

    check(vm_init(&V, heap, sizeof heap, &boot, &app) == FX_OK, "vm_init");
    memset(&T, 0, sizeof T);
    T.vm = &V;
    V.thread = &T;

    if (midp_start(&V, &T, &info) != FX_OK) {
        printf("FAIL: midp_start -> %s\n", midp_error());
        return 1;
    }
    check(midp_poll() == FX_OK, "first poll");
    if (midp_error()[0])
        printf("midp_error: %s\n", midp_error());

    check(get_si("NokiaMidlet", "resFirst", "I") == 'r',
          "getResourceAsStream first byte");
    check(get_si("NokiaMidlet", "resRest", "I") == 8,
          "getResourceAsStream rest of the entry");
    check(get_si("NokiaCanvas", "paints", "I") == 1, "FullCanvas painted");
    check(get_si("NokiaCanvas", "screenMode", "I") == 1,
          "setFullScreenMode/isFullScreenMode");

    /* getPixels saw four black pixels out of the 4x2 565 block */
    check(get_si("NokiaCanvas", "darkCount", "I") == 4, "getPixels dark count");
    check(get_si("NokiaCanvas", "firstIsWhite", "I") == 0,
          "getPixels first pixel black");

    f = midp_frame();
    check(f != NULL, "frame available");
    if (f) {
        /* 565 block: black, white, black, white on both rows */
        check(px(f, 10, 10) == 1, "565 black");
        check(px(f, 11, 10) == 0, "565 white");
        check(px(f, 12, 10) == 1, "565 row 0 third black");
        check(px(f, 13, 10) == 0, "565 row 0 ends white");
        check(px(f, 10, 11) == 1, "565 row 1 starts black");
        check(px(f, 11, 11) == 0, "565 row 1 white");
        check(px(f, 12, 11) == 1, "565 row 1 third black");
        /* ROTATE_90 block at (40,10): 2 wide, 4 tall */
        check(px(f, 40, 10) == 1, "rotated top-left is black");
        check(px(f, 41, 10) == 1, "rotated top-right is black");
        check(px(f, 41, 11) == 0, "rotated white stays white");
        check(px(f, 40, 12) == 1, "rotated third row black");
        check(px(f, 40, 13) == 0, "rotated bottom-left white");
        check(px(f, 41, 13) == 0, "rotated bottom-right white");
        check(px(f, 42, 10) == 0, "rotated block is 2 wide");
        check(px(f, 40, 14) == 0, "rotated block is 4 tall");
    }

    midp_stop();
    printf(failures ? "test_nokia: %d failures\n" : "test_nokia: ok\n",
           failures);
    return failures ? 1 : 0;
}
