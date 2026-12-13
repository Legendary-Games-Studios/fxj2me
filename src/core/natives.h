/* fxj2me: native method registry. */
#ifndef FXJ2ME_NATIVES_H
#define FXJ2ME_NATIVES_H

#include "vm.h"

typedef int (*jnat_fn)(vm *v, jthread *t, jclass *oc,
                       const jslot *args, jslot *ret);

typedef struct jnat_entry {
    const char *cls;
    const char *name;
    const char *desc;
    jnat_fn fn;
} jnat_entry;

/* Register an additional native table (the MIDP layer registers its lcdui
 * natives this way). Registered tables are searched before the built-ins. */
void natives_add(const jnat_entry *tab, int count);

/* Dispatch a native call. `oc` is the resolved target class; the registry
 * walks its super chain for a matching (class, name, desc) entry. Returns
 * FX_OK, FX_ERR_UNIMPL (no such native), or FX_ERR_JAVA with t->exception
 * set (the interpreter should unwind). */
int natives_call(vm *v, jthread *t, jclass *oc, const char *name,
                 const char *desc, const jslot *args, jslot *ret);

/* Close every open resource stream. vm_free() calls this so a MIDlet that
 * leaks a stream cannot hold a storage handle past its launch. */
void natives_unload(void);

/*--- resource trace -----------------------------------------------------
 * What the run's asset loads did, for the failure screen: a suite that
 * swallows a failed load and later dies on the null it left behind shows only
 * the second failure, so this is the only record of the flash side of it. The
 * trace outlives vm_free() on purpose: the shell reads it after the attempt
 * has released the VM. */

void natives_res_clear(void);

/* The most recent open: `name` (up to cap bytes), the entry's size, how many
 * bytes the MIDlet consumed, and whether the open succeeded. */
void natives_res_last(char *name, size_t cap, long *size, long *pos,
                      int *opened);

/* How many opens failed in this run, and the name of the first one. Returns
 * the count (0 = every open succeeded). */
int natives_res_failures(char *name, size_t cap);

#endif /* FXJ2ME_NATIVES_H */
