#include "host_core_webcfg.h"
#include "host_core_webcset.h"
#include "host_core_setov.h"
#include "host_core.h"
#include "host_core_cfgov.h"
#include "hostfs.h"
#include "corefolder.h"
#include "cor.h"
#include "cfw.h"
#include "cfgfile.h"
#include "cfgswap.h"
#include "svcjson.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define CFG_FILE_MAX (48 * 1024)

namespace {
char *read_text(const char *path, int *len, int extra) { return cfgswap_read(hostfs_fo(), path, len, extra, CFG_FILE_MAX); }
bool write_swap(const char *path, const char *text, int len) { return cfgswap_write(hostfs_fo(), path, text, len); }

uint8_t *read_record(const char *cor_path, uint32_t *n)
{
    FileSource src(cor_path);
    if (!src.ok()) {
        return 0;
    }
    CorInfo ci;
    const cor_result_t r = cor_probe(src, ci);
    if ((r != COR_ERR_LARGE && r != COR_ERR_PARTIAL) || ci.size[COR_PART_DESC] == 0 || ci.size[COR_PART_DESC] > DESCREC_MAX_SIZE) {
        return 0;
    }
    uint8_t *rec = (uint8_t *)malloc(ci.size[COR_PART_DESC]);
    if (rec && !src.read(ci.off[COR_PART_DESC], rec, ci.size[COR_PART_DESC])) {
        free(rec);
        rec = 0;
    }
    *n = ci.size[COR_PART_DESC];
    return rec;
}

bool is_firmware(const char *cor_path) { return cfw_is_name(cor_path); }

// the file of a config of this core; legacy: a media set (<name>.mnt), no settings in it
bool target_file(const char *cor_path, const char *config, const ConfigList &l, char *out, int cap, bool *legacy)
{
    *legacy = false;
    if (!config[0]) {
        return corefolder_cfg(cor_path, out, cap);
    }
    const int at = configlist_find(&l, config);
    char dir[200];
    if (at < 0 || !config_core_dir(cor_path, dir, sizeof(dir))) {
        return false;
    }
    *legacy = l.legacy[at];
    return config_file_path(dir, config, *legacy, out, cap);
}

// Every boot menu entry of this core whose default is `from` takes `to` ("" clears it): the file of the config was renamed or deleted (the overlay's own follow_default, without its state).
void follow(const char *dir, const char *from, const char *to)
{
    const BootCfg &c = hc_cfg();
    for (int i = 0; i < c.n; i++) {
        char d[200];
        if (c.e[i].defcfg[0] && !strcmp(c.e[i].defcfg, from) && config_core_dir(c.e[i].path, d, sizeof(d)) && !strcmp(d, dir)) {
            hc_entry_defcfg(i, to);
        }
    }
    const int li = bootcfg_last_index(&c);
    char d[200];
    if (li >= 0 && config_core_dir(c.e[li].path, d, sizeof(d)) && !strcmp(d, dir)) {
        hc_last_follow(from, to);
    }
}

}

static int so_write(const char *cor, int entry, const char *key, const char *value, const char *config, const char **why)
{
    return hc_web_cfg_op(HWC_SET, cor, entry, key, value, config, why);
}

static bool open_settings(const char *cor_path, const char *title, int entry, const char *config, const char **why)
{
    *why = "";
    static ConfigList l;
    char dir[200];
    if (is_firmware(cor_path)) {
        *why = "A firmware file has no settings here.";
        return false;
    }
    if (!hc_cfgov_names(cor_path, &l, dir, sizeof(dir))) {
        *why = "This core file has no folder of its own.";
        return false;
    }
    uint32_t rn = 0;
    uint8_t *rec = read_record(cor_path, &rn);
    if (!rec) {
        *why = "This core file carries no description of its settings.";
        return false;
    }
    DescRecord *d = new DescRecord;
    char w[120];
    if (!d || descrec_parse(rec, rn, d, w, sizeof(w)) != 0) {
        delete d;
        free(rec);
        *why = "The description of this core could not be read.";
        return false;
    }
    char file[300];
    bool legacy = false;
    if (!target_file(cor_path, config, l, file, sizeof(file), &legacy)) {
        delete d;
        free(rec);
        *why = "That config is not there.";
        return false;
    }
    const char *ro = "";
    int n = -1;
    char *text = 0;
    if (legacy) {
        ro = "This config is a set of media only: it holds no settings.";
    } else {
        text = read_text(file, &n, 0);
        if (n == CFGSWAP_LARGE) {
            ro = "The settings file is too large to be edited here.";
        } else if (!text && n != CFGSWAP_ABSENT) {
            ro = "The settings file could not be read.";
        }
    }
    const int ns = d->has_core && d->ncsettings > 0 ? d->ncsettings : 0;
    if (!ns) {
        free(text);
        delete d;
        free(rec);
        *why = "This core describes no settings.";
        return false;
    }
    const bool ok = hc_setov_start(rec, d, text, n >= 0 ? n : 0, ro, cor_path, title, entry, config, so_write, why);
    free(text);
    return ok;
}

int hc_web_cfg_rows(const char *cor_path, const char *config, HcCfgRows *r, const char **why)
{
    static ConfigList l;
    char dir[200], file[300], w[120];
    memset(r, 0, sizeof(*r));
    r->ro = "";
    *why = "This core file has no settings here.";
    if (is_firmware(cor_path) || !hc_cfgov_names(cor_path, &l, dir, sizeof(dir))) {
        return 404;
    }
    bool legacy = false;
    if (!target_file(cor_path, config, l, file, sizeof(file), &legacy)) {
        *why = "That config is not there.";
        return 404;
    }
    uint32_t rn = 0;
    uint8_t *rec = read_record(cor_path, &rn);
    DescRecord *d = rec ? new DescRecord : 0;
    r->rec = rec;
    r->d = d;
    if (!d || descrec_parse(rec, rn, d, w, sizeof(w)) != 0) {
        hc_web_cfg_rows_end(r);
        *why = "This core file carries no description of its settings.";
        return 404;
    }
    int n = 0;
    char *text = legacy ? 0 : read_text(file, &n, 0);
    r->ro = legacy ? "This config is a set of media only: it holds no settings." : !text && n != CFGSWAP_ABSENT ? "The settings file could not be read." : "";
    WebCsetVal *v = d->ncsettings > 0 ? new WebCsetVal[d->ncsettings] : 0;
    r->v = v;
    r->n = v ? webcset_values(*d, text, text ? n : 0, v) : 0;
    free(text);
    if (r->n <= 0) {
        hc_web_cfg_rows_end(r);
        *why = "This core describes no settings.";
        return 404;
    }
    *why = "";
    return 0;
}

void hc_web_cfg_rows_end(HcCfgRows *r)
{
    delete[] (WebCsetVal *)r->v;
    delete (DescRecord *)r->d;
    free(r->rec);
    r->v = r->d = r->rec = 0;
    r->n = 0;
}

bool hc_web_cfg_put(const HcCfgRows &r, int i, char *out, int cap, int *p)
{
    const Setting &s = ((const DescRecord *)r.d)->csettings[i];
    char t[120];
    webcset_show(s, ((const WebCsetVal *)r.v)[i], t, sizeof(t));
    if (!json_put(out, cap, p, "{\"name\":") || !json_put_string(out, cap, p, s.key ? s.key : "") || !json_put(out, cap, p, ",\"value\":") || !json_put_string(out, cap, p, t)) {
        return false;
    }
    if (s.label && (!json_put(out, cap, p, ",\"title\":") || !json_put_string(out, cap, p, s.label))) {
        return false;
    }
    if (!s.kind) {
        for (int k = 0; k < s.nvalues; k++) {
            if (!json_put(out, cap, p, k ? "," : ",\"choices\":[") || !json_put_string(out, cap, p, s.values[k])) {
                return false;
            }
        }
        if (s.nvalues > 0 && !json_put(out, cap, p, "]")) {
            return false;
        }
    }
    return json_put(out, cap, p, ",\"note\":") && json_put_string(out, cap, p, webcset_note(s, r.ro)) && json_put(out, cap, p, "}");
}

bool hc_web_cfg_value(const HcCfgRows &r, const char *key, char *out, int cap)
{
    const DescRecord &d = *(const DescRecord *)r.d;
    for (int i = 0; i < r.n; i++) {
        if (d.csettings[i].key && !strcmp(d.csettings[i].key, key)) {
            webcset_show(d.csettings[i], ((const WebCsetVal *)r.v)[i], out, cap);
            return true;
        }
    }
    return false;
}

// Where the settings were opened from: the config list of the core (its state at that moment), so that closing them returns to it, on the board and in the page.
static struct {
    bool valid, browse;
    int entry, cur;
    char path[200], title[96];
} g_back;

void hc_web_cfg_back(void)
{
    if (!g_back.valid) {
        return;
    }
    g_back.valid = false;
    if (hc_cfgov_open(g_back.path, g_back.title, g_back.entry, g_back.browse)) {
        for (int i = 0; i < g_back.cur; i++) {
            hc_cfgov_move(1);
        }
    }
}

void hc_web_cfg_settle(const char *cor_path)
{
    char file[300];
    if (!is_firmware(cor_path) && corefolder_cfg(cor_path, file, sizeof(file))) {
        cfgswap_settle(hostfs_fo(), file);
    }
}

int hc_web_cfg_op(int op, const char *cor_path, int entry, const char *a, const char *b, const char *c, const char **why)
{
    *why = "";
    if (op == HWC_EDIT) {                                                  // the page opens the settings overlay of the core (the config overlay closes: one overlay at a time)
        g_back.valid = false;
        if (hc_cfgov_is_open()) {
            const HcCfgOv &o = hc_cfgov();
            g_back.valid = true;
            g_back.browse = o.browse;
            g_back.entry = o.entry;
            g_back.cur = o.cur;
            snprintf(g_back.path, sizeof(g_back.path), "%s", o.path);
            snprintf(g_back.title, sizeof(g_back.title), "%s", o.title);
            hc_cfgov_close();
        }
        if (!open_settings(cor_path, a, entry, c, why)) {
            hc_web_cfg_back();
            return 404;
        }
        return 0;
    }
    if (op == HWC_EDITTEXT) {
        return hc_setov_text_commit(a, why);
    }
    static ConfigList l;
    char dir[200];
    if (is_firmware(cor_path) || !hc_cfgov_names(cor_path, &l, dir, sizeof(dir))) {
        *why = "This core file has no configs.";
        return 404;
    }
    if (op == HWC_SET) {
        char file[300];
        bool legacy;
        if (!target_file(cor_path, c, l, file, sizeof(file), &legacy)) {
            *why = "That config is not there.";
            return 404;
        }
        if (legacy) {
            *why = "This config is a set of media only: it holds no settings.";
            return 403;
        }
        uint32_t rn = 0;
        uint8_t *rec = read_record(cor_path, &rn);
        DescRecord *d = rec ? new DescRecord : 0;
        char w[120];
        if (!d || descrec_parse(rec, rn, d, w, sizeof(w)) != 0) {
            delete d;
            free(rec);
            *why = "The description of this core could not be read.";
            return 404;
        }
        int n = 0;
        char *text = read_text(file, &n, 256);
        int st = 0;
        if (!text && n == CFGSWAP_ABSENT && !c[0]) {                                 // the core has no saved settings yet: the first one makes the file
            text = (char *)calloc(1, 257);
            n = 0;
        }
        if (!text) {
            *why = n == CFGSWAP_LARGE ? "The settings file is too large to be edited here." : n == CFGSWAP_ABSENT ? "That config is not there." : "The settings file could not be read.";
            st = n == CFGSWAP_ABSENT ? 404 : 500;
        } else {
            struct Sz { static int room(int len) { return len + 256; } };
            st = webcset_set(*d, text, &n, Sz::room(n), a, b, why);
            if (!st) {
                char fdir[300];
                snprintf(fdir, sizeof(fdir), "%s", file);
                char *sl = strrchr(fdir, '/');
                if (sl) {
                    *sl = 0;
                    hostfs_fo()->make_dir(fdir);
                }
                if (!write_swap(file, text, n)) {
                    *why = "The file could not be written (the medium is read only, full or removed).";
                    st = 500;
                }
            }
        }
        free(text);
        delete d;
        free(rec);
        return st;
    }
    if (op == HWC_AUTO) {
        if (entry < 0) {
            *why = "Add the core to the boot menu first; then it can have an auto config.";
            return 409;
        }
        if (a[0] && configlist_find(&l, a) < 0) {
            *why = "That config is not there.";
            return 404;
        }
        const int r = hc_entry_defcfg(entry, a);
        if (r == HCR_REFUSED) {
            *why = "That name cannot be the auto config.";
            return 403;
        }
        if (r == HCR_SAVE_FAILED) {
            *why = "The boot menu could not be written.";
            return 500;
        }
        return 0;
    }
    if (op == HWC_CREATE) {
        const char *bad = config_name_patch(a) ? "A config name cannot be @<file>.txp (a patch)." : config_name_why(a);
        if (bad[0]) {
            *why = bad;
            return 400;
        }
        if (configlist_find(&l, a) >= 0) {
            *why = "A config of that name exists.";
            return 409;
        }
        if (l.n >= CONFIGS_MAX || l.more) {
            *why = "A core has at most 64 configs. Delete one first.";
            return 409;
        }
        char from[300], to[300];
        bool legacy;
        if (!target_file(cor_path, b, l, from, sizeof(from), &legacy)) {
            *why = b[0] ? "The config to copy is not there." : "This core has no folder of its own.";
            return 404;
        }
        int n = 0;
        char *text = read_text(from, &n, 0);
        if (!text) {
            *why = n == CFGSWAP_ABSENT ? (b[0] ? "The config to copy is not there." : "This core has no saved settings yet. Run it once and change a setting, or save a config on its Home page.") : "The settings file could not be read.";
            return n == CFGSWAP_ABSENT ? 404 : 500;
        }
        char cdir[260];
        int st = 0;
        if (!config_dir_path(dir, false, cdir, sizeof(cdir)) || !config_file_path(dir, a, false, to, sizeof(to))) {
            st = 400;
            *why = "That name does not fit.";
        } else {
            // the list above is empty after a read that failed, so it does not say that the name is free: the folder has to (cfgswap.h)
            const int is_free = cfgswap_free(hostfs_fo(), to);
            if (!is_free) {
                st = 409;
                *why = "A config of that name exists.";
            } else if (is_free < 0) {
                st = 500;
                *why = "The configs of this core could not be read, so nothing was written. Try again.";
            } else {
                hostfs_fo()->make_dir(cdir);
                if (!write_swap(to, text, n)) {
                    st = 500;
                    *why = "The config could not be written (the medium is read only, full or removed).";
                }
            }
        }
        free(text);
        hc_cfgov_forget();
        return st;
    }
    const int k = configlist_find(&l, a);
    if (k < 0) {
        *why = "That config is not there.";
        return 404;
    }
    char from[300];
    config_file_path(dir, l.name[k], l.legacy[k], from, sizeof(from));
    FoFs *fo = hostfs_fo();
    if (op == HWC_RENAME) {
        const char *bad = config_name_patch(b) ? "A config name cannot be @<file>.txp (a patch)." : config_name_why(b);
        if (bad[0]) {
            *why = bad;
            return 400;
        }
        if (!strcmp(a, b)) {
            return 0;
        }
        const int clash = configlist_find(&l, b);
        if (clash >= 0 && strcasecmp(a, b)) {
            *why = "A config of that name exists.";
            return 409;
        }
        char to[300];
        config_file_path(dir, b, l.legacy[k], to, sizeof(to));
        if (!fo->rename(from, to)) {
            *why = "The file could not be renamed.";
            return 500;
        }
        char old[CONFIG_NAME_MAX + 1], lf[300];
        snprintf(old, sizeof(old), "%s", l.name[k]);
        if (!l.legacy[k] && config_file_path(dir, old, true, lf, sizeof(lf))) {
            fo->remove(lf);
        }
        follow(dir, old, b);
    } else if (op == HWC_DELETE) {
        char old[CONFIG_NAME_MAX + 1], lf[300];
        snprintf(old, sizeof(old), "%s", l.name[k]);
        if (!fo->remove(from)) {
            *why = "The file could not be deleted.";
            return 500;
        }
        if (!l.legacy[k] && config_file_path(dir, old, true, lf, sizeof(lf))) {
            fo->remove(lf);
        }
        follow(dir, old, "");
    }
    hc_cfgov_forget();
    return 0;
}
