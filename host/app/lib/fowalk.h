// The walk over a folder tree, page by page (hostfs_page), in constant memory per level: the move of the MultiCore folder (mcmove.cc) and the File Browser's copy, move and delete
// of folders (fobatch.cc, T393 D9) use it. Only the walk is shared: what each does per file is its own.
#ifndef HOST_FOWALK_H
#define HOST_FOWALK_H

#include "fileops.h"
#include "hostfs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int (*FoPageFn)(const char *path, const char *after, bool after_dir, HostPageEntry *out, int n, int *total);      // hostfs_page, hostfs_page_all

#define FO_DEPTH 16

// Every entry below `root`: a folder before its files, or after them (`post`: a delete). `fn` false stops the walk.
struct FoWalk {
    FoPageFn page;
    bool post;
    bool (*fn)(void *ctx, const char *path, bool dir, uint64_t size);
    void *ctx;
    char path[FO_PATH_MAX];
    bool unread, toolong;
    char bad[61];                                                       // toolong: the name it happened at
    bool stopped;
    FoWalk(FoPageFn pg, bool p, bool (*f)(void *, const char *, bool, uint64_t), void *c) : page(pg), post(p), fn(f), ctx(c), unread(false), toolong(false), stopped(false) { bad[0] = 0; }
    bool run(const char *root)
    {
        snprintf(path, sizeof(path), "%s", root);
        level(0);
        return !stopped && !unread && !toolong;
    }
private:
    enum { N = 128 };                                                   // hostfs_page reads the folder anew for every page
    void level(int depth)
    {
        if (depth >= FO_DEPTH) {
            toolong = true;
            const char *b = strrchr(path, '/');                         // the last part, cut (the board's printf takes no precision for a string)
            b = b ? b + 1 : path;
            const size_t n = strlen(b) < sizeof(bad) - 1 ? strlen(b) : sizeof(bad) - 1;
            memcpy(bad, b, n);
            bad[n] = 0;
            return;
        }
        HostPageEntry *en = (HostPageEntry *)malloc(sizeof(HostPageEntry) * (N + 1));     // the last one: where the next page goes on
        if (!en) {
            unread = true;
            return;
        }
        HostPageEntry &last = en[N];
        last.name[0] = 0;
        last.dir = true;
        const size_t l = strlen(path);
        while (!stopped && !toolong) {
            const int n = page(path, last.name, last.dir, en, N, 0);
            if (n < 0) {
                unread = true;
                break;
            }
            for (int i = 0; i < n && !stopped && !unread && !toolong; i++) {
                if (!strcmp(en[i].name, ".") || !strcmp(en[i].name, "..")) {
                    continue;
                }
                if (l + 1 + strlen(en[i].name) >= sizeof(path)) {
                    toolong = true;
                    snprintf(bad, sizeof(bad), "%s", en[i].name);
                    break;
                }
                snprintf(path + l, sizeof(path) - l, "/%s", en[i].name);
                if (!en[i].dir || !post) {
                    stopped = !fn(ctx, path, en[i].dir, en[i].size);
                }
                if (en[i].dir && !stopped) {
                    level(depth + 1);
                    if (post && !stopped) {
                        stopped = !fn(ctx, path, true, 0);
                    }
                }
                path[l] = 0;
            }
            if (n < N || unread) {
                break;
            }
            last = en[N - 1];
        }
        free(en);
    }
};

#endif
