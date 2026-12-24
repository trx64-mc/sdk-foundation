// What the table (libtab.h) does for the blocks' places (T354 step 2): their operations and rows at the base's places, the sound of the freeze. Apart from libtab.cc, which also carries the loader's link
// of the libraries: a native unit takes this file with its own table (tests/coreapp/libtab_native.cc) and not the loader.
#include "libtab.h"
#include "desc.h"
#include <stdio.h>

void libtab_base_ops(OpRegistry &r, int slot)
{
    for (unsigned i = 0; i < g_libblk_n; i++) {
        const LibBlock *b = g_libblk[i];
        if (b->base_ops) {
            b->base_ops(r, slot);
        }
    }
}

const char *libtab_extend(int slot, CoreDesc *d, Setting *store)
{
    const char *first = 0;
    for (unsigned i = 0; i < g_libblk_n; i++) {
        const LibBlock *b = g_libblk[i];
        if (!b->extend) {
            continue;
        }
        const char *why = b->extend(slot, d, store);
        if (why) {
            printf("[core] %s: %s\n", d->cor_name, why);
            if (!first) {
                first = why;
            }
        }
    }
    return first;
}

void libtab_mute(CoreCtx *c, int mode)
{
    for (unsigned i = 0; i < g_libblk_n; i++) {
        const LibBlock *b = g_libblk[i];
        if (b->mute) {
            b->mute(c, mode);
        }
    }
}

bool libtab_holds(void)
{
    for (unsigned i = 0; i < g_libblk_n; i++) {
        const LibBlock *b = g_libblk[i];
        if (b->hold) {
            return true;
        }
    }
    return false;
}

bool libtab_muted(void)
{
    for (unsigned i = 0; i < g_libblk_n; i++) {
        const LibBlock *b = g_libblk[i];
        if (b->muted && b->muted()) {
            return true;
        }
    }
    return false;
}

void libtab_files(CoreCtx *c)
{
    for (unsigned i = 0; i < g_libblk_n; i++) {
        const LibBlock *b = g_libblk[i];
        if (b->files) {
            b->files(c);
        }
    }
}

void libtab_save_attach(CoreCtx *c)
{
    for (unsigned i = 0; i < g_libblk_n; i++) {
        const LibBlock *b = g_libblk[i];
        if (b->save_attach) {
            b->save_attach(c);
        }
    }
}

void libtab_save_task(CoreCtx *c, OsPort *os, CoreLock *lock, bool ident_ok)
{
    for (unsigned i = 0; i < g_libblk_n; i++) {
        const LibBlock *b = g_libblk[i];
        if (b->save_task) {
            b->save_task(c, os, lock, ident_ok);
        }
    }
}

bool libtab_save_pending(void)
{
    for (unsigned i = 0; i < g_libblk_n; i++) {
        const LibBlock *b = g_libblk[i];
        if (b->save_pending && b->save_pending()) {
            return true;
        }
    }
    return false;
}

int libtab_save_flush(CoreCtx *c, int why, char *msg, int msglen)
{
    int bad = 0;
    for (unsigned i = 0; i < g_libblk_n; i++) {
        const LibBlock *b = g_libblk[i];
        if (b->save_flush && b->save_flush(c, why, msg, msglen)) {
            bad = 1;
        }
    }
    return bad;
}
