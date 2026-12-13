/* fxj2me tests: cooperative yield points.
 *
 * A MIDlet that starts a Thread runs its loop on the only interpreter stack,
 * so the launcher never regains control. Thread.sleep/yield (and
 * Canvas.serviceRepaints, which yields) must therefore hand the system a
 * tick from inside the loop: service the pending paint, deliver keys, and
 * present the frame. The second half proves an unfinished loop can still be
 * left: an aborted tick unwinds the MIDlet's own stack with a reason.
 *
 * usage: test_yield <boot.jar> <yield.jar>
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

static int32_t get_si(const char *cls, const char *field)
{
    jclass *c = vm_load_class(&V, cls);
    uint32_t slot;
    if (!c || class_find_field(c, field, "I", true, &slot, NULL) != FX_OK)
        return -1;
    return c->static_vals[slot].i;
}

static void set_sb(const char *cls, const char *field, int32_t val)
{
    jclass *c = vm_load_class(&V, cls);
    uint32_t slot;
    if (c && class_find_field(c, field, "Z", true, &slot, NULL) == FX_OK)
        c->static_vals[slot].i = val;
}

/*--- platform hook -----------------------------------------------------*/

static int ticks;
static int key_sent;
static long last_ms = -1;

/* One tick from inside the MIDlet's thread: deliver a key once, then stop the
 * loop on the last of the six handles (two per frame, three frames). */
static int hook_tick(long ms)
{
    ticks++;
    last_ms = ms;
    if (!key_sent) {
        key_sent = 1;
        return midp_key(-5, MIDP_KEY_DOWN);
    }
    if (ticks == 6)
        set_sb("YieldMidlet", "stop", 1);
    return FX_OK;
}

static int hook_abort(long ms)
{
    (void)ms;
    return midp_abort("Stopped.");
}

int main(int argc, char **argv)
{
    const char *boot_path = argc > 1 ? argv[1] : "boot.jar";
    const char *app_path = argc > 2 ? argv[2] : "yield.jar";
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
    check(strcmp(info.cls, "YieldMidlet") == 0, "MIDlet-1 class");

    check(vm_init(&V, heap, sizeof heap, &boot, &app) == FX_OK, "vm_init");
    memset(&T, 0, sizeof T);
    T.vm = &V;
    V.thread = &T;

    midp_set_service(hook_tick);
    if (midp_start(&V, &T, &info) != FX_OK) {
        printf("FAIL: midp_start -> %s\n", midp_error());
        return 1;
    }

    /*--- the loop runs to completion through the yield hook ----------*/
    check(midp_poll() == FX_OK, "poll through the thread");
    check(get_si("YieldMidlet", "frames") == 3, "three frames from run()");
    check(ticks == 6, "sleep and yield both serviced a tick");
    check(get_si("YieldMidlet", "keyHits") == 1, "key delivered from a tick");
    check(last_ms == 0, "yield asks for no delay of its own");

    check(midp_finished(), "notifyDestroyed after the loop");

    f = midp_frame();
    check(f != NULL, "frame available");
    if (f) {
        check(px(f, 6, 6) == 1, "frame painted from the thread is shown");
        check(px(f, 101, 51) == 0, "pump's first frame was replaced");
    }
    check(midp_error()[0] == 0, "no runtime error");

    /*--- an endless loop can still be left ---------------------------*/
    midp_set_service(hook_abort);
    midp_stop();
    {
        midlet_info loop;

        memset(&loop, 0, sizeof loop);
        snprintf(loop.name, sizeof loop.name, "Loop");
        snprintf(loop.cls, sizeof loop.cls, "LoopMidlet");
        snprintf(loop.midlet_name, sizeof loop.midlet_name, "Loop");
        check(midp_start(&V, &T, &loop) == FX_OK, "second launch");
        check(midp_poll() == FX_ERR_JAVA, "abort unwinds the MIDlet stack");
        check(midp_finished(), "abort marks the MIDlet finished");
        if (strcmp(midp_error(), "Stopped.") != 0) {
            printf("  abort reason: '%s'\n", midp_error());
            check(0, "abort reason reported");
        }
    }
    midp_set_service(NULL);

    if (failures) {
        printf("test_yield: %d failures\n", failures);
        return 1;
    }
    printf("test_yield: OK\n");
    return 0;
}
