/* fxj2me — J2ME emulator shell for the fx-9750GIII.
 *
 * Phone-style application management: the shell lists installed MIDlet
 * suites (AMS records under the suites directory), installs a suite from a
 * jar plus its optional JAD descriptor, launches any MIDlet of a suite, and
 * uninstalls whole suites. See ams.h for the install rules.
 *
 * Memory: the stock OS maps only 32k of user RAM to add-ins and the linker
 * script exposes 6k statically; everything else is malloc()'d at runtime.
 * All lists are heap-allocated. */
#include <gint/clock.h>
#include <gint/display.h>
#include <gint/hardware.h>
#include <gint/keyboard.h>
#include <gint/kmalloc.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ams.h"
#include "fscfg.h"
#include "jar.h"
#include "manifest.h"
#include "midp.h"
#include "natives.h"
#include "ocmem.h"
#include "scan.h"
#include "selftest.h"
#include "swap.h"
#include "vfs.h"
#include "vm.h"

/* The boot class library is prelinked into a const flash image at build time
 * (tools/gen_bootimg.c, romclass.h): the VM serves java and javax classes
 * straight out of it, so no boot jar is loaded or parsed at run time. */

#define MAX_ITEMS 48
#define PICK_MAX  32
#define ROWS      4
#define ROW_Y0    12
#define ROW_PITCH 10

enum {
    SCR_MENU, SCR_PLAY, SCR_SUITE, SCR_SCAN, SCR_SETTINGS, SCR_PICKER, SCR_MSG,
    SCR_QUIT
};

static fxj2me_cfg cfg;
static jar_entry *items;            /* scan results (install screen) */
static jar_list list;
static ams_suite *suites;           /* installed suite records */
static ams_list slist;
static int sel_suite;               /* suite index for SCR_SUITE */
static int pick_target;             /* cfg field the picker edits */
static char pick_cur[CFG_MAX_PATH];
static char pick_names[PICK_MAX][32];
static int pick_ndirs;
/* Bumped whenever the fault screen changes, and printed in its footer: a photo
 * of the screen then says which add-in on the card produced the reading, which
 * no other part of the screen can tell apart. */
#define FAULT_TAG "b7"

static char msg_title[24], msg_text[256], msg_note[40];
static int msg_back;

/*--- drawing helpers ---------------------------------------------------*/

static void draw_title(const char *s)
{
    dprint(1, 1, C_BLACK, "%s", s);
}

static void draw_footer(const char *s)
{
    dprint(1, 55, C_BLACK, "%s", s);
}

static void draw_row(int y, const char *text, int selected)
{
    if (selected) {
        drect(0, y - 2, 127, y + 8, C_BLACK);
        dprint(2, y, C_WHITE, "%s", text);
    } else {
        dprint(2, y, C_BLACK, "%s", text);
    }
}

/* Keep the selected row inside the 4-row window. */
static void adj_top(int sel, int *top, int count)
{
    if (sel < *top)
        *top = sel;
    if (sel >= *top + ROWS)
        *top = sel - ROWS + 1;
    if (*top > count - ROWS)
        *top = count - ROWS;
    if (*top < 0)
        *top = 0;
}

/* ymax is exclusive: the caller may reserve the last row for something else. */
static void draw_wrapped(const char *s, int y, int ymax)
{
    char line[32];
    int len = 0;

    while (*s && y < ymax) {
        int wl = 0;
        if (*s == '\n') {               /* a message may ask for its own break */
            if (len > 0) {
                line[len] = 0;
                dprint(1, y, C_BLACK, "%s", line);
                y += 10;
                len = 0;
            }
            s++;
            continue;
        }
        while (s[wl] && s[wl] != ' ' && s[wl] != '\n')
            wl++;
        if (wl > 20)
            wl = 20;                    /* hard-break very long words */
        if (len > 0 && len + 1 + wl > 21) {
            line[len] = 0;
            dprint(1, y, C_BLACK, "%s", line);
            y += 10;
            len = 0;
        }
        if (len > 0)
            line[len++] = ' ';
        memcpy(line + len, s, (size_t)wl);
        len += wl;
        s += wl;
        while (*s == ' ')
            s++;
    }
    if (len > 0 && y < ymax) {
        line[len] = 0;
        dprint(1, y, C_BLACK, "%s", line);
    }
}

/* The VM names exceptions fully qualified, and "java.lang." is half a line on
 * a 21-column screen: show the class alone. */
static const char *msg_short(const char *s)
{
    return strncmp(s, "java.lang.", 10) == 0 ? s + 10 : s;
}

/* What the attempt's first raise was, whatever became of it: a suite that
 * swallows a load failure and later dies on the null it left behind shows only
 * the second failure, which is never the one worth fixing. */
typedef struct {
    char exc[24];       /* class name, last segment ("OutOfMemoryError") */
    char where[32];     /* "Class.method+pc", or "" when unknown */
} fault_origin;

/* 21 columns: the names that matter on this screen do not fit whole. */
static const char *exc_short_name(const char *n)
{
    if (strcmp(n, "OutOfMemoryError") == 0)               return "OOM";
    if (strcmp(n, "NullPointerException") == 0)           return "NPE";
    if (strcmp(n, "IllegalArgumentException") == 0)       return "IAE";
    if (strcmp(n, "IllegalStateException") == 0)          return "ISE";
    if (strcmp(n, "ArrayIndexOutOfBoundsException") == 0) return "AIOOBE";
    if (strcmp(n, "StringIndexOutOfBoundsException") == 0) return "SIOOBE";
    if (strcmp(n, "IndexOutOfBoundsException") == 0)      return "IOOBE";
    if (strcmp(n, "ClassCastException") == 0)             return "CCE";
    if (strcmp(n, "IOException") == 0)                    return "IOE";
    return n;
}

static void set_msg(const char *title, const char *text, int back)
{
    snprintf(msg_title, sizeof msg_title, "%s", title);
    snprintf(msg_text, sizeof msg_text, "%s", msg_short(text));
    msg_note[0] = 0;
    msg_back = back;
}

/* How much RAM the OS hands over, versus its largest single run. The Java
 * heap must be one run (references are offsets), so the largest run caps it —
 * but a total far above the largest run means the OS is fragmenting, which is
 * a different problem from the block being small. Probe before the VM is
 * resident and hand every chunk straight back. */
#define PROBE_MAX 64
static size_t probe_total_free(size_t chunk)
{
    void *p[PROBE_MAX];
    size_t n = 0, total;

    while (n < PROBE_MAX) {
        p[n] = malloc(chunk);
        if (!p[n])
            break;
        n++;
    }
    total = n * chunk;
    while (n > 0)
        free(p[--n]);
    return total;
}

/* A failure screen carries the numbers the next report needs: the block the
 * probe measured, what the Java heap had left, and how much RAM was there
 * before the VM took any. "Out of memory" alone cannot say whether the suite
 * was a few bytes short or a whole level short, and the calculator is the
 * only machine that can answer it. The total goes in the title: the message
 * area has one spare row and the exception needs the rest. */
/* A title token is added whole or not at all: half of " oom" says nothing and
 * spends columns the screen does not have. */
static void msg_title_add(const char *s)
{
    size_t a = strlen(msg_title), b = strlen(s);

    if (a + b < sizeof msg_title)
        memcpy(msg_title + a, s, b + 1);
}

static void msg_add_heap(size_t heap_size, size_t heap_free, size_t other,
                         int attempt)
{
    /* One row is 21 columns and the note row now carries the run's first raise,
     * so the numbers share the title: t = rung, +k = what the OS would still
     * hand over outside the Java heap (several k means the heap's share ran
     * out, not the machine), h/f = heap and free in k. */
    snprintf(msg_title, sizeof msg_title, "t%d +%uk h%ukf%uk", attempt,
             (unsigned)(other >> 10), (unsigned)(heap_size >> 10),
             (unsigned)(heap_free >> 10));
}

/*--- path helpers ------------------------------------------------------*/

static void path_parent(char *dst, long cap, const char *path)
{
    long n = (long)strlen(path), i;
    if (n <= 1) {
        if (cap > 1) {
            dst[0] = '/';
            dst[1] = 0;
        }
        return;
    }
    i = n - 1;
    while (i > 0 && path[i] != '/')
        i--;
    if (i == 0) {
        dst[0] = '/';
        dst[1] = 0;
        return;
    }
    if (i >= cap)
        i = cap - 1;
    memcpy(dst, path, (size_t)i);
    dst[i] = 0;
}

/*--- MIDlet runner ----------------------------------------------------*/

/* Map calculator keys to MIDP key codes (Canvas.UP_KEY..SELECT_KEY and
 * phone keys KEY_NUM0..). F1/F6 stay reserved for the soft keys. */
static int map_key(int key)
{
    switch (key) {
    case KEY_UP:    return -1;
    case KEY_DOWN:  return -2;
    case KEY_LEFT:  return -3;
    case KEY_RIGHT: return -4;
    case KEY_EXE:   return -5;
    case KEY_0:     return 48;
    case KEY_1:     return 49;
    case KEY_2:     return 50;
    case KEY_3:     return 51;
    case KEY_4:     return 52;
    case KEY_5:     return 53;
    case KEY_6:     return 54;
    case KEY_7:     return 55;
    case KEY_8:     return 56;
    case KEY_9:     return 57;
    case KEY_LEFTP: return 35;   /* "(" -> '#' (flag/pound)  */
    case KEY_RIGHTP:return 42;   /* ")" -> '*' (star)        */
    case KEY_DEL:   return -8;   /* clear/backspace           */
    default:        return 0;
    }
}

/* Run one MIDlet of an installed suite. `path` is the suite's unpacked
 * package (pkg.h) and `info` the selected MIDlet with its merged (manifest +
 * descriptor) attributes. Class bytes are read from storage per class, so no
 * jar image is held in RAM. The frame occupies the whole screen; EXIT
 * destroys the MIDlet, F1..F6 fire its Commands in order. Returns SCR_SUITE
 * on exit, or SCR_MSG on failure. */
/* The scan and suite-record arrays only serve the list screens. Handing their
 * RAM to the VM during a launch matters far more than keeping them warm: at
 * ~11k they were several times the class-load headroom. */
static void drop_lists(void)
{
    free(items);
    items = NULL;
    free(suites);
    suites = NULL;
    slist.items = NULL;
    slist.count = 0;
    slist.cap = 0;
}

static int restore_lists(void)
{
    if (!items)
        items = malloc(MAX_ITEMS * sizeof *items);
    if (!suites)
        suites = malloc(MAX_ITEMS * sizeof *suites);
    return (items && suites) ? 0 : -1;
}

/* One key event into the MIDlet (shared by the pump loop and app_tick). */
static int app_key_event(key_event_t ev)
{
    int code = map_key(ev.key);
    int r = FX_OK;

    if (ev.type == KEYEV_DOWN) {
        if (ev.key >= KEY_F1 && ev.key <= KEY_F6)
            r = midp_softkey(ev.key - KEY_F1);
        else if (code)
            r = midp_key(code, MIDP_KEY_DOWN);
    } else if (ev.type == KEYEV_UP && code) {
        r = midp_key(code, MIDP_KEY_UP);
    }
    return r;
}

/* System tick run from inside the MIDlet's own thread (Thread.sleep/yield).
 * A game loop never returns to the pump, so this is where the keypad, the
 * screen and the frame rate are serviced. */
static int app_tick(long ms)
{
    static unsigned last_gen = ~0u;
    key_event_t ev = pollevent();
    const uint8_t *f;
    unsigned gen;
    int r;

    if (ev.type == KEYEV_DOWN && ev.key == KEY_EXIT)
        return midp_abort("Stopped.");
    r = app_key_event(ev);
    if (r != FX_OK)
        return r;
    if (midp_finished())
        return FX_OK;
    gen = midp_frame_gen();
    if (gen != last_gen) {                /* present only real frames */
        f = midp_frame();
        if (f) {
            memcpy(gint_vram, f, MIDP_FRAME_SIZE);
            dupdate();
        }
        last_gen = gen;
    }
    /* The MIDlet asked for this delay; pacing is its business, not ours. */
    if (ms > 0)
        sleep_ms(ms > 200 ? 200 : ms);
    return FX_OK;
}

/* A memory fault is worth another launch with a bigger Java heap: attempt 1
 * splits the largest free block evenly, and a suite that keeps its level
 * arrays in RAM at once needs more than its half, while its classes load
 * lazily and cost nothing until they are used. Anything else is a real fault
 * and retrying it would only repeat the same seconds of startup -- except a
 * run that saw an OutOfMemoryError and caught it: Asphalt's font loader runs
 * the even split dry (a 260-byte byte[] with 196 bytes free, `c.c()V+183`),
 * the suite swallows the error, and the next text screen dies with a
 * NullPointerException because the glyph table was never built. That NPE is
 * not a real fault, so the attempt's `oom_seen` also counts as memory. The
 * heavier signal is `alloc_fail`: the heap itself came back empty, even if the
 * suite turned that into an NPE or an IOException without raising the error.
 * A retry only costs the next few seconds of startup, and a healthy run never
 * records one. */
static int mem_fail(const char *err)
{
    return strstr(err, "emory") != NULL        /* OutOfMemory, out of memory */
        || strstr(err, "loading class") != NULL
        || strstr(err, "method code") != NULL;
}

/* One launch: carve a Java heap from `pct` percent of the largest free block,
 * pump the MIDlet, then release everything. Returns FX_OK when the MIDlet
 * finished or the user pressed EXIT; *heap_size and *heap_free report what the
 * attempt ran with, for the failure screen. */
static int run_attempt(const char *path, const midlet_info *info, unsigned pct,
                       size_t keep, size_t *heap_size, size_t *heap_free,
                       size_t *free_other, int *oom_seen,
                       unsigned *alloc_fail, fault_origin *was)
{
    void *java_heap = NULL;
    size_t size = 0;
    vm *V = calloc(1, sizeof *V);
    jthread *T = calloc(1, sizeof *T);
    int inited = 0, r = FX_ERR;

    *heap_size = *heap_free = *free_other = 0;
    if (oom_seen)
        *oom_seen = 0;
    if (alloc_fail)
        *alloc_fail = 0;
    if (was) {
        was->exc[0] = 0;
        was->where[0] = 0;
    }
    if (!V || !T)
        goto out;
    /* A fresh extent table per attempt; the previous heap's arrays are gone
     * with the heap, so their extents are dead. */
    swap_reset();
    natives_res_clear();         /* the trace is this attempt's, not the last */
    java_heap = pct ? probe_share(&size, pct) : probe_reserve(&size, keep);
    if (!java_heap || size < 4 * 1024)
        goto out;
    if (vm_init(V, java_heap, size, NULL, NULL) != FX_OK)
        goto out;
    inited = 1;
    snprintf(V->app_dir, sizeof V->app_dir, "%s", path);  /* classes from flash */
    memset(T, 0, sizeof *T);
    T->vm = V;
    V->thread = T;

    r = midp_start(V, T, info);
    if (r == FX_OK) {
        midp_set_service(app_tick);
        for (;;) {
            key_event_t ev = pollevent();

            if (ev.type == KEYEV_DOWN && ev.key == KEY_EXIT)
                break;
            r = app_key_event(ev);
            if (r == FX_OK)
                r = midp_poll();
            if (r != FX_OK)
                break;
            if (midp_finished())
                break;

            {
                const uint8_t *f = midp_frame();
                if (f)
                    memcpy(gint_vram, f, MIDP_FRAME_SIZE);
            }
            dupdate();
            sleep_ms(16);                  /* cap the pump at ~60 fps */
        }
        midp_set_service(NULL);
        midp_stop();
    }
out:
    if (inited) {
        *heap_size = size;
        *heap_free = heap_free_bytes(&V->heap);
        if (oom_seen)
            *oom_seen = V->oom_seen;
        if (alloc_fail)
            *alloc_fail = V->alloc_fail;
        if (was) {
            snprintf(was->exc, sizeof was->exc, "%s", V->first_exc);
            snprintf(was->where, sizeof was->where, "%s", V->first_where);
        }
        if (r != FX_OK)     /* fault time, before the heap goes back: probed
                             * here, where fragmenting costs nothing. 512-byte
                             * chunks, the code window's size: b5/b6 reported
                             * `+0k` for 1 KB chunks while the arena had to hold
                             * a window, and the finer probe says whether any
                             * hole of window size is left at all. */
            *free_other = probe_total_free(512);
        vm_free(V);
    }
    free(T);
    free(V);
    free(java_heap);
    return r;
}

static int run_screen(const char *path, const midlet_info *info,
                      const char *name)
{
    /* Attempt 1 is the even split every verified suite runs in. Attempt 2
     * leans on the objects; attempt 3 hands them the whole block bar the
     * class need measured at the previous fault (Asphalt: ~10k — at 8.7k of
     * headroom it failed loading class c with 32k of its heap untouched).
     *
     * The last two rungs differ by 1 KB because that is the width of the
     * class-loading frontier once metadata is on-chip: on the host model of
     * this machine, a 47 KB block loads Asphalt at a 28 KB heap and is one
     * code window short at 29 KB. On this unit `block - 18 KB` lands on 29 KB
     * (the device reported `heap 29k free 25k` failing to load class c), so
     * the 19 KB rung is the one that gets in — and `block - 19 KB` denied a
     * 1,288-byte window as well (b6), which is why the window is 512 B now. */
    static const struct { unsigned pct; size_t keep; } heap_try[] = {
        { 50, 0 },
        { 68, 0 },
        { 0, 12 * 1024 },
        { 0, 18 * 1024 },            /* class metadata measured over 12k */
        { 0, 19 * 1024 },            /* 1 KB more arena: the loading frontier */
    };
    size_t heap_size = 0, heap_free = 0, free_other = 0;
    int oom_seen = 0;
    unsigned alloc_fail = 0;
    fault_origin was = { "", "" };
    int next = SCR_SUITE;
    int attempt = 0, i, r = FX_OK;

    dclear(C_WHITE);
    draw_title("Run");
    dprint(1, 14, C_BLACK, "Loading...");
    {
        char nbuf[22];
        snprintf(nbuf, sizeof nbuf, "%s", name);
        dprint(1, 26, C_BLACK, "%s", nbuf);
    }
    dupdate();

    {
        int is_dir = 0;
        if (vfs_stat(path, &is_dir, NULL) != 0 || !is_dir) {
            set_msg("Run", "Suite package is missing.", SCR_SUITE);
            return SCR_MSG;
        }
    }
    drop_lists();             /* the VM gets every byte the lists were using */

    for (i = 0; i < (int)(sizeof heap_try / sizeof heap_try[0]); i++) {
        size_t hs = 0, hf = 0, fo = 0;

        attempt = i + 1;
        if (i > 0) {
            dclear(C_WHITE);
            draw_title("Run");
            dprint(1, 14, C_BLACK, "Retry %d: more heap", attempt);
            dupdate();
        }
        r = run_attempt(path, info, heap_try[i].pct, heap_try[i].keep,
                        &hs, &hf, &fo, &oom_seen, &alloc_fail, &was);
        if (r == FX_OK)
            break;
        heap_size = hs;
        heap_free = hf;
        free_other = fo;
        if (!mem_fail(midp_error()) && !oom_seen && !alloc_fail)
            break;                  /* a real fault: retrying cannot help */
    }
    if (r != FX_OK) {
        set_msg("Run", midp_error()[0] ? midp_error()
                                       : "Out of memory (Java heap).",
                SCR_SUITE);
        msg_add_heap(heap_size, heap_free, free_other, attempt);
        /* The heap line is one full row: "heap 22k free 9k af1 sw3k" is 26
         * columns on a 21-column screen, and draw_wrapped drops what does not
         * fit without saying so. The retry evidence goes in the title instead,
         * where a full row is free: "t2 +28k h29kf4k af1" is 21.
         *
         * The asset trace comes first, because it is the only row that can
         * say whether a suite's own loader ever got its data: "V7/7" is the
         * last resource opened (first letter of its name, KB it consumed of
         * KB it holds), "V!2" means two opens failed, the first named V. A
         * run with no open at all shows "-". When the token is present the
         * flags after it may not fit; the note row carries the first raise, so
         * a swallowed OOM is not lost with them. */
        {
            char tok[16];
            char rn[24], fn[24];
            long rsz = 0, rpos = 0;
            int rok = 0, rfail;

            rfail = natives_res_failures(fn, sizeof fn);
            natives_res_last(rn, sizeof rn, &rsz, &rpos, &rok);
            if (rfail > 0)
                snprintf(tok, sizeof tok, " %c!%d", fn[0] ? fn[0] : '?',
                         rfail);
            else if (!rn[0])
                snprintf(tok, sizeof tok, " -");
            else if (rok)
                snprintf(tok, sizeof tok, " %c%ld/%ld", rn[0],
                         (rpos + 1023) / 1024, (rsz + 1023) / 1024);
            else
                snprintf(tok, sizeof tok, " %c!", rn[0]);
            msg_title_add(tok);
            if (oom_seen) {         /* the message may be a caught OOM's echo */
                msg_title_add(" oom");
            } else if (alloc_fail) { /* heap ran dry without an OOM reaching Java */
                snprintf(tok, sizeof tok, " af%u", alloc_fail);
                msg_title_add(tok);
            }
            if (swap_used()) {      /* how much lived in the swap file */
                snprintf(tok, sizeof tok, " sw%uk",
                         (unsigned)(swap_used() >> 10));
                msg_title_add(tok);
            }
            /* The first raise of the run, in the title as well as the note
             * row: that row is one line of a photo and it is the only record
             * of an exception the suite swallowed. " w-" means the run never
             * raised anything at all before the line above. */
            snprintf(tok, sizeof tok, " w%s",
                     was.exc[0] ? exc_short_name(was.exc) : "-");
            msg_title_add(tok);
        }
        if (was.exc[0]) {           /* what failed before the line above */
            snprintf(msg_note, sizeof msg_note, "was %s %s",
                     exc_short_name(was.exc), was.where);
        }
        next = SCR_MSG;             /* failures must land on the message screen */
    }
    if (restore_lists() != 0) {
        set_msg("Run", "Out of memory (lists).", SCR_QUIT);
        next = SCR_MSG;             /* cannot show the lists again */
    }
    return next;
}

/*--- screens -----------------------------------------------------------*/

/* The machine's own answer to "how much RAM is here": the MPU gint detected,
 * the userspace RAM it reports, and the total malloc() hands over in 4 KB
 * pieces. The MPU id says which family the window size comes from: 1 is the
 * SH7337 and 3 the SH7355 (SH3, 8 KB window), 2 is the SH7305 (SH-4A, 32 KB
 * window — the id this unit reports), and 4 is the SH7724, which gint's
 * hardware.h documents as unused by any calculator. The second line is
 * gint's own arena, `_uram` (its name, from gint's kernel.c): on SH4 it is the
 * default arena and spans `euram`..`uram_end`, where `uram_end` deducts an 8 KB
 * stack reserve (14 KB if the machine's filesystem is Fugue) plus 0x1100 for
 * VBR. So a 32 KB window yields only ~8-14 KB here, not 26 KB. Measured
 * once, on the menu, before the shell has allocated anything. */
static void draw_ram_line(void)
{
    static unsigned total_kb, arena_kb, arena_free_kb;

    if (!total_kb) {
        kmalloc_arena_t *a = kmalloc_get_arena("_uram");
        size_t sz = 0;
        void *p;

        /* The arena is measured first: the chunked total below leaves it
         * fragmented, so probing it afterwards reports a meaningless 1k. */
        if (a) {
            arena_kb = (unsigned)(((char *)a->end - (char *)a->start) >> 10);
            p = kmalloc_max(&sz, "_uram");
            arena_free_kb = (unsigned)(sz >> 10);
            if (p)
                kfree(p);
        }
        total_kb = (unsigned)(probe_total_free(4096) >> 10);
    }
    dprint(1, 34, C_BLACK, "mpu%u u%u s%uk", (unsigned)gint[HWMPU],
           (unsigned)(gint[HWURAM] & ~HW_LOADED), total_kb);
    /* o<used>/<capacity>: the on-chip metadata pool in KB (class metadata
     * lives here, not in the OS heap). x<n>: corrupted canary words beside
     * each pool, which must stay 0 — the OS shares this chip. */
    dprint(1, 44, C_BLACK, "g%u f%u o%u/%u x%u", arena_kb, arena_free_kb,
           (unsigned)(ocmem_used() >> 10), (unsigned)(ocmem_capacity() >> 10),
           ocmem_check());
}

static int menu_screen(void)
{
    int sel = 0;

    for (;;) {
        key_event_t ev;
        dclear(C_WHITE);
        draw_title("fxj2me");
        draw_row(ROW_Y0, "Play", sel == 0);
        draw_row(ROW_Y0 + ROW_PITCH, "Settings", sel == 1);
        draw_ram_line();
        draw_footer("[EXE] open");
        dupdate();

        ev = getkey();
        if (ev.key == KEY_UP || ev.key == KEY_DOWN)
            sel = 1 - sel;
        else if (ev.key == KEY_EXE)
            return sel == 0 ? SCR_PLAY : SCR_SETTINGS;
        else if (ev.key == KEY_EXIT)
            return SCR_QUIT;
    }
}

static void load_suites(void)
{
    ams_list_init(&slist, suites, MAX_ITEMS);
    ams_list_suites(cfg.suites_dir, &slist);
}

/* A phone installs a jar together with the descriptor beside it. */
static int find_jad(char *dst, long cap, const char *jar_path)
{
    static const char *const exts[2] = { ".jad", ".JAD" };
    long n = (long)strlen(jar_path);
    int i;

    if (n < 5 || n - 4 >= cap)
        return 0;
    memcpy(dst, jar_path, (size_t)(n - 4));
    for (i = 0; i < 2; i++) {
        snprintf(dst + n - 4, (size_t)(cap - (n - 4)), "%s", exts[i]);
        if (vfs_stat(dst, NULL, NULL) == 0)
            return 1;
    }
    return 0;
}

static int play_screen(void)
{
    int sel = 0, top = 0;

    load_suites();
    for (;;) {
        int total = slist.count + 1;    /* row 0: install new */
        int i;
        key_event_t ev;

        adj_top(sel, &top, total);
        dclear(C_WHITE);
        draw_title("Applications");
        for (i = 0; i < ROWS && top + i < total; i++) {
            int idx = top + i;
            char buf[24];
            if (idx == 0) {
                snprintf(buf, sizeof buf, "Install MIDlet suite...");
            } else {
                ams_suite *s = &suites[idx - 1];
                snprintf(buf, sizeof buf, "%.17s %.4s", s->name, s->version);
            }
            draw_row(ROW_Y0 + i * ROW_PITCH, buf, idx == sel);
        }
        draw_footer("[EXE] open [F1] install");
        dupdate();

        ev = getkey();
        if (ev.key == KEY_UP)
            sel = (sel + total - 1) % total;
        else if (ev.key == KEY_DOWN)
            sel = (sel + 1) % total;
        else if (ev.key == KEY_F1)
            return SCR_SCAN;
        else if (ev.key == KEY_EXE) {
            if (sel == 0)
                return SCR_SCAN;
            sel_suite = sel - 1;
            return SCR_SUITE;
        } else if (ev.key == KEY_EXIT)
            return SCR_MENU;
    }
}

/* One suite: its MIDlets (launch) plus uninstall of the whole suite. */
static int suite_screen(void)
{
    int sel = 0, top = 0;
    midlet_info info;
    ams_suite *s;

    if (sel_suite < 0 || sel_suite >= slist.count)
        return SCR_PLAY;
    s = &suites[sel_suite];
    if (ams_load_suite(cfg.suites_dir, s->id, &info) != FX_OK) {
        set_msg("Suite", "Suite record is damaged.", SCR_PLAY);
        return SCR_MSG;
    }

    for (;;) {
        int total = s->nmidlets + 1;    /* + uninstall */
        int i;
        key_event_t ev;

        adj_top(sel, &top, total);
        dclear(C_WHITE);
        draw_title(s->name);
        dprint(1, 11, C_BLACK, "%.10s %.6s %luk", s->vendor, s->version,
               (unsigned long)((s->jar_size + 1023) / 1024));
        for (i = 0; i < ROWS && top + i < total; i++) {
            int idx = top + i;
            int y = ROW_Y0 + 20 + i * ROW_PITCH;
            if (idx < s->nmidlets) {
                char buf[24];
                if (idx < info.nmidlets)
                    snprintf(buf, sizeof buf, "%s", info.midlets[idx].name);
                else
                    snprintf(buf, sizeof buf, "MIDlet %d", idx + 1);
                draw_row(y, buf, idx == sel);
            } else {
                draw_row(y, "Uninstall", idx == sel);
            }
        }
        draw_footer("[EXE] run [EXIT] back");
        dupdate();

        ev = getkey();
        if (ev.key == KEY_UP)
            sel = (sel + total - 1) % total;
        else if (ev.key == KEY_DOWN)
            sel = (sel + 1) % total;
        else if (ev.key == KEY_EXE) {
            if (sel < s->nmidlets) {
                char jar[96];
                /* midlet_select only touches name/icon/cls; midlets[] stays
                 * intact for the next redraw. */
                if (ams_load_midlet(cfg.suites_dir, s->id, sel, &info) != FX_OK) {
                    set_msg("Run", "Suite record is damaged.", SCR_PLAY);
                    return SCR_MSG;
                }
                if (ams_class_dir(jar, sizeof jar, cfg.suites_dir, s->id) != 0) {
                    set_msg("Run", "Suite path too long.", SCR_PLAY);
                    return SCR_MSG;
                }
                return run_screen(jar, &info, info.name);
            }
            ams_uninstall(cfg.suites_dir, s->id);
            return SCR_PLAY;            /* reloads the suite list */
        } else if (ev.key == KEY_EXIT) {
            return SCR_PLAY;
        }
    }
}

typedef struct {
    int ticks;
    int cancel;
} scan_ud;

static int scan_cb(const char *path, int found, void *ud)
{
    scan_ud *s = ud;
    key_event_t ev;

    (void)path;
    s->ticks++;
    if ((s->ticks & 7) == 0) {
        dclear(C_WHITE);
        draw_title("Scanning");
        dprint(1, 14, C_BLACK, "%s", cfg.scan_dir);
        dprint(1, 26, C_BLACK, "%d found", found);
        draw_footer("[EXIT] stop");
        dupdate();
    }

    ev = pollevent();
    if (ev.type == KEYEV_DOWN && ev.key == KEY_EXIT) {
        s->cancel = 1;
        return 1;
    }
    return 0;
}

static int scan_screen(void)
{
    int sel = 0, top = 0;

    for (;;) {
        scan_ud ud;
        int done = 0;

        jar_list_init(&list, items, MAX_ITEMS);
        ud.ticks = 0;
        ud.cancel = 0;

        dclear(C_WHITE);
        draw_title("Scanning");
        dprint(1, 14, C_BLACK, "%s", cfg.scan_dir);
        dupdate();

        scan_jars(cfg.scan_dir, &list, scan_cb, &ud);

        while (!done) {
            int i;
            key_event_t ev;

            adj_top(sel, &top, list.count);
            dclear(C_WHITE);
            if (list.count == 0)
                draw_title("No jars found");
            else if (list.truncated)
                draw_title("Found jars (max)");
            else
                draw_title("Found jars");
            for (i = 0; i < ROWS && top + i < list.count; i++) {
                jar_entry *e = &items[top + i];
                char buf[24];
                snprintf(buf, sizeof buf, "%.13s %luK", e->name,
                         (unsigned long)((e->size + 1023) / 1024));
                draw_row(ROW_Y0 + i * ROW_PITCH, buf, top + i == sel);
            }
            draw_footer("[EXE] install [F1] rescan");
            dupdate();

            ev = getkey();
            if (ev.key == KEY_UP && list.count > 0)
                sel = (sel + list.count - 1) % list.count;
            else if (ev.key == KEY_DOWN && list.count > 0)
                sel = (sel + 1) % list.count;
            else if (ev.key == KEY_F1)
                done = 1;               /* rescan */
            else if (ev.key == KEY_EXE && list.count > 0) {
                char src[96], jad[96], err[AMS_ERR_MAX];
                const char *jp = NULL;
                int ok;

                dclear(C_WHITE);
                draw_title("Installing");
                dprint(1, 14, C_BLACK, "%.20s", items[sel].name);
                dprint(1, 26, C_BLACK, "validating suite");
                dupdate();

                /* The path must outlive the lists: unpacking gets their RAM
                 * (~11k, the size of the class-load headroom). */
                snprintf(src, sizeof src, "%s", items[sel].path);
                if (find_jad(jad, (long)sizeof jad, src))
                    jp = jad;
                drop_lists();
                ok = ams_install(src, jp, cfg.suites_dir, NULL, err,
                                 sizeof err);
                if (restore_lists() != 0) {
                    set_msg("Install", ok == FX_OK ? "Suite installed."
                                                   : "Install failed.",
                            SCR_MENU);
                    return SCR_MSG;
                }
                if (ok == FX_OK)
                    set_msg("Install", "Suite installed.", SCR_PLAY);
                else
                    set_msg("Install", err[0] ? err : "Install failed.",
                            SCR_SCAN);
                return SCR_MSG;
            } else if (ev.key == KEY_EXIT)
                return SCR_PLAY;
        }
    }
}

static int settings_screen(void)
{
    int sel = 0;

    for (;;) {
        key_event_t ev;
        dclear(C_WHITE);
        draw_title("Settings");
        draw_row(ROW_Y0, "Suites folder", sel == 0);
        draw_row(ROW_Y0 + ROW_PITCH, "Scan folder", sel == 1);
        draw_row(ROW_Y0 + 2 * ROW_PITCH, "VM self-test", sel == 2);
        if (sel == 0) {
            char buf[22];
            snprintf(buf, sizeof buf, "%s", cfg.suites_dir);
            dprint(1, 44, C_BLACK, "%s", buf);
        } else if (sel == 1) {
            char buf[22];
            snprintf(buf, sizeof buf, "%s", cfg.scan_dir);
            dprint(1, 44, C_BLACK, "%s", buf);
        }
        draw_footer("[EXE] change [EXIT] back");
        dupdate();

        ev = getkey();
        if (ev.key == KEY_UP)
            sel = (sel + 2) % 3;
        else if (ev.key == KEY_DOWN)
            sel = (sel + 1) % 3;
        else if (ev.key == KEY_EXE) {
            if (sel == 2) {
                selftest_run();
                continue;
            }
            pick_target = sel;
            snprintf(pick_cur, sizeof pick_cur, "%s",
                     sel == 0 ? cfg.suites_dir : cfg.scan_dir);
            return SCR_PICKER;
        } else if (ev.key == KEY_EXIT)
            return SCR_MENU;
    }
}

static void pick_load(void)
{
    vfs_dir *d;
    vfs_dirent e;

    pick_ndirs = 0;
    d = vfs_opendir(pick_cur);
    if (!d)
        return;
    while (pick_ndirs < PICK_MAX && vfs_readdir(d, &e) == 1) {
        if (e.name[0] == '.' &&
            (e.name[1] == 0 || (e.name[1] == '.' && e.name[2] == 0)))
            continue;
        if (!e.is_dir)
            continue;
        snprintf(pick_names[pick_ndirs], sizeof pick_names[0], "%s", e.name);
        pick_ndirs++;
    }
    vfs_closedir(d);
}

static int picker_screen(void)
{
    int sel = 0, top = 0;

    pick_load();
    for (;;) {
        int has_parent = strcmp(pick_cur, "/") != 0;
        int total = pick_ndirs + (has_parent ? 1 : 0);
        int i;
        char pbuf[22];
        key_event_t ev;

        adj_top(sel, &top, total);
        dclear(C_WHITE);
        draw_title(pick_target == 0 ? "Suites folder" : "Scan folder");
        for (i = 0; i < ROWS && top + i < total; i++) {
            int idx = top + i;
            if (has_parent && idx == 0)
                draw_row(ROW_Y0, "[..]", idx == sel);
            else {
                const char *nm =
                    pick_names[idx - (has_parent ? 1 : 0)];
                char buf[24];
                snprintf(buf, sizeof buf, "%s", nm);
                draw_row(ROW_Y0 + i * ROW_PITCH, buf, idx == sel);
            }
        }
        snprintf(pbuf, sizeof pbuf, "%s", pick_cur);
        dprint(1, 44, C_BLACK, "%s", pbuf);
        draw_footer("[F1] use here [EXE] open");
        dupdate();

        ev = getkey();
        if (ev.key == KEY_UP && total > 0)
            sel = (sel + total - 1) % total;
        else if (ev.key == KEY_DOWN && total > 0)
            sel = (sel + 1) % total;
        else if (ev.key == KEY_EXE && total > 0) {
            char next[CFG_MAX_PATH];
            if (has_parent && sel == 0) {
                path_parent(next, sizeof next, pick_cur);
                memcpy(pick_cur, next, sizeof pick_cur);
            } else {
                const char *nm = pick_names[sel - (has_parent ? 1 : 0)];
                if (path_join(next, sizeof next, pick_cur, nm) != 0)
                    continue;
                memcpy(pick_cur, next, sizeof pick_cur);
            }
            pick_load();
            sel = 0;
            top = 0;
        } else if (ev.key == KEY_F1) {
            char *dst = pick_target == 0 ? cfg.suites_dir : cfg.scan_dir;
            snprintf(dst, CFG_MAX_PATH, "%s", pick_cur);
            if (cfg_save(&cfg) == 0)
                set_msg("Settings", "Saved.", SCR_SETTINGS);
            else
                set_msg("Settings", "Could not save config.", SCR_SETTINGS);
            return SCR_MSG;
        } else if (ev.key == KEY_EXIT)
            return SCR_SETTINGS;
    }
}

static int msg_screen(void)
{
    for (;;) {
        dclear(C_WHITE);
        draw_title(msg_title);
        draw_wrapped(msg_text, 14, msg_note[0] ? 44 : 54);
        if (msg_note[0])
            draw_wrapped(msg_note, 44, 54);
        {
            char foot[24];
            snprintf(foot, sizeof foot, "[EXIT] back %s", FAULT_TAG);
            draw_footer(foot);
        }
        dupdate();
        if (getkey().key == KEY_EXIT)
            return msg_back;
    }
}

/*--- entry -------------------------------------------------------------*/

int main(void)
{
    int screen = SCR_MENU;

    cfg_load(&cfg);

    /* The swap file outlives a single run but not the session: anything left
     * here is from a crash, so swap_begin() removes it first. */
    swap_begin(SWAP_PATH);

    items = malloc(MAX_ITEMS * sizeof *items);
    suites = malloc(MAX_ITEMS * sizeof *suites);
    if (!items || !suites) {
        dclear(C_WHITE);
        draw_title("fxj2me");
        dprint(1, 14, C_BLACK, "out of memory");
        draw_footer("[EXIT] quit");
        dupdate();
        while (getkey().key != KEY_EXIT)
            ;
        swap_end();
        return 1;
    }

    for (;;) {
        switch (screen) {
        case SCR_MENU:     screen = menu_screen(); break;
        case SCR_PLAY:     screen = play_screen(); break;
        case SCR_SUITE:    screen = suite_screen(); break;
        case SCR_SCAN:     screen = scan_screen(); break;
        case SCR_SETTINGS: screen = settings_screen(); break;
        case SCR_PICKER:   screen = picker_screen(); break;
        case SCR_MSG:      screen = msg_screen(); break;
        default:
            swap_end();
            free(items);
            free(suites);
            return 0;
        }
    }
}
