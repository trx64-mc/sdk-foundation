// The setup wizard's pure parts (wizard.h, T294).
#include "wizard.h"
#include "host_core.h"
#include "hostdecl.h"
#include <stdlib.h>
#include "corefolder.h"
#include "cfgfile.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

// T299: the built-in flows and tours (tools/gen_wizflow.py: host/app/wizardFlow.toml, host/app/updateFlow.toml, host/app/tours/<name>.toml)
struct WzBuiltin {
    const char *kind;                                           // "flow", "tour"
    const char *name;                                           // "wizardFlow", "updateFlow"; a tour's name ("menu")
    const char *text;
};
static const WzBuiltin BUILTIN[] = {
#include "wizflow_default.inc"
};
#define NBUILTIN ((int)(sizeof(BUILTIN) / sizeof(BUILTIN[0])))

// ---- the host's names (T299 P11, S17) ---------------------------------------------------------------------------------------------------------------------
namespace {

const char *const ACTS[] = {
#define HC_X(e, n) n,
    HC_ACT_LIST(HC_X)
#undef HC_X
};

// S17: what costs data or starts a machine is never waited for or passed through (the spec's list, and by its rule browse.start, config.start, config.delete);
// the wizard's own intents neither
bool denied(const char *n)
{
    static const char *const DENY[] = { "entry.start", "entry.remove", "browse.delete", "browse.format", "browse.update", "browse.restore", "browse.convert",
                                        "cores.delete", "browse.start", "config.start", "config.delete", "set.power_cycle", "set.power_off", "set.format" };     // T305's rows stop the machine; T327 D10's erases the flash drive
    for (unsigned i = 0; i < sizeof(DENY) / sizeof(DENY[0]); i++) {
        if (!strcmp(n, DENY[i])) {
            return true;
        }
    }
    return !strncmp(n, "start.", 6) || !strncmp(n, "wizard.", 7);
}

bool known_act(const char *n)
{
    for (unsigned i = 1; i < sizeof(ACTS) / sizeof(ACTS[0]); i++) {
        if (!strcmp(ACTS[i], n)) {
            return true;
        }
    }
    return false;
}

// a declared row of a page by its field ("settings.boot")
bool known_item(const char *n)
{
    const HostDecl &d = host_decl();
    for (int i = 0; i < d.nitems; i++) {
        if (d.items[i].field && !strcmp(d.items[i].field, n)) {
            return true;
        }
    }
    return false;
}

bool host_intent(const char *n, char *why, int whylen)
{
    if (!known_act(n)) {
        snprintf(why, whylen, "is not an intent of the host");
        return false;
    }
    if (denied(n)) {
        snprintf(why, whylen, "costs data or starts a machine");
        return false;
    }
    return true;
}

// goto: a view (nav.*), the Cores and ROMs page (set.cores_open), a declared row (its page comes up, the row is selected), the File Browser in a folder
bool host_go(const char *n, char *why, int whylen)
{
    if ((!strncmp(n, "nav.", 4) && known_act(n)) || !strcmp(n, "set.cores_open") || known_item(n) || (!strncmp(n, "browse:", 7) && (n[7] == '/' || n[7] == '$'))) {
        if (n[0] == 'b' && n[7] == '$' && strcmp(n + 7, "$core") && strcmp(n + 7, "$cores") && strcmp(n + 7, "$corefile")) {
            snprintf(why, whylen, "names no folder the host knows ($core, $cores, $corefile)");
            return false;
        }
        return true;
    }
    snprintf(why, whylen, "is not a view the host can bring up");
    return false;
}

bool host_anchor(const char *kind, const char *name, char *why, int whylen)
{
    bool ok = false;
    if (!strcmp(kind, "nav")) {
        ok = !strncmp(name, "nav.", 4) && known_act(name);
    } else if (!strcmp(kind, "key")) {
        ok = known_act(name);
    } else if (!strcmp(kind, "row")) {
        ok = name[0] != 0;                                      // sel, #<n>, $core, $cores or a row's name: the screen finds it or not (S14)
    } else if (!strcmp(kind, "part")) {
        ok = !strcmp(name, "auto") || !strcmp(name, "config") || !strcmp(name, "state") || !strcmp(name, "path") || !strcmp(name, "missing");
    } else if (!strcmp(kind, "item")) {
        ok = known_item(name);
    } else if (!strcmp(kind, "status") || !strcmp(kind, "title")) {
        ok = !name[0];
    }
    if (!ok) {
        snprintf(why, whylen, "is not an anchor of the host");
    }
    return ok;
}

}  // namespace

const TourApp &wz_host_app(void)
{
    static const TourApp app = { TOUR_TYPES_HOST, "info, picture, folders, roms, tour, mark, do", host_intent, host_go, host_anchor };
    return app;
}

bool wz_flow_parse(const char *text, int len, WzFlow *out, char *why, int whylen) { return tour_parse(text, len, wz_host_app(), out, why, whylen); }

static const char *builtin_text(const char *kind, const char *name)
{
    for (int i = 0; i < NBUILTIN; i++) {
        if (!strcmp(BUILTIN[i].kind, kind) && !strcmp(BUILTIN[i].name, name)) {
            return BUILTIN[i].text;
        }
    }
    return 0;
}

static void parse_builtin(const char *text, WzFlow *out)
{
    char why[120];
    if (!text || !wz_flow_parse(text, (int)strlen(text), out, why, sizeof(why))) {
        memset(out, 0, sizeof(*out));
        out->title = "";
    }
}

void wz_flow_default(WzFlow *out) { parse_builtin(builtin_text("flow", "wizardFlow"), out); }

void wz_flow_builtin(int occasion, WzFlow *out)
{
    for (int i = 0; i < NBUILTIN; i++) {
        if (strcmp(BUILTIN[i].kind, "flow")) {
            continue;
        }
        parse_builtin(BUILTIN[i].text, out);
        if (out->n && (out->occ & occasion)) {
            return;
        }
    }
    wz_flow_default(out);
}

bool wz_tour_builtin(const char *name, WzFlow *out)
{
    const char *t = builtin_text("tour", name);
    parse_builtin(t, out);
    return t && out->n > 0;
}

int wz_tour_builtin_count(void)
{
    int n = 0;
    for (int i = 0; i < NBUILTIN; i++) {
        n += !strcmp(BUILTIN[i].kind, "tour");
    }
    return n;
}

const char *wz_tour_builtin_name(int i)
{
    for (int k = 0; k < NBUILTIN; k++) {
        if (!strcmp(BUILTIN[k].kind, "tour") && i-- == 0) {
            return BUILTIN[k].name;
        }
    }
    return "";
}

namespace {
struct LoadOne {
    int (*load)(char *buf, int cap);
};
int load_one(void *ctx, const char *, char *buf, int cap) { return ((LoadOne *)ctx)->load(buf, cap); }
}  // namespace

int wz_flow_read(int (*load)(char *buf, int cap), WzFlow *out, char *why, int whylen)
{
    LoadOne l = { load };
    return tour_read(load ? load_one : 0, &l, WZ_FLOW_PATH, wz_host_app(), out, why, whylen);
}

int wz_flow_pick(int (*load)(void *ctx, const char *path, char *buf, int cap), void *ctx, int occasion, WzFlow *out, const char **from, char *why, int whylen)
{
    const char *const FILES[] = { WZ_FLOW_PATH, WZ_UPDATE_PATH };
    why[0] = 0;
    *from = "";
    for (unsigned i = 0; i < sizeof(FILES) / sizeof(FILES[0]); i++) {
        char w[120];
        int r = tour_read(load, ctx, FILES[i], wz_host_app(), out, w, sizeof(w));
        if (r == TFR_FILE && (out->occ & occasion)) {
            *from = FILES[i];
            return WZF_FILE;
        }
        if ((r == TFR_BROKEN || r == TFR_NOMEM) && !why[0]) {
            const char *slash = strrchr(FILES[i], '/');
            snprintf(why, whylen, "%s %s", slash ? slash + 1 : FILES[i], w);     // the first broken file is named; the next is tried
        }
    }
    wz_flow_builtin(occasion, out);
    return why[0] ? WZF_BROKEN : WZF_NONE;
}

bool wz_tour_load(int (*load)(void *ctx, const char *path, char *buf, int cap), void *ctx, const char *name, WzFlow *out, char *why, int whylen)
{
    char path[64];
    setloc_tour_path(name, path, sizeof(path));
    why[0] = 0;
    char w[120];
    int r = load ? tour_read(load, ctx, path, wz_host_app(), out, w, sizeof(w)) : TFR_NONE;
    if (r == TFR_FILE) {
        return true;
    }
    if (r == TFR_BROKEN || r == TFR_NOMEM) {
        snprintf(why, whylen, "tours/%s.toml %s", name, w);
    }
    if (wz_tour_builtin(name, out)) {
        return true;
    }
    if (!why[0]) {
        snprintf(why, whylen, "no tour %s", name);
    }
    return false;
}

// ---- a core's .cfg -------------------------------------------------------------------------------------------------------------------
namespace {

// One line of the text: [a, b) without its newline; *next the start of the next line.
bool line_at(const char *t, int n, int at, int *b, int *next)
{
    if (at >= n) {
        return false;
    }
    int e = at;
    while (e < n && t[e] != '\n') {
        e++;
    }
    *b = e;
    *next = e < n ? e + 1 : e;
    return true;
}

// "[name]" on the line (spaces around ignored): its name compared with store.
bool is_section(const char *t, int a, int b, const char *store, bool *any)
{
    while (a < b && (t[a] == ' ' || t[a] == '\t')) {
        a++;
    }
    while (b > a && (t[b - 1] == ' ' || t[b - 1] == '\t' || t[b - 1] == '\r')) {
        b--;
    }
    *any = b - a >= 2 && t[a] == '[' && t[b - 1] == ']';
    if (!*any) {
        return false;
    }
    char nm[96];
    int l = b - a - 2;
    if (l >= (int)sizeof(nm)) {
        return false;
    }
    memcpy(nm, t + a + 1, (size_t)l);
    nm[l] = 0;
    return cfgfile_label_equal(nm, store);
}

// "key=value" on the line with this key: true and where the value starts.
bool is_item(const char *t, int a, int b, const char *key, int *vstart)
{
    const char *eq = (const char *)memchr(t + a, '=', (size_t)(b - a));
    if (!eq || t[a] == '#' || t[a] == ';') {
        return false;
    }
    char k[128];
    int l = (int)(eq - (t + a));
    if (l >= (int)sizeof(k)) {
        return false;
    }
    memcpy(k, t + a, (size_t)l);
    k[l] = 0;
    *vstart = (int)(eq - t) + 1;
    return cfgfile_label_equal(k, key);
}

}  // namespace

bool wz_cfg_get(const char *in, int n, const char *store, const char *key, char *out, int cap)
{
    bool in_store = false;
    int at = 0, b, next;
    while (line_at(in, n, at, &b, &next)) {
        bool any;
        bool sec = is_section(in, at, b, store, &any);
        if (any) {
            in_store = sec;
        }
        int vs;
        if (in_store && !any && is_item(in, at, b, key, &vs)) {
            while (vs < b && (in[vs] == ' ' || in[vs] == '\t')) {
                vs++;
            }
            int e = b;
            while (e > vs && (in[e - 1] == ' ' || in[e - 1] == '\t' || in[e - 1] == '\r')) {
                e--;
            }
            int l = e - vs < cap - 1 ? e - vs : cap - 1;
            memcpy(out, in + vs, (size_t)l);
            out[l] = 0;
            return true;
        }
        at = next;
    }
    return false;
}

namespace {

// The whole file into buf (at most cap - 1 bytes, 0-terminated): its length, 0 when it is not there, -1 on a read error or when it does not fit.
int load(FoFs &fs, const char *path, char *buf, int cap)
{
    FoStat st;
    buf[0] = 0;
    if (!fs.stat(path, &st)) {
        return 0;
    }
    if (st.dir || st.size >= (uint64_t)cap) {
        return -1;
    }
    void *h = fs.open_read(path);
    if (!h) {
        return -1;
    }
    int n = 0, got;
    while (n < cap - 1 && (got = fs.read(h, buf + n, (uint32_t)(cap - 1 - n))) > 0) {
        n += got;
    }
    bool ok = fs.close(h) && got >= 0;
    buf[n] = 0;
    return ok ? n : -1;
}

}  // namespace

bool wz_cfg_read(FoFs &fs, const char *cor_path, const char *store, const char *key, char *out, int cap)
{
    char cfg[CM_PATH + 64];
    out[0] = 0;
    if (!corefolder_cfg(cor_path, cfg, sizeof(cfg))) {
        return false;
    }
    char *buf = (char *)malloc(WZ_CFG_MAX);       // the read buffer exists only for this call (T294 RAM: nothing of the wizard is static but its state)
    if (!buf) {
        return false;
    }
    int n = load(fs, cfg, buf, WZ_CFG_MAX);
    bool ok = n > 0 && wz_cfg_get(buf, n, store, key, out, cap);
    free(buf);
    return ok;
}

// ---- the core folders ----------------------------------------------------------------------------------------------------------------------
namespace {
const char *const SUBS[] = { 0, "roms", "saves", "configs" };

bool sub_path(const char *cor_path, int i, char *out, int cap)
{
    return i == 0 ? corefolder_dir(cor_path, out, cap) : corefolder_sub(cor_path, SUBS[i], out, cap);
}
}  // namespace

bool wz_folder_missing(FoFs &fs, const char *cor_path)
{
    for (int i = 0; i < 4; i++) {
        char p[CM_PATH + 16];
        FoStat st;
        if (!sub_path(cor_path, i, p, sizeof(p)) || !fs.stat(p, &st) || !st.dir) {
            return true;
        }
    }
    return false;
}

bool wz_folder_make(FoFs &fs, const char *cor_path, char *failed, int fcap)
{
    failed[0] = 0;
    for (int i = 0; i < 4; i++) {
        char p[CM_PATH + 16];
        FoStat st;
        if (!sub_path(cor_path, i, p, sizeof(p))) {
            snprintf(failed, fcap, "%s", cor_path);
            return false;
        }
        if (fs.stat(p, &st) && st.dir) {
            continue;                                              // what exists stays
        }
        if (!fs.make_dir(p)) {
            snprintf(failed, fcap, "%s", p);
            return false;
        }
    }
    return true;
}

// ---- the cores -----------------------------------------------------------------------------------------------------------------------------
int wz_cores(CmFs &fs, WzCore *out, int max, int *found)
{
    int n = 0, total = 0;
    CmEntry *media = (CmEntry *)malloc(sizeof(CmEntry) * (8 + CM_DIR));   // review S3: only for this call (about 19 KB as a static)
    CmEntry *ents = media + 8;
    if (found) {
        *found = 0;
    }
    if (!media) {
        return 0;
    }
    int nm = fs.list("/", media, 8);
    for (int i = 0; i < nm; i++) {
        if (!media[i].dir || !strcasecmp(media[i].name, "flash")) {
            continue;                                              // the flash: Gideon's firmware keeps its files there (as cm_scan)
        }
        char dirs[2][CM_PATH];
        const int nd = cm_cores_dirs(fs, media[i].name, dirs);
        for (int d = 0; d < nd; d++) {
            const char *dir = dirs[d];
            char pre[SETLOC_FOLDER_MAX];
            cm_cores_pre(media[i].name, dir, pre, sizeof(pre));
            int ne = fs.list(dir, ents, CM_DIR);
            for (int k = 0; k < ne; k++) {
                size_t l = strlen(ents[k].name);
                if (ents[k].dir || l <= 4 || strcasecmp(ents[k].name + l - 4, ".cor")) {
                    continue;
                }
                total++;
                if (n < max) {
                    snprintf(out[n].medium, sizeof(out[n].medium), "%s", media[i].name);
                    snprintf(out[n].pre, sizeof(out[n].pre), "%s", pre);
                    snprintf(out[n].file, sizeof(out[n].file), "%s", ents[k].name);
                    n++;
                }
            }
        }
    }
    free(media);
    if (found) {
        *found = total;
    }
    return n;
}

void wz_core_path(const WzCore &c, char *out, int cap)
{
    char dir[CM_PATH];
    cm_cores_path(c.medium, c.pre, dir, sizeof(dir));
    snprintf(out, cap, "%s/%s", dir, c.file);
}

// ---- T299 S24: the ROM tour's facts come from the live ROM list ------------------------------------------------------------------------------
int wz_rom_first_missing(const CmRomList &rl)
{
    for (int i = 0; i < rl.n; i++) {
        if (rl.core[i].folder && rl.core[i].need > rl.core[i].have) {          // the list's line of a core without its folder says "no folder yet", not "missing ..."
            return i;
        }
    }
    return -1;
}

// the count of ROM files missing in all cores and the cores that miss some (the list's red numbers); *first: the first of them
static int rom_missing_total(const CmRomList &rl, int *cores, int *first)
{
    int total = 0;
    *cores = 0;
    *first = -1;
    for (int i = 0; i < rl.n; i++) {
        const CmRomCore &c = rl.core[i];
        if (c.need > c.have) {
            total += c.need - c.have;
            if (!(*cores)++) {
                *first = i;
            }
        }
    }
    return total;
}

void wz_rom_text(const char *in, const CmRomList &rl, char *out, int cap)
{
    const int fm = wz_rom_first_missing(rl);
    bool nofolder = false, needfolder = false, unknown = false;            // unknown (T318): a core whose ROMs cannot be checked; nofolder: a line says "no folder yet"; needfolder: such a core misses ROM files
    for (int i = 0; i < rl.n; i++) {
        nofolder = nofolder || !rl.core[i].folder;
        unknown = unknown || !rl.core[i].known;
        needfolder = needfolder || (!rl.core[i].folder && rl.core[i].need > rl.core[i].have);
    }
    if (fm < 0 && (strstr(in, "$romcore") || strstr(in, "$rommissing"))) {
        // S25: nothing to name, nothing to mark; S14: a core whose line says "no folder yet" has no `missing` part on the screen either
        snprintf(out, cap, "%s%s", needfolder ? "No core with a folder misses a ROM file now. Make the folder of a core marked \"no folder yet\" first."
                                            : "No core misses a ROM file now.", unknown ? " A core marked ? is not checked." : "");
        return;
    }
    char name[56] = "", miss[CM_MISS_TEXT + 1] = "", dir[CM_PATH] = "the core's roms/ folder";
    if (fm >= 0) {
        const CmRomCore &c = rl.core[fm];
        snprintf(name, sizeof(name), "%s", c.name[0] ? c.name : c.file);
        cm_miss_text(c.missing, miss, sizeof(miss), -1);                  // one name per ROM, "(or another name)" where it takes more: no cut at random (D14)
        char base[56];
        snprintf(base, sizeof(base), "%s", c.file);
        const size_t bl = strlen(base);
        if (bl > 4) {
            base[bl - 4] = 0;                                                 // "c128.cor" -> "c128": the folder beside the .cor
        }
        char cdir[CM_PATH];
        cm_cores_path(c.medium, c.pre, cdir, sizeof(cdir));
        snprintf(dir, sizeof(dir), "%s/%s/roms/", cdir, base);
    }
    // $romcount: the live list's red numbers in a sentence that leads the page (the update flow); $romnofolder: the line's own words, only when a line says them
    char count[96], nof[64] = "", other[64] = "";
    int ncores, first;
    const int total = rom_missing_total(rl, &ncores, &first);
    if (!total) {
        snprintf(count, sizeof(count), "%s", unknown ? "No ROM file is missing (a core marked ? is not checked)." : "No ROM file is missing.");
    } else if (ncores == 1) {
        const CmRomCore &c = rl.core[first];
        snprintf(count, sizeof(count), "%d ROM file%s missing for %s.", total, total == 1 ? " is" : "s are", c.name[0] ? c.name : c.file);
    } else {
        snprintf(count, sizeof(count), "%d ROM files are missing for %d cores.", total, ncores);
    }
    if (strstr(miss, "(or another name)")) {
        snprintf(other, sizeof(other), "A file also works under its other names.");           // $romother: only where a line says "(or another name)"
    }
    if (nofolder) {
        snprintf(nof, sizeof(nof), "\"no folder yet\": its folder is not on the card yet.");
    }
    int o = 0;
    for (const char *p = in; *p && o < cap - 1;) {
        const char *with = !strncmp(p, "$romcore", 8) ? name : !strncmp(p, "$rommissing", 11) ? miss : !strncmp(p, "$romdir", 7) ? dir
                         : !strncmp(p, "$romcount", 9) ? count : !strncmp(p, "$romnofolder", 12) ? nof : !strncmp(p, "$romother", 9) ? other : 0;
        if (with) {
            const int tl = with == name ? 8 : with == miss ? 11 : with == dir ? 7 : with == count ? 9 : with == nof ? 12 : 9;
            o += snprintf(out + o, cap - o, "%s", with);
            p += tl;
            if (o >= cap) {
                o = cap - 1;
            }
            continue;
        }
        out[o++] = *p++;
    }
    while (o > 0 && out[o - 1] == '\n') {
        o--;                                                                  // a line that held only an empty token leaves no blank line
    }
    out[o] = 0;
}
