# fxj2me — a J2ME emulator for the Casio fx-9750GIII

Goal: run real J2ME (MIDP) games — the `.jad`/`.jar` kind that ran on 2000s phones —
on a Casio fx-9750GIII graphing calculator, as a native `.g1a` add-in built with
fxSDK/gint.

Engine decision (settled): **a true interpreter VM** running on the calculator
itself — class loading from jar at runtime, bytecode interpreter, GC. No offline
bytecode→native translator *yet*; if 58 MHz proves too slow, a translator backend
can be bolted on later (the class/runtime data model below is chosen so this stays
possible: see "Possible future work").

## Hardware reality (fx-9750GIII)

| Resource | Value | Source |
|---|---|---|
| CPU | Renesas SH7305 (SH-4AL-DSP, SH4-A family), ~58 MHz, no FPU | community measurements |
| On-board RAM | **512 KB** (all fx-9860G since the 2009 GII models) | C.Basic devs (sentaro21/CalcLoverHK), gint community |
| Add-in RAM (stock OS) | **32 KB** user-RAM window on SH4 (8 KB on SH3) | `fx9860g.ld` comment in the fxSDK sysroot |
| "User memory" | ~62 KB | *not* our budget — it is the OS "main memory" filesystem for BASIC |
| Storage | ~3 MB flash, USB mass-storage | Casio spec |
| Display | 128×64, 1-bit mono, 2.63" | Casio spec |
| Sound | none | — |
| Network | none (USB is host-file-transfer only) | — |

Key insight (corrected after on-hardware measurement): **the hardware's 512 KB is
not ours.** The stock OS maps a small user-RAM window to each add-in — 32 KB on
SH4 machines (the GII/GIII generation, incl. fx-9750GIII), 8 KB on SH3 — and
that window is the *entire* add-in budget: gint's linker script (`fx9860g.ld`)
exposes ~5 KB of it statically and gint hands 9 KB more to `malloc()` as its
`_uram` arena, keeping 18.7 KB of the window for its VBR table and stack. The
linker comment's "unused memory is available through malloc()" is exactly that
9 KB, not the whole remainder. Early research suggested add-ins could malloc
"most of RAM"; that is not true under the stock OS, and there is no alternative
firmware for the fx-9750GIII/fx-9860GIII to lift the window (community search,
2026-10). Anything beyond the window lives within the malloc heap — which
measurement (fx-9750GIII, stock OS, 2026-10) shows is ~45 KB in practice: the
OS heap tops the window up.

### Memory budget (stock OS, measured model)

```
g1a code + rodata             up to 500 KB   (mapped in flash at 0x00300000 — NOT RAM)
--- the 32 KB user-RAM window, every byte of it (measured) ---
static .data/.bss            5,024 B     (bss end `_euram` = 0x081013a0; 592 data +
                                        4,304 bss plus alignment)
gint stack reserve          14,336 B     (0x3800 because HWFS is Fugue; 0x2000 else)
VBR table                    4,352 B     (0x1100 on SH4, 0x600 on SH3)
gint `_uram` arena           9,056 B     (euram..uram_end; the menu reads it as
                                        "g8", i.e. 8.84 KB; default arena on SH4)
                            ---------
                            32,768 B    exactly. No byte of the window is lost, and
                                        gint keeps 18.7 KB of it for itself.
--- above the window ---
OS heap (largest block)     ~44-47 KB    (probe_best; one block, coalesced)
                            ---------
allocatable total            ~54 KB      (9.0 + 45; and measured *full*: at the
                                        attempt-4 fault the heap held 29 KB with
                                        25 KB free, a 2 KB malloc was denied, and
                                        nothing was free anywhere else)
  ├─ VM + thread structs     5.6 KB     (vm 1.9 KB, jthread 3.7 KB; allocated
                                        before the Java heap is measured)
  ├─ class metadata        ~25.6 KB     (Asphalt's four classes, measured on a
                                        32 KB pool: 25,648 B in use; 18.1 KB
                                        of it fits the 20 KB on-chip pool)
  └─ Java heap (objects)    the rest    (Asphalt's level 1 needs ~72 KB — see
                                        the verdict below)
flash storage                 ~3 MB     (jars, RMS record stores, config)
```

CLDC's spec floor (128 KB volatile) is **not** met on the stock OS, so every
kilobyte below is the result of a measurement, not an estimate.

Measured (host harness, KoalaMines' 25 touched classes: 21 from the boot
library, 4 from the app):

```
                     as parsed     packed    + ROM image   + shared   + cp
                                                              text      compact
class file bytes       54.4 KB     — (dropped)
bytecode (Code)            —        12.4 KB     5.8 KB       5.8 KB     5.8 KB
constant pool          57.3 KB      19.1 KB     5.3 KB       5.3 KB     4.9 KB
pool strings           18.7 KB      18.7 KB     5.0 KB       2.0 KB     2.0 KB
method/field tables    33.8 KB      33.8 KB     2.4 KB       2.4 KB     2.4 KB
class headers, masks       —           —        4.2 KB       4.2 KB     4.2 KB
pool-string tables         —           —          —            —        1.3 KB
-------------------------------------------------------------------------------
class memory total    179.1 KB     109.3 KB    24.3 KB      20.2 KB    19.7 KB
whole launch (live)   257.5 KB     187.6 KB   108.3 KB     103.4 KB   103.0 KB
```

Five things got it there. The class file is not kept — after parsing a class
is a compact constant pool (8-byte entries holding indices, not pointers), one
block of pool strings, and one block holding every method's Code bytes and
exception table. The **boot class library is prelinked at build time** into a
const flash image (`tools/gen_bootimg.c` → `bootimg.c`, tables in
`romclass.h`): the VM reads its pool, strings, methods and bytecode in place
from flash, so loading a boot class costs a 108-byte header plus its statics.
The image also carries a **hash table over every boot string**, and the parser
points a MIDlet's pool at those flash copies instead of malloc'ing its own —
61% of KoalaMines' pool text is text the boot library already holds. The pool
itself is **compacted** after parsing: javac emits an entry for every symbol a
class mentions, but only 263 of KoalaMines' 666 entries are reachable from
bytecode and exception tables (plus the operands of the entries they name), so
the rest are dropped in place. And the shell frees its scan/suite lists for
the duration of a launch.

The rewrite walks each method with the same instruction lengths the
interpreter uses; `tableswitch` and `lookupswitch` are the only variable-length
forms whose length depends on their own offset, and getting that wrong shifted
every later operand in the method by a byte — which surfaced as a wrong method
call and, once, an NPE with no message. `class_insn_len()` is unit-tested
(`test_vm`) for exactly the offset-dependent arithmetic.

On the 32-bit target (measured: `jclass` 108, `jmethod` 36, `jfield` 20,
`cp_entry` 8, `jblk` 16) the same launch needs ~19 KB of class memory instead
of ~70 KB: ~2.4 KB of boot headers/statics and ~17 KB of app metadata (pool
4.9, code 5.8, strings 2.0, tables 2.4, headers and pool-string tables 1.7).
The image itself is 94 KB of `.rodata` — flash, like the rest of the add-in —
and it replaces the 73 KB boot jar that used to be opened and parsed.

Objects got cheaper too, because a MIDlet allocates ~300 of them and the
per-object overhead was a quarter of its heap: the block header is 16 bytes
instead of 24 (GC colour in the flag word, array element size in the flags),
payloads are 4-byte aligned instead of 8 (every JVM value is a 32-bit slot),
a free block only stores one jref, and the GC mark stack is 128 refs instead
of 256. That is 12.7 KB of objects where the same run used 20 KB, and the
probe now reserves ~20 KB for class loading instead of 8 KB: ~14 KB of objects
plus ~20 KB of classes is what the ~34 KB arena holds.

**Verified on hardware** (fx-9750GIII, stock OS, no BOS): KoalaMines installs
and plays — 4 app classes, 19.7 KB of class metadata, ~300 live objects. That
is the reference launch for future work; anything that makes it need more RAM
is a regression.

Class loading reports the true cause (`out of memory loading class: X` —
including allocation failures inside parsing — / `unreadable class entry` /
`missing class: X`), so each wall is measurable on the machine itself. A body
that cannot be fetched says which one and how big it is
(`method code c.d()V 12783 at c.paint(...)+48`): the raise site alone names the
caller, and "method code" alone did not distinguish exhaustion from a hole
that is one body short.

## Why this is hard

- 58 MHz, interpreted only, no FPU (soft-float on target). Simple 2D `Canvas`
  games are the realistic target; Mascot Capsule 3D and media are out.
- Display mismatch: MIDlets assume 128×128..240×320 color. We render their
  framebuffer 1-bit with luminance thresholding + ordered dither and scale/crop to
  128×64.
- No sound (`javax.microedition.media` stubs return success and play nothing).
- No networking (`javax.microedition.io.Connector` returns IOException).
- One small malloc arena on the stock OS: the Java heap, every class's
  metadata, the bodies of the methods it is running and the interpreter
  stacks all come out of the single block the launcher probes at boot, so a
  byte spent on one is a byte the others cannot have (BOS unlocks ~400 KB).
- Jar size is not the ceiling — class size is. Install no longer cares: every
  entry is streamed through a 33 KB inflate window, so Asphalt Urban GT's
  48,461-byte `c.class` unpacks in 33,280 B instead of 66,831 B. Loading a class
  streams its file too: `class_parse_stream()` copies out the pool, names and
  tables and leaves the bytecode in the installed file, fetched per method.
  For `c.class` that is 19.8 KB of metadata (903 pool entries, 168 fields,
  50 methods) plus the code of the methods on the stack. KoalaMines (4 classes,
  19.7 KB metadata in total) runs today.
- A method body is not resident whole either. A body over 512 bytes is read
  through a 512-byte window (`class_code_seek()`), paged in as the frame
  runs, so the 12,783-byte `d()V` that Asphalt repaints every frame costs
  0.5 KB instead of 12.8 KB. Frames hold body *offsets*, not pointers, because the
  window moves under a running method (and under recursion, where several
  frames share one window); the window always ends with the body when the
  frame is near its end, so the last instruction cannot straddle it, and the
  dispatcher keeps 8 bytes of lookahead for the longest instruction. Paging
  costs one compare per bytecode dispatch on every method, paged or not; a
  resident body is always covered, so the compare is never taken.

Heap split (measured on Asphalt): the suite's own classes cost ~34 KB of the
arena (18.7 KB for `c`, 12.8 KB for a running `d()V`) against ~36 KB of live
objects. The old probe gave the heap two thirds of the largest block and left
~35 KB for classes, so loading a body failed while 17 KB of the heap was
unused; the split is now even. A body is read from storage, so bodies no frame
is running are released on a failed load and the load is retried once.

Body windows (measured on Asphalt, device model, 93,184-byte arena, even
split): with whole bodies the run died at frame 22 asking for an 806-byte body
while 1,544 bytes were free in runs of 568 — the arena had no run left that
`d()V` would fit in on the next frame either (largest hole 11,872 against a
12,783-byte body). With 2 KB windows the same arena reaches frame 32 and ~1.1M
ticks, and what it runs out of is not class memory: the class side still holds
11,064 bytes free (largest run 10,288) when a 128×128 8-bit sprite sheet needs
16,512 bytes of scanline scratch to decode. That scratch is the next wall:
`png_decode()` inflates a whole image before dithering it to 1 bit, because
the inflater cannot reference output it has dropped. The IDAT payload itself
is no longer copied — a one-chunk stream (every PNG either editor writes) is
inflated straight out of the MIDlet's byte[] — which is ~2.8 KB back on this
suite's sprite sheet. A windowed decode was measured and rejected: that
sprite sheet's stream back-references 13,845 bytes, so a ring saves ~2 KB
while its retry path fragments the arena by 2.4 KB more than it saves.

That scratch now has a second home. On the device, Asphalt's font atlas (a
100×27 8-bit palette PNG, 585 bytes, one IDAT) died in `png_decode()` with
`+2k` of core arena free and needs 2,727 bytes contiguous for its inflate
output — the suite catches the `IllegalArgumentException`, so nothing is left
of it but a null glyph table and a later `NullPointerException` at
`c.a([BIII)V+6`. The Java heap held 9 KB free at that moment: the decode is
the one caller that can wait for the bytes anyway, so a `malloc()` that comes
back empty falls back to a rooted `byte[]` from the VM heap and inflates into
its body. A decode that fits the arena is untouched — it never touches the
VM heap, which is what keeps KoalaMines' own images exactly where they were —
and the fallback array is unrooted and left to the collector before the
function returns, since the dithered 1-bit result is copied into the `Image`
anyway. A refusal from *both* pools is reported as `OutOfMemoryError` rather
than "unsupported PNG", because it is memory and the launcher's retry ladder
is what can answer it.

The fallback is covered on the host too, because a machine with megabytes of
`malloc` never reaches it by itself. `midp_png_force_heap` makes the arena
allocation fail, and ctest runs the whole MIDlet lifecycle twice — `midp` and
`midpheap` — asserting the same pixels both times. The fixture's
`/sprite.png` (8x8 gray, one IDAT) decodes identically through either pool, so
a change that breaks the fallback fails the suite instead of waiting for a
half-glyph fault screen on the calculator.

GC roots for multi-step allocations (measured on Asphalt, 94 KB): the level
loader builds `new short[6][665]` and the last row only fits after a
collection. Until `multianewarray` returns the array is not reachable from
Java, so the collector freed it while it was still being filled and the frame
read a length of 0 (`ArrayIndexOutOfBoundsException: index 0, length 0` at the
next `aaload`). Construction paths now root their half-built arrays
(`vm.alloc_roots`), which is what `v->tmp` already did for images. This kind
of fault only appears when the heap is nearly full, so the test that covers it
sizes a 20 KB heap so the collection really happens and asserts `gc_count`
rose — without that assertion a heap or allocator change could quietly stop
testing the path.

Bounds messages now name both numbers (`index %d, length %u`): "index" alone
could not separate a MIDlet bug from an array we built too short, which is how
the collection bug above was found on the machine.

The remaining wall is the MIDlet's own working set, not the VM. The level
loader builds its maps in one go — `new short[6][665]` (8 KB), then
`new short[6][1000]` (12 KB), then a `short[5500]` in the level object's
constructor (11 KB) — and it keeps them. On the calculator (the only machine
that counts) the fault line reads `heap 16k free 6k` at the 11 KB request:
`probe_largest` split one ~32k free run in half, ~10k of the heap was live
objects, and the level wanted 11k more. The model lands on the same wall from
the other side — at 94 KB the game keeps 42 KB live and fails `c.c(I)Z+136`
(the 8 KB map), at 124 KB it fails the 12 KB map with 9.7 KB free, and at
200 KB it runs 10M ticks clean — so the failure moves with the memory
available, which is what a working set, not a VM bug, looks like.

The next run added `Run +5k`: at fault time the OS would still hand over only
5 KB outside the Java heap, so the arena behind that launch was 16 KB (heap) +
~10 KB (classes and VM structs) + 5 KB (free) ≈ 32 KB — which the next run
showed was a reading, not the machine.

The run after that one, with the launcher retrying at 68 % and 80 %, produced
the most useful fault screen yet: `out of memory loading class: c` — with
`heap 35k free 32k`. Two readings:

* The objects had not started: 32 KB of the 35 KB heap was still free. The
  class side is what ran out, because 80 % of the block left it ~8.7 KB.
* 35 KB is 80 % of **43.75 KB**, while the same probe on attempt 1 of the same
  run had split a **32 KB** block. The OS heap's free list does not coalesce
  until a block that large has been allocated and returned, so one probe
  under-reports it by ~12 KB. `probe_best` now measures, releases, and
  measures again until the answer stops growing.

That retry was itself skipped on one machine run, and the reason matters for
reading every fault screen below. The launcher retried when the *final* error
text looked like a memory failure, but a MIDlet can catch the OOM and keep
going: on the host model with a 22 KB heap the font loader's 260-byte `byte[]`
fails with 196 bytes free (`OutOfMemoryError at c.c()V+183`), the suite
swallows it, and the next text screen dies with `NullPointerException: null at
c.a([BIII)V+6` because the font table `c.a` was never built. The signature
decodes as `(byte[], int, int, int) -> void`: it walks the string's bytes,
treating 10 as a newline and 32 as a space, and takes each glyph's metrics from
the `short[][]` tables beside it. Its first three instructions are
`getstatic c.a:[La;`, `getstatic c.u:I`, `aaload`, so `+6` is the font-table
lookup `c.a[c.u]` — the two-entry table (small and large) that the loader
`c.c()` fills from the `/V` resource. `aaload` throws only when the table
itself is null, so the reading is "the loader never reached `putstatic a`",
not "bad glyph index": the first string drawn after the swallowed failure is
what dies, and the text is never the bug. On the machine
that NPE is the line that reached the screen (`heap 22k free 9k`, attempt 1),
so no rung above the even split was ever tried. The VM now records `oom_seen`
when an `OutOfMemoryError` is raised during a run, caught or not, and a failed
attempt that saw one is retried like any memory fault.

The exception class is the weaker half of that signal, because the suite can
swallow the failure and turn it into something else entirely. So the heap also
counts `alloc_fail`: every `vm_alloc()` that came back empty. Recording the
allocation, not the error, means the retry fires even when the failure surfaces
as an `IOException` or an NPE on a null table, and a run that never exhausted
its heap records zero, so a healthy suite still fails fast on its first attempt.

Where those two markers print matters as much as the markers themselves. The
fault screen holds 21 columns and gives the exception three rows and one row to
the numbers, so `heap 22k free 9k af1 sw3k` would run five columns past the
edge — and `draw_wrapped` drops the overflow silently, which is exactly how a
flag that was present goes unseen. Everything numeric is in the title now,
`t2 +28k h29kf4k af1 sw3k`: the rung, the RAM the OS would still hand over
outside the Java heap, the heap and its free space, then the flags. A fault
screen reading attempt 1 with a bare title therefore means the run never failed
an allocation and never raised the error; whether the add-in on the card is
even the build that can show a flag is read off the footer, which carries its
build tag (`b3`, bumped whenever this screen changes).

The row the numbers gave up now answers the question the first `b2` run asked.
That screen read `t1 +2k h22kf9k` with no flag at all and still ended in
`NullPointerException at c.a([BIII)V+6` — the font table never built, with no
allocation refused and no `OutOfMemoryError` raised, so the loader had either
failed for a reason that is not memory or never run. The screen could not say
which, because a suite that swallows the first failure leaves only the second
one visible. So the heap keeps the run's first raise (`first_exc`,
`first_where`, recorded before the exception class is loaded so a class-load
failure cannot clobber it) and the note row prints it — `was OOM c.c+183`. The
descriptor is dropped from that location and the common exception names are
abbreviated, because 21 columns cannot hold `c.a([BIII)V+6` and its name at
once.

That build (`b3`) reached the unit and answered neither question: the screen
read `t1 +2k h22kf9k` — no `oom`, no `af`, and 9 KB of Java heap still free —
against `NullPointerException at c.a([BIII)V+6`. A heap with 9 KB free does
not refuse a 260-byte array, so `alloc_fail` is not lying: the font loader did
not fail at `c.c()+183` on this unit. It either failed somewhere that throws no
memory error at all, or it never ran far enough to be counted. The one thing
that can block the loader before any allocation is its first instruction,
`ldc_w "/V"` + `a(String,int)Z`, the suite's own resource opener: a refused
open leaves `l` (the entry-offset table) null, the NPE that follows is inside
the suite's code, and the suite swallows it exactly as it swallows the OOM.

The first raise of the run is in the title too, as ` w` + its short name
(`wIAE`, `wNPE`, `wOOM`), and ` w-` means the run raised nothing before the
line above. The note row shows the same raise with its method, but a reading
of that screen is a transcription of one line of a photo, and this question
(was the swallowed raise an `IllegalArgumentException`, an
`OutOfMemoryError`, or no raise at all) has twice come back unanswered.

So the title now carries the asset trace as well, read from the native stream
table rather than guessed: `t1 +2k h22kf9k V7/7` is the last resource opened —
first letter of its name and KB consumed of KB held — `V!2` means two opens
were refused and the first was named `V`, and `-` means the run opened no
resource at all. The trace is cleared per attempt and survives `vm_free()`,
because the shell reads it after the VM is gone. It answers the split the
counters cannot: `V7/7` says the bytes were there and the failure is later in
the suite's own parse, `V!` says the flash side refused the name, and `V0/7`
says the stream opened and the read stalled.

So the arena is 44 KB at launch, not 32 KB, and the VM structs (~5.6 KB, 1.9 KB
`vm` + 3.7 KB `jthread`) sit outside that block because they are allocated
before it is measured.

How big is the game's own working set? The host model answers with the one
number that does not depend on its 64-bit class structs: force the Java heap
and let it run to its first uncaught exception, then collect and read what is
still live.

```
heap    outcome                                    heap free after GC
16 KB   OOM a.<init>()V+13 (short[5500])           —
21 KB   OOM a.a(InputStream)V+289                  —
27 KB   ran to gen 20, Throwable c.f(I)V+136        44 B
48 KB   OOM c.c(I)Z+136 (short[6][665], 8,116 B)  6,748 B
```

On the device the class side measures the same way — two reserves, both short:
with ~8.7 KB of headroom (80 % share) loading class `c` failed, and with
12 KB (`probe_reserve`) it failed again, both times with the heap untouched
(`heap 35k free 32k`, then `heap 32k free 29k`). `c`'s own metadata is
**~18 KB**, and 18 KB of reserve is what finally loaded it.

At 48 KB the collector finishes with 6,748 bytes free and no run big enough
for the 8,116-byte map — and with 94 KB of arena the peak live set measures
42 KB. So the level loader really does hold both maps (8 KB + 12 KB) and the
11 KB level array at the same time: **~41 KB of live objects**, before the
class metadata and the VM structs the same arena must also hold. A bigger
heap moves the failure around (`c.c(I)Z+525`, `c.g()V+22`, `c.f(I)V+136`) but
never past it: those are the game's caches growing into whatever it is given,
and every one of them is reachable, so no collector may drop it.

That is the decisive difference from the earlier hopes. Fragmentation is real
and measurable (the 48 KB run had 6.7 KB free in 100+ blocks, largest 7.3 KB)
and a segmented heap or a compacting collector would fix *that* — but here
the shortfall is in live data, which no allocator can invent.

Attempt 3 could not get `c` loaded at all. Attempt 4 reserved 18 KB and did —
the class-metadata wall fell — and the run then reached the level loader and
died fetching a method body: `method code c.d()V 12783 at heap 26k free 22k`.
Read that screen twice. The body was paged, not copied: `class_load_code`
wanted `CLASS_CODE_WIN` = 2,048 bytes. And 22 KB of the 26 KB Java heap was
still free. So the C arena had no 2 KB hole left while the *objects* had not
started. The class side is what eats the arena, and the size of it was finally
measured rather than guessed:

```
class   file     cp entries   methods   statics   strings   metadata (32-bit)
c.class 48,461       904         50       168      2,339 B   ~18 KB
a.class  7,051       186         10        26+26 fields       ~4.6 KB
b.class 17,945       378         10        16+37 fields       ~5.3 KB
M.class    805        57          5         3                 ~1.7 KB
                                                        sum   ~30 KB
```

The constant pool is the single biggest item (904 entries × 8 bytes = 7.2 KB
for `c` alone), then the 168-static-field table at 20 bytes a field, then the
50 method records, then the pool strings. Not the bytecode — that is in flash.

The b5 build rebuilt that wall one rung higher, and the screen is what chose the
window size: `t5 +0k h28kf24k - oom`, message `OutOfMemoryError: method code
c.d()V 12783 at c.paint+48`, previous attempt `was OOM c.paint+48`. Read as
numbers: a 28 KB heap with 24 KB still free, a 1 KB probe outside the heap
finding nothing at all, and the body denied anyway. Nothing in that says the
machine is out of memory — it says a 2,048-byte window cannot be placed in what
is left of the C arena beside the metadata spill and the VM structs, while the
pool it was denied has 24 KB idle. The window is 1,288 bytes again, the size
the host rows above loaded at, so every resident body costs 760 bytes less and
`d()V` fits. That is a fit, not a fix — the host run of this 54 KB configuration
still empties the heap in the level decoder at 814,049 ticks (22 frames) — but
it is the first configuration in which this unit can be expected to *paint*
Asphalt before it dies.

b6 repeated that screen with the 1,288-byte window: same message, same numbers
(`t5 +0k h28kf24k`). That is what the b5 probe had already said would happen —
a 1 KB probe that finds nothing means every hole outside the Java heap is
under 1,024 bytes, so a 1,288-byte request could not be placed either. The
window is 512 B now, the first size below what the arena was measured to hold,
and the free-space probe counts 512-byte chunks so the next screen separates
"a window-sized hole exists" from "nothing at any size": `+0k` again means no
512-byte hole is left and a window must stop being a `malloc` of the arena.

Note what the window size does to the arena total, not just to one method: the
13,325 B of live code at the 47 KB/28 KB rung (see the swap section below) is
the sum of `min(code_len, window)` over the frames on the stack, so every
body over the window shrinks with it.

The budget, all measured. The machine itself says which budget applies: gint
reports `mpu2` (`HWMPU_SH7305`, the SH-4A id used across the fx-9750GII and its
fx-9860G/CG derivatives) and `u32768`, a full 32 KB userspace window. Two
arenas sit on top of it. gint's own `_uram` is the default one on SH4, spanning
`euram`..`uram_end`, and `uram_end` deducts a 14 KB stack reserve (Fugue
filesystem; 8 KB otherwise) plus `0x1100` for VBR — so the arena is **9,056 B,
not the whole 32 KB window**, and the menu's `g8` matches that. The other is
the OS heap, whose largest block measures 44-47 KB. Total **~54 KB**.

That total is not an inference from chunked probing. At attempt 4 a **2 KB**
malloc was denied (`OutOfMemoryError: method code c.d()V 12783`) while the
Java heap still held 25 KB free (`heap 29k free 25k`) and `Run t4 +0k`
reported nothing free anywhere else. A 2 KB request failing while 25 KB sits
free inside the heap proves every arena was already full: there is no hidden
RAM behind the window.

```
level-1 maps + base objects   33 KB   (31.2 KB of arrays: 8,076 + 11,016 + 12,096)
four app classes              30 KB   (measured above; all four are live)
VM structs                   5.6 KB   (`vm` 1.9 + `jthread` 3.7, before the heap)
code window                  0.5 KB   (512 B, under the arena hole b5 measured)
                        ----------
                             ~70 KB   against a ~54 KB arena
```

That gap is not closable by any allocation strategy, and the proof is arithmetic
rather than empirical. Level 1 asks for 31,188 B of Java arrays in one call
chain (`[[S 6x665` = 8,076 B, `short[5500]` = 11,016 B, `[[S 6x1000` = 12,096 B
including array headers — all exact, from the bytecode). Add the class metadata
that must be resident at the same moment (30 KB measured), the interpreter
state (5.6 KB) and the code window (512 B):

```
31.2 + 30 + 5.6 + 0.5 = 67.3 KB   as built
31.2 + 19 + 5.6 + 0.5 = 56.3 KB   after the full metadata diet
                                  (4-byte pool entries, packed
                                  method/field tables, pruned strings)
budget                = 54 KB
```

Even with a perfect diet and a perfect split — no fragmentation, no GC
headroom, nothing else live — the level-load moment needs 58 KB against 54.
The heap alone can never exceed 54 − 19 = 35 KB, and the arrays plus base
objects already want more than that. This is why the retry ladder has no rung
that can succeed: the failure is in the sum, not in the split.

### Measured requirement: a 72 KB heap

The arithmetic gives a ceiling on any possible diet. The host runner
`/tmp/asphalt/play3.c` gives the *actual* requirement, because it reproduces
this machine's allocator exactly — fixed arena, the same probe, the same split —
and takes that budget as an argument. It reproduces the device fault byte for
byte at 54 KB, which is what makes the sweeps comparable.

The first sweeps used a short tick cap, and their last row ("level 1 loads;
frames render; runs to the tick cap") was read as the requirement. Longer runs
show that row only proves the level *paints*: the decoder keeps allocating for
hundreds of thousands of ticks after the first frame, and every budget tried
below about 90 KB of total RAM dies inside it. Same harness, 2,000,000-tick
cap:

```
total   heap    result
-----   -----   ----------------------------------------------------------
54 KB   28 KB   OOM at 814,049 ticks, 22 frames (c.f(I)V)
58 KB   30 KB   heap dry at 767,468 ticks, 20 frames
73 KB   36 KB   OOM at 908,862 ticks, 25 frames (c.c(I)Z+525)
64 KB   44 KB   OOM at 609,028 ticks (c.c(I)Z+486, code window denied)
```

Given enough arena the same build is stable, so this is the app's memory, not a
VM fault:

```
heap     2M-tick result
------   ----------------------------------------------------------------
56 KB    OOM at 1,250,444 ticks (33 frames)
64 KB    OOM at 1,316,733 ticks (33 frames)
66 KB    OOM at 1,286,909 ticks (33 frames)
68 KB    OOM at 1,163,671 ticks (33 frames)
72 KB    runs to the cap (55 frames), 9,352 B free after GC
80 KB    runs to the cap, 17,544 B free after GC
160 KB   runs to the cap, 99,464 B free after GC
```

Post-GC live data at the cap is ~60 KB (160 KB heap) and ~63 KB (72 KB heap), so
the working set is **~63 KB of objects and the heap needs ~72 KB**; the ~9 KB
left over at 72 KB is the transient room the decoder asks for. Every failure
between 56 and 68 KB is in `c.c(I)Z` or `a.a(InputStream)`, the model decoder:
it reads a 16-bit count and allocates `byte[count*5]`, `short[count]` and
`byte[count]` — whole asset files, which in this jar are 6-21 KB each.

That requirement belongs to the app, not to the split. The next section takes
class metadata off the arena; the heap still needs 72 KB afterwards.

### The one region outside the budget: on-chip memory

The 32 KB window and the OS heap are not the whole chip. The SH-4A also has
on-chip memory, and gint exposes it to add-ins: **4 KB of ILRAM** at
`0xe5200000` and **16 KB of XYRAM** at `0xe500e000` (the region table in
`fx9860g.ld`, and `GILRAM`/`GXRAM` in `defs/attributes.h`). Until this build,
fxj2me used **none** of it — `objdump -h` showed both sections at 0 bytes, and
the 20 KB is the only memory on this machine that is not already inside the
54 KB.

It is not free memory in the same sense. The OS runs on the same chip, and
gint's world switch — every `Sys_malloc`, every BFile read — may not preserve
it: `gint.h` offers backup and reinitialise modes and warns that the OS "may
run code that overwrites on-chip memory (we don't have any examples of that but
it's not part of the add-in interface)". So whether VM data can live there is a
runtime question, and the menu now measures it: it fills a canary over the
full 16 KB and 4 KB, runs the heap probes (which switch worlds), and reports
corrupted words as `x<n> i<n>` on the third diagnostic line. `x0 i0` means both
regions are ours.

It survives: on hardware the menu's canary line reads **`x0 i0`**, so both
regions came through gint's world switches intact. That turns the projection
below into a measurement.

The fix is structural, not a diet. The 73 KB requirement does not have to be met
out of one pool: class metadata is plain C pointers (pool entries, method and
field tables, pool strings, refmasks, static storage), so it can live in the
on-chip regions through a second allocator — `src/core/ocmem.c`, fed by
`fx9860/src/ocmem_gint.c`, with a fallback to `malloc()` when the pool is full.
The `jref`-indexed Java heap stays where it is. Asphalt's metadata measures
18,144 B inside the device's 19,456-byte pool out of ~25.6 KB in total, so most
of it moves and ~7.5 KB still lives in the arena.

Measured on the host model of this machine (`/tmp/asphalt/play3.c`, fixed
arena, same probe and split, `FJ2ME_OCMEM_KB=19` emulating the 19,456 usable
bytes of the device pool), with 2,000,000-tick runs:

```
total   heap   metadata   result
-----   -----  --------   ---------------------------------------------------
47 KB   29 KB  on-chip    OOM loading class c: code window 1,288 denied
                          <- the device's attempt 4 (`heap 29k free 25k`)
47 KB   28 KB  on-chip    loads, paints 20 frames (592,229 ticks), heap dry
54 KB   28 KB  on-chip    loads, paints 22 frames (814,049 ticks), heap dry
58 KB   30 KB  on-chip    loads, paints 20 frames (767,468 ticks), heap dry
```

With the pool saturated at 18,144 B, ~7.5 KB of metadata stays in the arena, so
the class-loading wall moves by about that much: the same 47 KB block that
failed at 29 KB now loads at 28 KB, and at 54 KB it loads at 28-35 KB where the
arena-resident version needed more. In the device's own pool the frontier is
exactly one kilobyte wide — 28 KB loads, 29 KB is short one 1,288-byte code
window — which is why attempt 4 (`block - 18 KB` = 29 KB on this unit) died in
class loading and why a fifth rung at `block - 19 KB` exists.

### A session swap file: storage memory as spill space

Storage memory is flash, not RAM, so a file cannot make the machine bigger. It
can hold something RAM does not need to address: a large primitive array's
*body*. The Java heap keeps the 16-byte block header plus a 4-byte file offset;
the bytes live in `/FXJ2ME/session.tmp` and are served through a small cache.
That works only because the GC never scans primitive arrays — a reference
array's four-byte elements must stay where the GC can see them, so reference
arrays are never swapped. Objects are never swapped either: a `jref` is an
offset into one contiguous heap, and paging an object would need handles
throughout the interpreter.

The rules that keep it safe, all in `src/core/swap.c` and `vm_alloc_ex()`:

- only a primitive array of at least 1 KB, and only after `heap_alloc()` and a
  full `heap_gc()` have both failed. A suite that fits in RAM never reads or
  writes the file's contents — it is created empty at start-up and deleted at
  quit — so its behaviour is unchanged (KoalaMines passes unchanged);
- image pixel buffers are allocated with `vm_alloc_noswap()` and drawing
  refuses a swapped surface, because `fx_init()` needs a real pointer;
- the file is created at add-in start, deleted when the add-in quits, and a
  file found at start-up is removed first — that is the crash cleanup. It is
  capped at 128 KB so a runaway MIDlet cannot fill storage memory;
- 512-byte pages, two cached, 16 extents: 1.4 KB of static RAM. The first
  version used 1 KB pages and the device linker refused it (`.bss` overflowed
  the `ram` region by 928 bytes), which is why the page is small.

The mechanism is tested end to end (`tests/test_swap.c`): a 4 KB array with a
2 KB Java heap is created in the file, round-trips through `vm_arr_write()` /
`vm_arr_read()`, refuses a read past its end, and releases its extent when the
GC frees it. The file itself is exercised over short transfers too
(`HOSTVFS_CHUNK=7`), matching the device filesystem's partial I/O.

What it does *not* do is change this machine's verdict. At the only rung this
unit can host (47 KB block, 28 KB heap) the swap **never engages**: a 2,000,000
tick run reports `swap used=0`, and the post-GC census shows the Java heap
still holding 2,744 B free after the fault. That fault is on the C side — class
`c`'s 13,325 B of code windows (measured with 2,048-byte windows) plus the
~7.5 KB metadata spill fill the 19 KB
arena, and the 208-byte `calloc` for the exception class is denied at the
moment of the fault. Moving Java arrays to flash cannot make room for class
metadata.

It does engage where the Java heap is the limit: at 96 KB of arena and a 56 KB
heap (a configuration that OOMs at 1,250,444 ticks without it) the run creates
exactly the file this section describes, `session.tmp` reaching **11,776 B** of
swapped array bodies; a second run of the same configuration reached 8,192 B.
It is not a speed feature: every 512-byte page is a flash read, so a swapped
asset is far slower to draw than one in RAM.

It is also not enough for this app, and the same run says why. At 56 KB the
arena filled anyway and four C-side allocations were denied — 3,393 B, 16,512
B, 3,993 B and 3,612 B — with the arena's largest free run at 2,712 B. The
sizes fit the PNG decoder's working buffers (it copies the compressed stream,
the inflated scanlines and the 1-bit output), and they are C allocations, not
Java arrays: the Java side had already been served. Spilling Java array bodies
to storage frees Java heap; it cannot free the C buffers the decoder needs at
the same moment. This is the same limit the 28 KB rung hits from the other side
(class code windows and metadata in a 19 KB arena), and it is why the verdict
below is unchanged.

One risk is unmeasured on hardware. Every page fault is a gint world switch, and
the on-chip metadata pool is only proven to survive the world switches the menu
and class loader make. If a MIDlet does swap on the device, the menu's canary
line is the check: `o<n>/19 x0` after the run means the pool came through; an
`x` above zero means the OS reused XYRAM and the class metadata there is not
safe under that workload.

**Verdict (measured): Asphalt: Urban GT cannot run on this machine.** Level 1
needs a ~72 KB Java heap (live data ~63 KB), and the largest block the OS heap
yields here is 44-47 KB; adding the ~10 KB of C-side state that must share that
block puts the requirement around 82 KB against ~47 KB, a shortfall of ~30 KB.
Moving class metadata on-chip was worth ~7.5 KB of arena and it did clear the
class-loading wall — the menu's `o0/19 x0` proves the pool is registered and
intact, and the 28 KB rung loads and paints on the host — but it cannot make a
63 KB working set fit a 47 KB block.

What would run it unchanged is a machine with more RAM (see the CG 50 section);
nothing in the ladder, the split, or a metadata diet closes this one, because
the shortfall is in the objects, not in the metadata.

A first version of this allocator shipped a real bug worth recording: the
coalescer merged a freed block into a preceding *in-use* block, so released
bytes were still counted as allocated and could be handed out twice. The
isolated test (alloc/free/pattern-verify) caught it; nothing here was measured
on the buggy version.

What also *would* run it, unchanged: an fx-CG 50, where gint's `kernel.c`
adds a second arena over the OS stack (`0x8c0f0000`, **350 KB**, `is_default`)
on top of the same 32 KB window; or BOS unlocking ~400 KB on this machine
family. Those are requirements again, not conveniences: 72 KB of heap is the
measured floor for level 1.

The honest scope for this project is MIDlets with about KoalaMines' working
set (verified on hardware): objects under ~15 KB and classes under ~10 KB.

### What a CG 50 port would take

Nothing in the VM core changes, and the memory question is now the reason to
build it: level 1 needs a 72 KB heap and this machine's largest block is
44-47 KB, while a CG 50's 350 KB arena supplies the heap with room to spare. A
CG 50 also has a 396×224 screen instead of 128×64. What does not exist
yet is a second platform backend: a
`fxcg50/` target beside `fx9860/` with a 396×224 VRAM path instead of the
128×64 blit, the CG 50 key matrix, and the same gint storage calls (Fugue on
the CG 50 as well). The 128×64 screen is the one place a CG 50 build is not a
straight copy: MIDlet canvases are typically 176×208 or 240×320, so the CG 50
gets a near-native framebuffer rather than the 21-column squashed view this
unit has to render. Until such hardware is available, `/tmp/asphalt/play3` is
the closest test that exists: at a 200 KB arena / 160 KB heap — the largest
configuration tested — it completes the 2,000,000-tick cap with 99 KB of heap
still free. The 350 KB figure itself is untested headroom, not a measurement.

## Architecture

```
+--------------------------- g1a (gint, on-calc) ---------------------------+
|  hal_gint: VRAM blit 128x64, key matrix, timers, Bfile storage            |
+---------------------------------- HAL -----------------------------------+
|  hal.h: present(vram), poll_keys(), storage io, millis()                  |
+------------------------------- VM core ----------------------------------+
|  vm.c       bytecode interpreter: frames, dispatch, exceptions           |
|  mem.c      heap: first-fit free list + mark-sweep GC (jref = 32-bit      |
|             heap offsets, non-moving)                                    |
|  classfile.c .class parser -> runtime class/method/field metadata         |
|  jar.c      ZIP central-directory reader                                  |
|  inflate.c  DEFLATE decompressor (jars are deflate-compressed)            |
|  natives.c  native method registry                                        |
+--------------------- Java class libs (lib/java, javac) ------------------+
|  boot.jar built by tools/build_boot.py from real Java sources:           |
|  java.lang   Object, String, StringBuilder, Integer, Math, Throwable, ... |
|  java.util   Vector, Hashtable, Random, Stack, Enumeration                |
|  java.io     InputStream/OutputStream/IOException stubs                   |
|  javax.microedition.midlet   MIDlet lifecycle                            |
|  javax.microedition.lcdui    Display, Canvas, Graphics, Image, Font,      |
|                              Command, Alert, ...                         |
|  (lcdui rendering is native: midp.c maps Graphics ops to draw.c; PNG     |
|  decode, Image pixel storage is a GC-managed byte[])                     |
+--------------------------------------------------------------------------+
```

### Shell (implemented)

The add-in boots into a front-end, not straight into a VM:

- **Main menu**: Play / Settings. **Play** lists installed *MIDlet suites*
  (AMS records) and offers "Install MIDlet suite..."; the **scanner** walks
  the scan folder (default `/`, i.e. system-wide) for `.jar` files, showing
  live progress with cancel (polled EXIT during the walk).
- **Install** follows the MIDP 2.0 AMS rules (`src/core/ams.c`): a jar plus
  an optional `.jad` beside it (descriptor attributes override the
  manifest), `MIDlet-Jar-Size` matched against the real file, MIDlet-Name/
  Version/Vendor required, the `MIDlet-<n>` list read consecutively from 1,
  the declared profile/configuration checked, and every declared MIDlet class
  required to exist in the jar. Refusals name the reason ("JAD/JAR size
  mismatch", "missing class: X", "unsupported profile", ...). A suite is
  stored as `<suites>/<id>/APP.JAR`, `CLS/`, `APP.JAD`, `SUITE.MF`,
  `DATA/`; the ID is assigned by the device and reused when the same
  name+vendor is reinstalled (in-place upgrade).
- **Install unpacks the jar** into the suite's `CLS/` directory
  (`src/core/pkg.h`): one uncompressed file per entry, with `/` encoded as
  `%` in the file name. The jar is read where it is: `jar_open_path()`
  (`src/core/jar.c`) reads only the central directory, then an entry's bytes
  when that entry is unpacked, so no jar image is ever in RAM — a 63 KB jar
  does not fit the ~40 KB malloc heap, its directory plus one entry does.
  Peak install RAM is the directory (`nentries` x 24 B + names) plus a
  33 KB inflate window (DEFLATE's 32,768-byte maximum back-reference distance
  plus one 512-byte flush chunk); a stored entry is copied through a 512-byte
  window and adds nothing. A deflated entry is streamed, not held: compressed
  bytes are pulled in 256-byte blocks and unpacked bytes are written to the
  file as they fall out of the window, so an entry larger than the heap
  installs (18,370 + 48,461 B becomes 33 KB). The list screens' arrays are
  released for the duration of the unpack. Launch holds no jar at all: the VM
  loads a class by opening just its file in `CLS/` and reading it forward in a
  stream — no copy of the class file is ever allocated — then reopens it with
  a seek only when a method's bytecode is needed. The install reads every
  unpacked entry back to prove it before declaring success. After parsing,
  the pool, names and tables stay resident and the bytecode stays in the file
  on flash (see the memory model below).
- **Run** launches any MIDlet of a suite: the suite record supplies the merged
  attributes and the selected `MIDlet-<n>` class, classes stream out of
  `CLS/`, and the MIDP pump drives `paint()`/keys/Commands over the full 128x64 screen
  at up to ~60 fps (EXIT destroys, F1–F6 fire its `Command`s in order). The
  boot class library ships inside the add-in as a prelinked const image
  (flash), so boot classes cost only their headers and statics in RAM, and
  no boot jar is opened at run time.
- **Uninstall** removes the whole suite namespace (jar, descriptor, record,
  and its data directory), like a phone's application manager.
- **Settings**: suites folder, scan folder (both via a folder browser with
  "use here"), and the VM self-test. Settings persist to `/FXJ2ME/CONFIG.TXT`
  (`suites_dir=`/`scan_dir=` lines) and fall back to defaults when absent.
- Storage goes through a tiny **VFS interface** (`src/core/vfs.h`): the
  portable shell core (`fscfg.c`, `scan.c`, `ams.c`) is host-tested via
  `tests/hostvfs.c` (9 ctest suites incl. `shell` and `ams`), while the device backend
  (`fx9860/src/vfs_posix.c`) wraps gint's POSIX layer on the Fugue fs with a
  `gint_world_switch()` per call.

### Object model

- `jref` = `uint32_t` offset into the VM heap (0 = null). Portable between the
  64-bit host and 32-bit SH; GC never moves objects (mark-sweep, first-fit free
  list with coalescing), so refs stay valid.
- Operand stack and locals are 32-bit slots; longs/doubles occupy two slots
  (JVM semantics), so host behavior matches target behavior.
- Object header: `size | mark | class* | fields...`. Arrays add `length`.
- Strings: `java/lang/String` holds a UTF-16 `char[] value` + `int count`
  (a layout contract with `vm_make_string`). Literals go through the intern
  table, so `==` on string literals is reliable.
- Class metadata is allocated outside the GC heap (persistent arena); on target
  that arena is a static region. A class from an installed suite is parsed out
  of a stream, so its file is never resident; its bytecode stays in that file
  and is loaded per method, kept only while frames run it, with one small
  method cached per class so hot helpers do not reopen storage per call.

### Interpreter

- Switch-threaded dispatch now; GCC computed-goto (`labels as values`) later —
  sh-elf GCC supports it.
- One Java thread. `Thread.start()` queues the `Runnable` and the MIDP pump
  runs it after painting the current frame (`Thread.__poll`). Once a game
  loop owns that thread it never gives the pump its loop back, so
  `Thread.sleep()`, `Thread.yield()` and `Canvas.serviceRepaints()` are the
  cooperative yield points: the launcher paints what the MIDlet requested,
  reads one key event, presents the frame and honours the delay the MIDlet
  asked for from inside them — `yield()` asks for none, so the runtime adds no
  pacing of its own, and a frame is pushed only when it was actually
  repainted (`midp_frame_gen()`). A `run()` that never yields is still fatal,
  which is the honest limit of one interpreter stack; the EXIT key aborts such
  a loop through `FX_ERR_ABORT`, unwinding the MIDlet's own frames with a
  reason instead of freezing the calculator.
- Exceptions (implemented): `athrow` + implicit Java exceptions (NPE, bounds,
  `/0`, negative array size, class cast, OOM) are catchable; handler matching
  walks the class hierarchy, unwinding pops frames to the first handler; an
  uncaught exception is formatted as `java.lang.Foo: message at Class.method+pc`
  for the shell — the raise site, because a one-line error screen has to say
  which method to look at.

### Display pipeline

1. MIDlet draws into its virtual framebuffer (e.g. 176×220), color.
2. We render `Graphics` ops directly to a **1-bit** buffer: color → luminance,
   threshold or 4×4 Bayer ordered dither.
3. On `repaint`/`flush`, box-filter scale (or crop, per-MIDlet config) to 128×64
   and blit to VRAM.

Per-MIDlet config (stored next to the jar): canvas scale mode (fit/1:1/crop),
key mapping, heap multiplier.

### Input mapping (default)

| Calculator | MIDP |
|---|---|
| F1 … F6 | soft keys (fire the MIDlet's `Command`s in order) |
| EXE | FIRE / SELECT |
| arrows | UP/DOWN/LEFT/RIGHT game actions |
| ( / ) | `#` / `*` keys (flag, star) |
| DEL | clear / backspace |
| EXIT | back / destroy |
| MENU (F5) | fxj2me menu (scale, keymap, reset) |

### jar/class loading

1. Read ZIP central directory (jars are ZIPs).
2. `META-INF/MANIFEST.MF` + `.jad` for MIDlet attributes (name, vendor, icon,
   MIDlet-1).
3. Class loading on demand: locate `CLS/Name.class` in the installed suite and
   parse it as a stream (no copy of the file); a method's bytecode is read
   from that file while its frames run (see the memory model above).
4. `Class.getResourceAsStream` serves jar entries as a *stream*
   (`java.io.ResourceInputStream`): the bytes stay in the unpacked file and
   each read pulls through a 64-byte window, so a 20 KB asset costs 64 bytes
   of RAM. Copying the entry into a `byte[]` was simpler but Asphalt's assets
   are 7-20 KB against a 41 KB heap: the copy failed, the game's own `catch`
   turned that into "resource missing", and it then read an array that was
   never built. The stream's position counts only what the MIDlet consumed —
   `read()` looks ahead, and a `skip()` that ignored that landed one window
   too far, which reads a block table off by a frame.

## Compatibility roadmap (what "runs real games" needs)

1. **Core JVM** — *done*: class file v45-52 parse, verifier-light (trust
   bytecode), integer/float ops, branches, fields, virtual/special/static/
   interface dispatch, arrays, strings (interning included), exceptions.
2. **CLDC 1.1** — *largely done*: `java.lang` core, `java.io` stubs,
   `java.util` (Vector, Hashtable, Random, Stack, Date), floating point. Missing:
   `Timer`/`TimerTask`, `java.io` streams beyond stubs.
3. **MIDP 2.0** — *partial*: `MIDlet` lifecycle, `Display`/`Canvas`/`Form`/
   `Alert`/`Item`/`TextField`/`StringItem`, `Graphics`/`Image`/`Font`/
   `Command` (incl. soft-key dispatch), PNG decode, `callSerially`, key
   events, `Class.getResourceAsStream` (unpacked suite entries, then the jar).
   RMS has the `RecordStore` subset Asphalt calls, held in RAM only (records
   are lost on exit). `Thread` runs queued runnables on the pump; sleep/yield
   are cooperative yields that service keys, paint and frame pacing, and EXIT
   aborts a loop that never yields. `PrintStream` accepts and discards output. Missing:
   `GameCanvas`+`Sprite`+`TiledLayer`+`LayerManager`, persistent RMS,
   `javax.microedition.media` beyond stubs.
4. **Vendor APIs** — *partial*: the Nokia UI surface Asphalt references.
   `com.nokia.mid.ui.FullCanvas` extends `Canvas` (the display is always
   full screen, so `setFullScreenMode` only records the flag);
   `DirectGraphics.drawPixels`/`getPixels` decode every documented pixel
   format (1/2/4/8-gray, 332, 444, 4444, 565, 555, 888, 8888) with flips and
   90/180/270 rotation, reducing mid-tones to 1 bit with the same Bayer
   dither as `drawRGB`; `DirectUtils.getDirectGraphics` wraps a `Graphics`;
   `com.nokia.mid.sound.Sound` accepts the calls and stays STOPPED (no audio
   hardware). `javax.microedition.io.file` and Mascot Capsule 3D — *out of
   scope*.

### Runtime status and known limits

- **Host-verified**: 18 ctest suites, incl. `runtime` (strings, interning,
  implicit + explicit exceptions, uncaught reporting), `midp` (a full
  HelloMidlet lifecycle with per-primitive pixel assertions: shapes, arcs,
  triangles, text, images, PNG decode, transforms, RGB, translate/clip, keys,
  `callSerially`, destroy), `midpheap` (the same lifecycle with the PNG
  decoder's arena allocation forced to fail, so its Java-heap fallback is
  covered) and `koala` (KoalaMines 1.1, a real 2006 MIDP-1.0 game: launch,
  game keys, the options `Form` with `TextField` editing, modal `Alert`s).
- **On device**: the add-in builds and the `.g1a` verifies (`fxgxa -d`); the
  Run screen boots real jars (manifest → `MIDlet-1`).
- The app jar is never held in RAM (it is unpacked into `CLS/` at install);
  classes are read from flash as they are first used and keep only their
  packed pool, strings and bytecode.
- PNG decode: non-interlaced only; gray/palette/RGB/RGBA at bit depth
  1/2/4/8/16; alpha collapses to white (no compositing), so `drawImage` is
  opaque. Interlaced PNGs are rejected.
- `repaint(x, y, w, h)` repaints the whole canvas (no dirty-region support);
  one Java thread; `monitorenter/exit` are no-ops.

## Performance notes

- Target measured baseline once ported: aim ≥10 fps for a simple sprite game at
  176×208; interpretive dispatch on 58 MHz SH-4A is roughly 1-3 MIPS effective.
- Cheapest wins later: computed-goto dispatch, inline caching for
  `invokevirtual`, constant-pool resolution caching, integer-only rendering
  path, pre-extracted (stored, not deflated) class cache in flash.

## Possible future work (the translator idea — shelved, not forgotten)

A build-time MIDlet→native SH translator would sidestep heap/GC pressure for code
and run 10-50× faster. To keep that door open: runtime classes are immutable after
linking, method bodies are referenced through a `code` pointer indirection, and
natives are registered by name — so a translated build can replace `code` with
native entry points without touching the libraries.

## Dev workflow

- **Host-first**: VM core is portable C11, built with CMake on Linux; `hal_host`
  renders 128×64 frames (PGM/PNG) and scripted key input so real jars can be
  regression-tested off-device.
- **On-calc**: `fxsdk build-fx` via the fxSDK/gint toolchain produces the `.g1a`
  (see `fx9860/` for the add-in side). g1a format: 0x200-byte header ("USBPower"
  magic, sizes, 16-bit word-sum checksum, 30×17 icon) + raw SH code — generated
  by `fxgxa`, not by hand.
- Tests run under ctest on the host; fixtures include a real (deflated) jar and
  javac-generated class files.

## Safety

- Guard all use of "hidden"/unofficial RAM with a model/OS-version check and a
  graceful fallback to a smaller heap; Casio has reused supposedly-free regions
  between OS versions before.
