#include "mediumwait.h"
#include "corefolder.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

// The root to wait for: a stick ("/Usb0"), one slot of a card reader ("/Usb0L1", usb_scsi.cc inquiry()) or the card ("/SD", #541).
// Any other path needs no waiting.
static bool medium_root(const char *path, char *root, int rootlen)
{
    if (path && !strncasecmp(path, "/sd", 3) && (!path[3] || path[3] == '/') && rootlen > 3) {
        memcpy(root, path, 3);
        root[3] = 0;
        return true;
    }
    if (!path || path[0] != '/' || strncasecmp(path + 1, "usb", 3) != 0 || path[4] < '0' || path[4] > '9') {
        return false;
    }
    int n = 4;
    while (path[n + 1] >= '0' && path[n + 1] <= '9') {
        n++;
    }
    n++;                                                   // the digits end here: "/Usb0" is n characters
    if ((path[n] == 'L' || path[n] == 'l') && path[n + 1] >= '0' && path[n + 1] <= '9') {
        for (n += 2; path[n] >= '0' && path[n] <= '9'; n++) {
        }
    }
    if (n + 1 > rootlen || (path[n] && path[n] != '/')) {
        return false;
    }
    memcpy(root, path, (size_t)n);
    root[n] = 0;
    return true;
}

void medium_wait(CoreFs *fs, const char *path, MediumEnv *env, uint32_t limit_ms, MediumWait *out)
{
    out->present = true;
    out->waited = false;
    out->ms = 0;
    char root[16];
    FsEntry probe[1];
    if (!fs || !medium_root(path, root, sizeof(root))) {
        return;                                            // /flash is there when the application is
    }
    if (fs->list(root, probe, 1) >= 0) {
        return;
    }
    out->present = false;
    out->waited = true;
    uint32_t t0 = env->now_ms();
    for (;;) {
        out->ms = env->now_ms() - t0;
        if (fs->list(root, probe, 1) >= 0) {
            out->present = true;
            break;
        }
        if (out->ms >= limit_ms) {
            break;
        }
        env->delay_ms(100);
    }
}

bool start_core_folder(CoreCtx *c, MediumEnv *env)
{
    if (!c->cor_path[0]) {
        return true;
    }
    MediumWait w;
    medium_wait(c->fs, c->cor_path, env, START_MEDIUM_WAIT_MS, &w);
    if (w.waited) {
        printf("[core] medium of %s: %s after %u ms\n", c->cor_path, w.present ? "up" : "not seen", (unsigned)w.ms);
    }
    bool ok = corefolder_ensure(c->fs, c->cor_path);
    char root[16];
    if (!medium_root(c->cor_path, root, sizeof(root))) {   // a network drive may be read only for good: no more tries and nothing to tell
        ok = true;
    }
    for (int i = 1; !ok && w.present && i < START_FOLDER_TRIES; i++) {     // #541: a medium that lists may still refuse its first write
        env->delay_ms(START_FOLDER_RETRY_MS);
        ok = corefolder_ensure(c->fs, c->cor_path);
    }
    corefolder_move_cfg(c->fs, c->cor_path);
    return ok;
}
