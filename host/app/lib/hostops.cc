#include "hostops.h"
#include "hostdomain.h"
#include "hostlists.h"
#include "host_core.h"
#include "host_core_ui.h"
#include "host_core_cfgov.h"
#include "host_core_nav.h"
#include "host_core_fh.h"
#include "host_core_dl.h"
#include "host_core_flow_fileops.h"
#include "host_core_flow_wifi.h"
#include "mediaui.h"
#include "mediaglue.h"
#include "webapi.h"
#include "webfile.h"
#include "svc.h"
#include <stdio.h>
#include <string.h>

FoFs *hostfs_fo(void);                      // hostfs.h pulls the file layer

#define SAY(o, ...) snprintf((o).msg, (size_t)(o).msglen, __VA_ARGS__)

static int gone(OpOut &o)
{
    SAY(o, "That entry is not in the boot menu any more. Read the list menu again.");
    return OPE_NOT_FOUND;
}

static int asks(OpOut &o)                   // the reply when nobody can be asked; else the question is the reply (hostapi_op_confirmed)
{
    SAY(o, "This asks at the board first, and the board cannot ask now.");
    return OPE_BUSY;
}

// The job that the screen just began; without one its note says why not.
static int started(OpOut &o, const char *what, const char *arg)
{
    if (!hostapi_flow_running()) {
        SAY(o, "Not started: %s", hc_nav().note[0] ? hc_nav().note : "the screen is busy.");
        return OPE_BUSY;
    }
    const char *nm = arg[0] == '/' ? strrchr(arg, '/') : 0;            // of a path the file's name; an access point may have a slash in its name
    SAY(o, "%s %s", what, nm && nm[1] ? nm + 1 : arg);
    return OPE_OK;
}

static int op_start(CoreCtx *, const OpArgs &a, OpOut &o)
{
    const int i = webapi_find(&hc_cfg(), a.s(0));
    if (i < 0) {
        return gone(o);
    }
    if (!hc_startable(i)) {
        SAY(o, "That entry cannot be started.");
        return OPE_FAILED;
    }
    const char *path = hc_cfg().e[i].path, *cfg = a.s(1);
    if (cfg[0]) {
        const char *why = config_name_why(cfg);
        if (why[0]) {
            SAY(o, "%s", why);
            return OPE_ARG;
        }
        if (!hc_cfgov_exists(path, cfg)) {
            SAY(o, "That entry has no config of that name.");
            return OPE_NOT_FOUND;
        }
    }
    hc_ui_web_config(path, cfg);
    const int r = hostapi_action("web.start", i, o.msg, o.msglen);
    if (r != UR_TAKEN) {
        hc_ui_web_config("", "");
        return hostops_ope(r);
    }
    SAY(o, "Starting %s", hc_cfg().e[i].name);
    return OPE_OK;
}

static int op_default(CoreCtx *, const OpArgs &a, OpOut &o)
{
    const int i = webapi_find(&hc_cfg(), a.s(0));
    if (i < 0) {
        return gone(o);
    }
    const int r = hc_entry_default(i);
    hc_ui_cfg_after(r);
    hc_ui_changed();
    if (r != HCR_OK) {
        SAY(o, "The boot menu could not be written.");
        return OPE_IO;
    }
    SAY(o, "%s is the auto core.", hc_cfg().e[i].name);
    return OPE_OK;
}

static int op_move(CoreCtx *, const OpArgs &a, OpOut &o)
{
    const int i = webapi_find(&hc_cfg(), a.s(0));
    if (i < 0) {
        return gone(o);
    }
    if (!hc_ui_entry_move_to(i, a.i(1))) {
        SAY(o, "to is a place in the menu, 0 to %d", hc_cfg().n - 1);
        return OPE_ARG;
    }
    hc_ui_changed();
    SAY(o, "%s moved.", hc_cfg().e[a.i(1)].name);
    return OPE_OK;
}

static int op_add(CoreCtx *, const OpArgs &a, OpOut &o)
{
    const int r = hostapi_add(a.s(0), o.msg, o.msglen);
    return r == UR_TAKEN ? started(o, "Adding", a.s(0)) : hostops_ope(r);
}

static int op_remove(CoreCtx *, const OpArgs &a, OpOut &o)
{
    const int i = webapi_find(&hc_cfg(), a.s(0));
    if (i < 0) {
        return gone(o);
    }
    char q[120];
    snprintf(q, sizeof(q), "Remove %s from the boot menu?", hc_cfg().e[i].name);
    if (!hostapi_op_confirmed("Remove from the menu", q)) {
        return asks(o);
    }
    SAY(o, "%s removed from the boot menu. The file stays.", hc_cfg().e[i].name);
    hc_ui_entry_remove_run(i);
    hc_ui_changed();
    return OPE_OK;
}

static int op_update(CoreCtx *, const OpArgs &a, OpOut &o)
{
    char np[220];
    const char *why = "";
    const int st = hostapi_update_check(a.s(0), np, sizeof(np), &why);
    if (st) {
        SAY(o, "%s", why[0] ? why : "A path is needed.");
        return st == 400 ? OPE_ARG : st == 404 ? OPE_NOT_FOUND : OPE_FAILED;
    }
    if (!hc_ui_env().flow) {
        return asks(o);
    }
    hc_note_clear();
    hc_ui_env().flow(hc_ui_env().ctx, HUF_UPDATE, np, 0);
    return started(o, "Installing", np);
}

static int op_roms(CoreCtx *, const OpArgs &a, OpOut &o)
{
    char probe[240], np[240];
    const char *why = "";
    snprintf(probe, sizeof(probe), "%s/x", a.s(0));              // webfile_check takes no drive: a name in it stands for the folder
    const int st = strlen(a.s(0)) < 200 ? webfile_check(probe, np, sizeof(np), &why) : 400;
    if (st) {
        SAY(o, "%s", why[0] ? why : "That is not a folder of a drive.");
        return st == 400 ? OPE_ARG : OPE_FAILED;
    }
    *strrchr(np, '/') = 0;
    FoStat fst;
    if (strchr(np + 1, '/') && (!hostfs_fo()->stat(np, &fst) || !fst.dir)) {
        SAY(o, "That folder is not there.");
        return OPE_NOT_FOUND;
    }
    if (!hc_ui_env().flow) {
        return asks(o);
    }
    hc_note_clear();
    hc_ui_env().flow(hc_ui_env().ctx, HUF_ROMS, np, 0);
    return started(o, "Looking for ROMs in", np);
}

static int op_setting(CoreCtx *, const OpArgs &a, OpOut &o)
{
    o.msg[0] = 0;
    const int r = hostapi_setting_set(a.s(0), a.s(1), o.msg, o.msglen);
    if (r == UR_TAKEN) {
        SAY(o, "Set.");
    }
    return hostops_ope(r);
}

static int op_report(CoreCtx *, const OpArgs &, OpOut &o) { return hc_ui_report_write(o.msg, o.msglen) ? OPE_OK : OPE_IO; }

static int op_power_cycle(CoreCtx *, const OpArgs &, OpOut &o)
{
    if (!hostapi_op_confirmed("Power cycle", "Switch the board off and on again?")) {
        return asks(o);
    }
    const char *why = "not on this screen";
    if (!hc_ui_env().power || !hc_ui_env().power(hc_ui_env().ctx, false, &why)) {
        SAY(o, "Not switched off: %s", why);
        return OPE_FAILED;
    }
    SAY(o, "The board is switched off and on now.");
    return OPE_OK;
}

// A path of a drive: webfile_check's rules, and the file is there
static int file_arg(const char *path, char *np, int cap, OpOut &o)
{
    const char *why = "";
    FoStat st;
    if (webfile_check(path, np, cap, &why)) {
        SAY(o, "%s", why[0] ? why : "That is not a file of a drive.");
        return OPE_ARG;
    }
    if (!hostfs_fo()->stat(np, &st) || st.dir) {
        SAY(o, "That file is not there.");
        return OPE_NOT_FOUND;
    }
    return OPE_OK;
}

static int copy_or_move(bool move, const OpArgs &a, OpOut &o)
{
    char from[240], to[240], t[300];
    int r = file_arg(a.s(0), from, sizeof(from), o);
    if (r != OPE_OK) {
        return r;
    }
    const char *tp = a.s(1), *why = "";
    const size_t n = strlen(tp);
    FoStat st;
    const bool folder = tp[0] == '/' && (tp[n - 1] == '/' || !strchr(tp + 1, '/') || (hostfs_fo()->stat(tp, &st) && st.dir));      // into it, under the same name
    snprintf(t, sizeof(t), "%s%s%s", tp, folder && tp[n - 1] != '/' ? "/" : "", folder ? strrchr(from, '/') + 1 : "");
    if (webfile_check(t, to, sizeof(to), &why)) {
        SAY(o, "%s", why[0] ? why : "The target is a full path on a drive.");
        return OPE_ARG;
    }
    if (!hc_ui_env().flow) {
        return asks(o);
    }
    bool gone = false;
    char w[160];
    why = hc_fo_paths(move, from, to, w, sizeof(w), &gone);
    if (why) {
        SAY(o, "%s", why);
        return gone ? OPE_NOT_FOUND : OPE_FAILED;
    }
    hc_note_clear();
    hc_ui_env().flow(hc_ui_env().ctx, HUF_FILES, from, 0);
    return started(o, move ? "Moving" : "Copying", from);
}

static int op_copy(CoreCtx *, const OpArgs &a, OpOut &o) { return copy_or_move(false, a, o); }
static int op_file_move(CoreCtx *, const OpArgs &a, OpOut &o) { return copy_or_move(true, a, o); }

static int op_delete(CoreCtx *, const OpArgs &a, OpOut &o)
{
    char dir[240], path[240];
    const char *why = "";
    FoStat st;
    if (webfile_check(a.s(0), dir, sizeof(dir), &why)) {
        SAY(o, "%s", why[0] ? why : "That is not a file or folder of a drive.");
        return OPE_ARG;
    }
    if (!hostfs_fo()->stat(dir, &st)) {
        SAY(o, "That file is not there.");
        return OPE_NOT_FOUND;
    }
    char *name = strrchr(dir, '/');
    *name++ = 0;
    const HcFoRow row = { true, dir, name, st.dir };
    if (hc_fo_delete_check(row, path, sizeof(path), &why)) {
        SAY(o, "%s", why);
        return OPE_FAILED;
    }
    int idx[1];
    char q[200];
    const int l = (int)strlen(name);
    snprintf(q, sizeof(q), "%sDelete %s%s?", !st.dir && fo_boot_refs(hc_cfg(), path, idx, 1) ? "The boot menu uses this file. " : "", l > 130 ? "..." : "", l > 130 ? name + l - 130 : name);
    if (!hc_ui_env().fo || !hostapi_op_confirmed("Delete", q)) {
        return asks(o);
    }
    const bool ok = hc_fo_delete_run(*hc_ui_env().fo, row, path);
    SAY(o, "%s", hc_nav().note);
    return ok ? OPE_OK : OPE_IO;
}

static int op_wifi_join(CoreCtx *, const OpArgs &a, OpOut &o)
{
    const HcUiEnv &e = hc_ui_env();
    if (!e.wifi || !e.job) {
        return asks(o);
    }
    if (!a.s(0)[0]) {
        SAY(o, "The name of the access point is needed.");
        return OPE_ARG;
    }
    wifi_net_status(e.wifi->st);
    if (const char *why = hc_wifi_unavailable(*e.wifi->st)) {
        SAY(o, "%s", why);
        return OPE_FAILED;
    }
    if (e.wifi->st->busy) {
        SAY(o, "The module is busy with the last action");
        return OPE_BUSY;
    }
    e.job(e.ctx, hc_wifi_join_job(*e.wifi, a.s(0), a.s(1)));
    return started(o, "Joining", a.s(0));
}

static int op_install(CoreCtx *, const OpArgs &a, OpOut &o)
{
    if (!hc_ui_env().flow) {
        return asks(o);
    }
    hc_note_clear();
    char m[200];
    if (const int r = hc_dl_install_start(a.s(0), m, sizeof(m))) {
        SAY(o, "%s", m);
        return r == 1 ? OPE_NOT_FOUND : OPE_FAILED;
    }
    return started(o, "Installing", a.s(0));
}

static int op_restore(CoreCtx *, const OpArgs &a, OpOut &o)
{
    char np[240];
    const int r = file_arg(a.s(0), np, sizeof(np), o);
    if (r != OPE_OK) {
        return r;
    }
    if (!hc_ui_env().flow) {
        return asks(o);
    }
    hc_note_clear();
    hc_ui_env().flow(hc_ui_env().ctx, HUF_RESTORE, np, 0);
    return started(o, "Reading", np);
}

static int op_format(CoreCtx *, const OpArgs &a, OpOut &o)
{
    const char *m = a.s(0)[0] == '/' ? a.s(0) + 1 : a.s(0);
    static MediaInfo mi;
    if (!media_info(m, &mi) || !mi.found || !mi.ready) {
        SAY(o, "No medium of that name is in. The list media has the names.");
        return OPE_NOT_FOUND;
    }
    if (!mi.formattable || mi.refuse) {
        SAY(o, "%s is not formatted from here%s%s", m, mi.refuse ? ": " : ".", mi.refuse ? mi.refuse : "");
        return OPE_FAILED;
    }
    if (!hc_ui_env().flow) {
        return asks(o);
    }
    hc_note_clear();
    hc_ui_env().flow(hc_ui_env().ctx, HUF_FORMAT, m, 0);
    if (!hostapi_flow_running()) {
        return started(o, "", "");
    }
    SAY(o, "Format %s: the board asks for its name.", m);
    return OPE_OK;
}

// What F8's rows do after their question (hc_ui_power_run): the note is the result; `job`: a client sees it run
static int board_run(int q, const char *title, const char *text, bool job, OpOut &o)
{
    if (!hostapi_op_confirmed(title, text)) {
        return asks(o);
    }
    const bool own = job && hostapi_flow_begin("flash", title, false);
    hc_note_clear();
    hc_ui_power_run(q);
    const bool ok = hc_nav().note_tone != HCT_BAD;
    if (own) {
        hostapi_flow_end(ok, hc_nav().note);
    }
    SAY(o, "%s", hc_nav().note);
    return ok ? OPE_OK : OPE_FAILED;
}

static int op_power_off(CoreCtx *, const OpArgs &, OpOut &o) { return board_run(HCPW_OFF, "Power off", "Switch the board off?", false, o); }

static bool drive_free(OpOut &o)
{
    if (const char *b = hc_fh_blocked()) {
        SAY(o, "%s", b);
        return false;
    }
    return true;
}

// The drive as it is now, by the check of F8's rows (host_core_ui.cc): why there is nothing to do, or why it cannot run
static int drive_wants(const char *(*check)(int *), OpOut &o)
{
    if (!drive_free(o)) {
        return OPE_BUSY;
    }
    hc_fh_invalidate();
    if (const char *why = check(0)) {
        SAY(o, "%s", why);
        return OPE_FAILED;
    }
    return OPE_OK;
}

static int op_flash_format(CoreCtx *, const OpArgs &, OpOut &o)
{
    return drive_free(o) ? board_run(HCPW_FORMAT, "Format the flash drive", "Format /Flash? Everything on it is erased; nothing is kept.", true, o) : OPE_BUSY;
}

static int op_flash_compact(CoreCtx *, const OpArgs &, OpOut &o)
{
    if (const int r = drive_wants(hc_fh_compact_why, o)) {
        return r;
    }
    char q[120];
    snprintf(q, sizeof(q), "Compact /Flash? The files are backed up first (%s), then written again.", hc_fh_backup_text());
    return board_run(HCPW_COMPACT, "Compact the flash drive", q, true, o);
}

static int op_flash_delcopy(CoreCtx *, const OpArgs &, OpOut &o)
{
    return drive_free(o) ? board_run(HCPW_DELCOPY, "Delete the core copy", "Delete the core copy on /Flash? The next large core start writes it again.", false, o) : OPE_BUSY;
}

static int op_flash_free(CoreCtx *, const OpArgs &, OpOut &o)
{
    if (const int r = drive_wants(hc_fh_free_why, o)) {
        return r;
    }
    if (!hostapi_op_confirmed("Free lost clusters", "Free the lost clusters of /Flash? No file is changed.")) {
        return asks(o);
    }
    return hc_fh_free_lost(o.msg, o.msglen) ? OPE_OK : OPE_FAILED;
}

static const ArgSpec A_ENTRY[] = { ARG_STRING("entry", 15) };
static const ArgSpec A_START[] = { ARG_STRING("entry", 15), ARG_STRING("config", 95) };
static const ArgSpec A_MOVE[] = { ARG_STRING("entry", 15), ARG_INT("to", 0, BOOT_MAX - 1) };
static const ArgSpec A_PATH[] = { ARG_PATH("path") };
static const ArgSpec A_FROM_TO[] = { ARG_PATH("from"), ARG_PATH("to") };
static const ArgSpec A_WIFI[] = { ARG_STRING("ssid", 32), ARG_STRING("key", 64) };
static const ArgSpec A_ID[] = { ARG_STRING("id", 63) };
static const ArgSpec A_MEDIUM[] = { ARG_STRING("medium", 23) };
static const ArgSpec A_SET[] = { ARG_STRING("name", UIC_ID_MAX), ARG_STRING("value", 120) };

static const struct { const char *name; const ArgSpec *args; int n; op_fn fn; } OPS[] = {
    { "menu.start", A_START, 2, op_start },       { "menu.default", A_ENTRY, 1, op_default }, { "menu.move", A_MOVE, 2, op_move },
    { "menu.add", A_PATH, 1, op_add },            { "menu.remove", A_ENTRY, 1, op_remove },   { "firmware.update", A_PATH, 1, op_update },
    { "roms.import", A_PATH, 1, op_roms },        { "settings.set", A_SET, 2, op_setting },   { "diag.bug_report", 0, 0, op_report },
    { "board.power_cycle", 0, 0, op_power_cycle }, { "board.power_off", 0, 0, op_power_off },  { "firmware.restore", A_PATH, 1, op_restore },
    { "files.format", A_MEDIUM, 1, op_format },   { "flash.format", 0, 0, op_flash_format },  { "flash.free", 0, 0, op_flash_free },
    { "flash.compact", 0, 0, op_flash_compact },  { "flash.delete_copy", 0, 0, op_flash_delcopy },
    { "files.copy", A_FROM_TO, 2, op_copy },      { "files.move", A_FROM_TO, 2, op_file_move },  { "files.delete", A_PATH, 1, op_delete },
    { "wifi.join", A_WIFI, 2, op_wifi_join },     { "cores.install", A_ID, 1, op_install },
};

static const OpDesc DESC[] = {
    { "menu.start", "Start", "Starts an entry of the boot menu, with a config when one is named, else with its auto config.", "/start", 1, 0 },
    { "menu.default", "Make auto", "Makes an entry of the boot menu the core that starts at power-on.", "/auto", 0, 0 },
    { "menu.move", "Move", "Puts an entry of the boot menu at another place; the first place is 0.", "/order", 0, 0 },
    { "menu.add", "Add to the boot menu", "Checks a core or firmware file and adds it to the boot menu.", "/add", 0, OD_JOB },
    { "menu.remove", "Remove from the menu", "Takes an entry out of the boot menu; the file stays.", "/remove", 0, OD_ASKS },
    { "firmware.update", "Install an update", "Checks an update file (.txu), asks, and writes it to the flash.", "/update", 0, OD_JOB | OD_ASKS },
    { "roms.import", "Import ROMs", "Looks for ROM files in a drive or folder, shows what each core gets, asks, and copies them.", "/roms", 0, OD_JOB | OD_ASKS },
    { "settings.set", "Change a setting", "Sets a setting of the host by its name; the list settings has the names and values.", "/set", 0, 0 },
    { "diag.bug_report", "Bug report", "Writes a report about the board and its settings to the SD card or a USB stick.", "/report", 0, 0 },
    { "board.power_cycle", "Power cycle", "Switches the board off and on again.", "/power", 0, OD_ASKS },
    { "board.power_off", "Power off", "Switches the board off.", "/off", 0, OD_ASKS },
    { "firmware.restore", "Restore a firmware", "Checks a firmware file or a backup, asks twice, and writes it to the flash in place of MultiCore.", "/restore", 0, OD_JOB | OD_ASKS },
    { "files.format", "Format a medium", "Erases a medium and makes one exFAT partition; it asks for the medium's name as a text.", "!format", 0, OD_JOB | OD_ASKS },
    { "flash.format", "Format the flash drive", "Erases everything on the flash drive.", "/flashformat", 0, OD_JOB | OD_ASKS },
    { "flash.free", "Free lost clusters", "Gives clusters of the flash drive back that belong to no file.", "/flashfree", 0, OD_ASKS },
    { "flash.compact", "Compact the flash drive", "Backs the files of the flash drive up and writes them again without gaps.", "/compact", 0, OD_JOB | OD_ASKS },
    { "flash.delete_copy", "Delete the core copy", "Deletes the core copy on the flash drive; the next large core start writes it again.", "/delcopy", 0, OD_ASKS },
    { "files.copy", "Copy", "Copies a file into a folder or to a full path and reads it back; asks before it writes over a file.", "!copy", 0, OD_JOB },
    { "files.move", "Move", "Moves a file into a folder or to a full path; asks before it writes over a file.", "!move", 0, OD_JOB },
    { "files.delete", "Delete", "Deletes a file or an empty folder.", "!delete", 0, OD_ASKS },
    { "wifi.join", "Join a WiFi", "Joins an access point by its name; without the key it asks for it as a hidden text.", "/join", 1, OD_JOB },
    { "cores.install", "Install a core", "Downloads a row of the list cores, checks it and installs or updates it.", "/install", 0, OD_JOB },
};

static CoreCtx *g_ctx;

void hostops_init(void)
{
    if (g_ctx) {
        return;
    }
    OpRegistry *r = new OpRegistry;
    r->contributor("host");
    for (const auto &d : OPS) {
        r->add_op(d.name, d.args, d.n, d.fn);
    }
    hoststates_add(*r);
    svc_describe(DESC, (int)(sizeof(DESC) / sizeof(DESC[0])));
    hostlists_init();
    CoreCtx *c = new CoreCtx();
    c->ops = r;
    g_ctx = c;
}

// The base's ops_of() and ops_call() (ops_glue.cc, linked into the host too) work on this context: its register is there, so none of a core's is made.
CoreCtx *hostops_ctx(void)
{
    hostops_init();
    return g_ctx;
}
