// T412 D2, D4: corerepair.h
#include "corerepair.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

namespace {

bool file_at(FoFs &fs, const char *path, FoStat *st)
{
    return fs.stat(path, st) && !st->dir;
}

// The line stores a date of 0 as 1 (hostfs_stat); a line with no date was never checked and fits nothing
bool fits(const BootEntry &e, const FoStat &st)
{
    return e.mtime && e.size == st.size && e.mtime == (st.mtime ? st.mtime : 1);
}

// A path <folder>/<id>.cor
bool is_cor(const char *cor)
{
    const size_t n = strlen(cor);
    const char *s = strrchr(cor, '/');
    return s && n >= 5 && n < FO_PATH_MAX && !strcasecmp(cor + n - 4, ".cor") && cor + n - 4 != s + 1;
}

// <cores>/<id>/<id>.<ext> for <cores>/<id>.cor
bool beside(const char *cor, const char *ext, char *out, int cap)
{
    if (!is_cor(cor)) {
        return false;
    }
    const size_t n = strlen(cor);
    const char *s = strrchr(cor, '/');
    char stem[FO_PATH_MAX];
    memcpy(stem, cor, n - 4);
    stem[n - 4] = 0;
    const char *id = stem + (s + 1 - cor);
    if (strlen(stem) + strlen(id) + strlen(ext) + 3 > (size_t)cap) {       // the board's snprintf returns the length it wrote, so a cut path does not show there
        return false;
    }
    snprintf(out, (size_t)cap, "%s/%s.%s", stem, id, ext);
    return true;
}

}  // namespace

bool core_line_fits(const BootCfg &cfg, const char *cor, uint32_t size, uint32_t mtime)
{
    int idx[1];
    FoStat st;
    memset(&st, 0, sizeof(st));
    st.size = size;
    st.mtime = mtime;
    return fo_boot_refs(cfg, cor, idx, 1) <= 0 || fits(cfg.e[idx[0]], st);
}

int core_line_follow(RcEnv &env, const char *cor, char *why, int whylen)
{
    int idx[1];
    if (fo_boot_refs(env.boot(), cor, idx, 1) <= 0) {
        return 0;
    }
    char line[sizeof(env.boot().e[0].path)];
    snprintf(line, sizeof(line), "%s", env.boot().e[idx[0]].path);       // with another spelling a second line would be added
    return env.boot_add(line, why, whylen) == 0 ? 1 : -1;
}

void core_repair(RcEnv &env, const char *cor, CoreFiles *out)
{
    FoFs &fs = env.fs();
    FoStat c, o, p;
    char old[FO_PATH_MAX + 8], part[FO_PATH_MAX + 8], rec[FO_PATH_MAX], l[FO_PATH_MAX + 200];
    memset(out, 0, sizeof(*out));
    snprintf(old, sizeof(old), "%s.old", cor);
    snprintf(part, sizeof(part), "%s.part", cor);
    out->cor = file_at(fs, cor, &c);
    out->old = file_at(fs, old, &o);
    out->part = file_at(fs, part, &p);
    if (core_cut(fs, cor) && fs.rename(old, cor)) {
        snprintf(l, sizeof(l), "registry: %s was cut in a replace; the version before is back", cor);
        env.log(l);
        env.touched(cor);
        c = o;
        out->cor = out->changed = true;
        out->old = false;
    }
    int idx[1];
    if (!out->cor || fo_boot_refs(env.boot(), cor, idx, 1) <= 0) {
        return;
    }
    const BootEntry &e = env.boot().e[idx[0]];
    if (fits(e, c) || !((out->old && fits(e, o)) || (out->part && fits(e, p))) || !beside(cor, "source", rec, sizeof(rec)) || !file_at(fs, rec, &c)) {
        return;
    }
    char why[RC_WHY] = "";
    if (core_line_follow(env, cor, why, sizeof(why)) > 0) {
        snprintf(l, sizeof(l), "registry: %s was cut in a replace; its menu line follows the file", cor);
        out->changed = true;
    } else {
        snprintf(l, sizeof(l), "registry: the menu line of %s did not follow: %s", cor, why);
    }
    env.log(l);
}

bool core_update_path(const char *cor, char *out, int cap)
{
    return beside(cor, "update", out, cap);
}

bool core_has_before(FoFs &fs, const char *cor)
{
    char p[FO_PATH_MAX + 8];
    FoStat st;
    if (!is_cor(cor)) {
        return false;
    }
    snprintf(p, sizeof(p), "%s.old", cor);
    return file_at(fs, p, &st);
}

bool core_rests_remove(FoFs &fs, const char *cor)
{
    static const char *const end[] = { ".part", ".old" };      // .part first: an .old without it is never brought back
    char p[FO_PATH_MAX + 8];
    FoStat st;
    bool ok = true;
    if (!is_cor(cor)) {
        return true;
    }
    if (core_update_path(cor, p, sizeof(p)) && file_at(fs, p, &st)) {       // a path too long for the record has none; the files beside the .cor go all the same
        ok = fs.remove(p);
    }
    for (int i = 0; i < 2; i++) {
        snprintf(p, sizeof(p), "%s%s", cor, end[i]);
        if (file_at(fs, p, &st)) {
            ok = fs.remove(p) && ok;
        }
    }
    return ok;
}
