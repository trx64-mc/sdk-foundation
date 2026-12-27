#include "webfsops.h"
#include "webfile.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

int webfs_mkdir(FoFs &fs, const char *path, const char **why)
{
    char p[220];
    int st = webfile_check(path, p, sizeof(p), why, WFU_NAME);
    if (st) {
        return st;
    }
    FoStat s;
    if (fs.stat(p, &s)) {
        *why = s.dir ? "A folder of that name is there." : "A file of that name is there.";
        return 409;
    }
    char parent[220];
    snprintf(parent, sizeof(parent), "%s", p);
    *strrchr(parent, '/') = 0;
    if (!fs.stat(parent, &s) || !s.dir) {
        *why = "That folder is not there.";
        return 404;
    }
    if (!fs.make_dir(p)) {
        *why = fs.refuse_why() ? fs.refuse_why() : "The drive did not make the folder.";
        return 500;
    }
    *why = "";
    return 0;
}

int webfs_rename(FoFs &fs, const char *path, const char *name, char *newpath, int cap, const char **why)
{
    char p[220], q[300];
    int st = webfile_check(path, p, sizeof(p), why, WFU_AWAY);
    if (st) {
        return st;
    }
    if (webfile_up_below(p)) {
        *why = "An upload goes into that folder now; wait for it.";
        return 423;
    }
    if (!webfile_name_ok(name)) {
        *why = "A name holds a character the drives cannot keep.";
        return 400;
    }
    snprintf(q, sizeof(q), "%s", p);
    *strrchr(q, '/') = 0;
    snprintf(newpath, (size_t)cap, "%s/%s", q, name);
    char n[220];
    if (strlen(newpath) > 200 || (st = webfile_check(newpath, n, sizeof(n), why, WFU_NAME)) != 0) {
        *why = st ? *why : "The name is too long.";
        return st ? st : 400;
    }
    FoStat s;
    if (!fs.stat(p, &s)) {
        *why = "That is not there any more.";
        return 404;
    }
    if (fs.stat(n, &s) && strcasecmp(p, n)) {
        *why = "Something of that name is there.";
        return 409;
    }
    if (!fs.rename(p, n)) {
        *why = fs.refuse_why() ? fs.refuse_why() : "The drive did not rename it.";
        return 500;
    }
    snprintf(newpath, (size_t)cap, "%s", n);
    *why = "";
    return 0;
}
