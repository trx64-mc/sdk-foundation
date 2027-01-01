#include "hostops.h"
#include "appops.h"
#include "hostdomain.h"
#include "hostlists.h"
#include "host_core.h"
#include "host_core_ui.h"
#include "host_core_model.h"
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
#include "hostsetup.h"
#include "svc.h"
#include "ops_glue.h"
#include "host_core_webcfg.h"
#include "host_core_txp.h"
#include "host_core_wiz.h"
#include "host_core_cm.h"
#include "host_core_nd.h"
#include "host_core_nav_rw.h"
#include "host_core_flow.h"
#include "host_core_flow_roms.h"
#include "romimport.h"
#include "regclient.h"
#include "corerepair.h"
#include "hostfs.h"
#include "setloc.h"
#include "cfw.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define SAY(o, ...) snprintf((o).msg, (size_t)(o).msglen, __VA_ARGS__)

// ---- the board's own keys -------------------------------------------------------------------------------------------------------------------------------------
static bool g_board;                        // the call comes from a key of the board, which has asked already; the UI task alone

static bool confirmed(const char *title, const char *text) { return g_board || hostapi_op_confirmed(title, text); }

bool hostops_from_board(bool on)
{
    const bool was = g_board;
    g_board = on;
    return was;
}

int hostops_board(const char *op, char *msg, int n, const char *a, const char *b, const char *c, const char *d)
{
    static OpResult r;
    const OpDef *def = ops_of(hostops_ctx())->find_op(op);
    const char *v[OP_ARGS_MAX] = { a, b, c, d };
    OpIn in[OP_ARGS_MAX];
    const int na = def ? def->nargs : 0;
    for (int i = 0; i < na; i++) {
        in[i] = in_str(def->args[i].name, v[i] ? v[i] : "");
    }
    const bool was = hostops_from_board(true);
    ops_call(hostops_ctx(), op, in, na, &r);
    hostops_from_board(was);
    if (msg) {
        snprintf(msg, (size_t)n, "%s", r.msg);
    }
    return r.code;
}

int hostops_board_entry(const char *op, int i, char *msg, int n, const char *b, const char *c, const char *d)
{
    char id[16] = "";
    if (i >= 0 && i < hc_cfg().n) {
        webapi_make_id(i, hc_cfg().e[i].path, id);
    }
    return hostops_board(op, msg, n, id, b, c, d);
}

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
    if (g_board) {
        return OPE_OK;
    }
    if (!hostapi_flow_running()) {
        SAY(o, "Not started: %s", hc_nav().note[0] ? hc_nav().note : "the screen is busy.");
        return OPE_BUSY;
    }
    const char *nm = arg[0] == '/' ? strrchr(arg, '/') : 0;            // of a path the file's name; an access point may have a slash in its name
    SAY(o, "%s %s", what, nm && nm[1] ? nm + 1 : arg);
    return OPE_OK;
}

// A path of a drive: webfile_check's rules, and the file is there
static int file_arg(const char *path, char *np, int cap, OpOut &o, bool folders = false)      // folders (T393): copy and move take one
{
    if (g_board) {                          // the row under the cursor: the File Browser made the path
        snprintf(np, (size_t)cap, "%s", path);
        return OPE_OK;
    }
    const char *why = "";
    FoStat st;
    if (webfile_check(path, np, cap, &why)) {
        SAY(o, "%s", why[0] ? why : "That is not a file of a drive.");
        return OPE_ARG;
    }
    if (!hostfs_fo()->stat(np, &st) || (st.dir && !folders)) {
        SAY(o, "That file is not there.");
        return OPE_NOT_FOUND;
    }
    return OPE_OK;
}

// A flow of the screen, by a key or by a call
static int flow(OpOut &o, int kind, const char *arg, const char *what, const char *name, int idx = 0)
{
    if (!hc_ui_env().flow) {
        return asks(o);
    }
    if (g_board) {
        hc_ui_env().flow(hc_ui_env().ctx, kind, arg, idx);
        return OPE_OK;
    }
    hc_note_clear();
    hc_ui_env().flow(hc_ui_env().ctx, kind, arg, idx);
    return started(o, what, name);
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
    if (g_board) {                          // A and P in the File Browser: at once, with its busy line
        return hc_ui_web_add(a.s(0), o.msg, o.msglen) ? OPE_OK : OPE_FAILED;
    }
    if (hc_txp_name(a.s(0))) {              // a patch: into the folder of the patches
        char np[240];
        const int f = file_arg(a.s(0), np, sizeof(np), o);
        if (f != OPE_OK) {
            return f;
        }
        hc_fo_register_next(np);
        return flow(o, HUF_FILES, np, "Registering", np);
    }
    const int r = hostapi_add(a.s(0), o.msg, o.msglen);
    return r == UR_TAKEN ? started(o, "Adding", a.s(0)) : hostops_ope(r);
}

// T324 D16: an application file into the apps folder. What is refused is said at once; the job asks before it replaces one.
static int op_app_add(CoreCtx *, const OpArgs &a, OpOut &o)
{
    char np[240];
    const int f = file_arg(a.s(0), np, sizeof(np), o);
    if (f != OPE_OK) {
        return f;
    }
    HcAppPlan p;
    char why[160] = "The applications are not ready.";
    if (!hc_app_add || !hc_app_add->plan(np, &p, why, sizeof(why))) {
        SAY(o, "%s", why);
        return OPE_FAILED;
    }
    hc_fo_app_next(np);
    return flow(o, HUF_FILES, np, "Adding", np);
}

static int op_remove(CoreCtx *, const OpArgs &a, OpOut &o)
{
    const int i = webapi_find(&hc_cfg(), a.s(0));
    if (i < 0) {
        return gone(o);
    }
    char q[120];
    snprintf(q, sizeof(q), "Remove %s from the boot menu?", hc_cfg().e[i].name);
    if (!confirmed("Remove from the menu", q)) {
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
    const int st = g_board ? (snprintf(np, sizeof(np), "%s", a.s(0)), 0) : hostapi_update_check(a.s(0), np, sizeof(np), &why);
    if (st) {
        SAY(o, "%s", why[0] ? why : "A path is needed.");
        return st == 400 ? OPE_ARG : st == 404 ? OPE_NOT_FOUND : OPE_FAILED;
    }
    if (!hc_ui_env().flow) {
        return asks(o);
    }
    if (!g_board) {
        hc_note_clear();
    }
    hc_ui_env().flow(hc_ui_env().ctx, HUF_UPDATE, np, 0);
    return started(o, "Installing", np);
}

static int op_roms_drop(CoreCtx *, const OpArgs &a, OpOut &o)      // T373: the empty folder on a drive that ROM files are uploaded into
{
    const char *why = "Which drive?";
    char dir[220];
    if (strlen(a.s(0)) >= 100 || !hc_roms_drop_open(*hostfs_fo(), *hostfs_cm(), a.s(0), dir, sizeof(dir), &why)) {
        SAY(o, "%s", why);
        return OPE_FAILED;
    }
    SAY(o, "%s", dir);
    return OPE_OK;
}

static int op_roms(CoreCtx *, const OpArgs &a, OpOut &o)
{
    const char *path = a.s(0);
    char at[CM_PATH];
    if (!path[0]) {                                              // T414 D8: no path: the set folder
        if (!hs_romdir()[0]) {
            SAY(o, "Set a ROM folder or give one");
            return OPE_ARG;
        }
        if (!ri_folder(hs_romdir(), hc_folder_there, at, sizeof(at))) {
            char name[48];
            ri_short(hs_romdir(), name, sizeof(name), 40);
            SAY(o, "%s is not there", name);
            return OPE_NOT_FOUND;
        }
        path = at;
    }
    if (g_board) {
        return flow(o, HUF_ROMS, path, "", "");
    }
    char probe[240], np[240];
    const char *why = "";
    snprintf(probe, sizeof(probe), "%s/x", path);              // webfile_check takes no drive: a name in it stands for the folder
    const int st = strlen(path) < 200 ? webfile_check(probe, np, sizeof(np), &why) : 400;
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
    char drive[240];
    snprintf(drive, sizeof(drive), "%s", np);                    // the folder roms.drop made: it is removed when the import ends
    char *sl = strrchr(drive, '/');
    const bool dropped = sl && sl != drive && !strcmp(sl + 1, HC_ROMS_DROP) && (*sl = 0, hc_roms_drop_root(drive)) && hc_roms_drop_ours(*hostfs_fo(), np);
    return flow(o, HUF_ROMS, np, "Looking for ROMs in", np, dropped);
}

static int op_setting(CoreCtx *, const OpArgs &a, OpOut &o)
{
    o.msg[0] = 0;
    const int r = !g_board ? hostapi_setting_set(a.s(0), a.s(1), o.msg, o.msglen) : hc_model()->field_set(a.s(0), a.s(1), o.msg, o.msglen) ? UR_REFUSED : UR_TAKEN;
    if (r == UR_TAKEN && !o.msg[0]) {
        SAY(o, "Set.");
    }
    return hostops_ope(r);
}

static int op_report(CoreCtx *, const OpArgs &, OpOut &o) { return hc_ui_report_write(o.msg, o.msglen) ? OPE_OK : OPE_IO; }

static int copy_or_move(bool move, const OpArgs &a, OpOut &o)
{
    if (g_board) {
        return hc_fo_copy_to(*hc_ui_env().fo, move, a.s(0), a.s(1)) ? flow(o, HUF_FILES, a.s(0), move ? "Moving" : "Copying", a.s(0)) : OPE_OK;
    }
    char from[240], to[240], t[300];
    int r = file_arg(a.s(0), from, sizeof(from), o, true);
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
    if (g_board && hc_marks().count() && !hc_browse_at_media() && !strcmp(a.s(0), hc_nav().bpath)) {        // T393 D2: the board's DEL, armed and confirmed, is for the marked rows: its argument is their folder
        if (!hc_ui_env().fo) {
            return asks(o);
        }
        hc_fo_delete_next(hc_nav().bpath, hc_marks(), true);
        return flow(o, HUF_FILES, hc_nav().bpath, "Deleting", hc_nav().bpath);
    }
    if (g_board) {
        snprintf(dir, sizeof(dir), "%s", a.s(0));
    } else if (webfile_check(a.s(0), dir, sizeof(dir), &why)) {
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
    if (hc_fo_delete_check(row, path, sizeof(path), &why, false)) {
        SAY(o, "%s", why);
        return OPE_FAILED;
    }
    if (hc_fo_delete_folder(row, path)) {                        // T393 D9: with everything in it, as one job; the question names the folder, its files and the menu entries below
        FoNames one;
        one.add(name);
        if (!g_board) {                                          // the board's DEL has looked already, and the job looks again before it deletes
            char ask[160];
            const char *warn = 0;
            if (hc_fo_delete_list(dir, one, false, ask, sizeof(ask), &warn)) {     // one look at the tree: the refusal, and the question of what it found
                SAY(o, "%s", warn);
                return OPE_FAILED;
            }
            if (!confirmed("Delete", ask)) {
                return asks(o);
            }
        }
        if (!hc_ui_env().fo) {
            return asks(o);
        }
        hc_fo_delete_next(dir, one, false);
        return flow(o, HUF_FILES, path, "Deleting", path);
    }
    int idx[1];
    char q[200];
    const int l = (int)strlen(name);
    snprintf(q, sizeof(q), "%sDelete %s%s?", !st.dir && fo_boot_refs(hc_cfg(), path, idx, 1) ? "The boot menu uses this file. " : "", l > 100 ? "..." : "", l > 100 ? name + l - 100 : name);
    if (!st.dir && core_has_before(*hostfs_fo(), path)) {             // T412 S7
        strcat(q, " Its version before goes too.");
    }
    if (!hc_ui_env().fo || !confirmed("Delete", q)) {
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

static int board_core(const char *id, int what);
static int op_install(CoreCtx *, const OpArgs &a, OpOut &o)
{
    if (g_board) {
        return board_core(a.s(0), 1);
    }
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
    if (!g_board) {
        hc_note_clear();
    }
    hc_ui_env().flow(hc_ui_env().ctx, HUF_RESTORE, np, 0);
    return started(o, "Reading", np);
}

static int op_format(CoreCtx *, const OpArgs &a, OpOut &o)
{
    const char *m = a.s(0)[0] == '/' ? a.s(0) + 1 : a.s(0);
    if (g_board) {
        return flow(o, HUF_FORMAT, m, "", "");
    }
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
    if (!confirmed(title, text)) {
        return asks(o);
    }
    const bool own = job && !g_board && hostapi_flow_begin("flash", title, false);
    hc_note_clear();
    hc_ui_power_run(q);
    const bool ok = hc_nav().note_tone != HCT_BAD;
    if (own) {
        hostapi_flow_end(ok, hc_nav().note);
    }
    SAY(o, "%s", hc_nav().note);
    return ok ? OPE_OK : OPE_FAILED;
}

static int op_power_cycle(CoreCtx *, const OpArgs &, OpOut &o) { return board_run(HCPW_CYCLE, "Power cycle", "Switch the board off and on again?", false, o); }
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
    if (g_board) {                          // the row has read the drive before it asked
        return OPE_OK;
    }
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
    if (!confirmed("Free lost clusters", "Free the lost clusters of /Flash? No file is changed.")) {
        return asks(o);
    }
    return hc_fh_free_lost(o.msg, o.msglen) ? OPE_OK : OPE_FAILED;
}

// A call that takes seconds: at the board now, with its own busy line; from outside as a job after the reply
// `look` (over 0: its text is a question): what has to be read before the question, in the job too
static int later(OpOut &o, const char *title, bool (*fn)(const char *arg, char *msg, int n), const char *arg, int (*look)(const char *arg, char *msg, int n) = 0)
{
    const HcUiEnv &e = hc_ui_env();
    if (g_board) {
        return fn(arg, o.msg, o.msglen) ? OPE_OK : OPE_FAILED;
    }
    if (!e.job || !e.wifi || !e.wifi->base) {
        return asks(o);
    }
    e.job(e.ctx, hc_call_job(*e.wifi->base, title, fn, arg, look));
    if (!hostapi_flow_running()) {
        return started(o, "", "");
    }
    SAY(o, "%s", title);
    return OPE_OK;
}

static int web_ope(int st) { return !st ? OPE_OK : st == 400 ? OPE_ARG : st == 404 ? OPE_NOT_FOUND : st >= 500 ? OPE_IO : OPE_FAILED; }

// ---- starts ----------------------------------------------------------------------------------------------------------------------------------------------------
// config, patch and mode of a start into `s`; the entry's auto config when nothing is named
static int start_with(HcUiStart &s, const char *cfg, const char *patch, const char *mode, OpOut &o)
{
    if (!!cfg[0] + !!patch[0] + !!mode[0] > 1) {
        SAY(o, "Name one of config, patch and mode.");
        return OPE_ARG;
    }
    if (!strcmp(mode, "safe") || !strcmp(mode, "defaults")) {
        const bool stock = hc_cfgov_stock(s.path);
        s.safe = mode[0] == 's';
        s.defaults = !s.safe;
        if (s.safe ? cfw_is_name(s.path) : !stock) {
            SAY(o, s.safe ? "A firmware file has no safe graphics mode." : "Only a stock firmware starts with default settings.");
            return OPE_FAILED;
        }
        return OPE_OK;
    }
    if (mode[0] && strcmp(mode, "plain")) {
        SAY(o, "mode is safe, defaults or plain.");
        return OPE_ARG;
    }
    if (patch[0]) {
        snprintf(s.config, sizeof(s.config), "%s%s", patch[0] == '@' ? "" : "@", patch);
        if (!hc_cfgov_exists(s.path, s.config)) {
            SAY(o, "This patch does not fit the firmware: it cannot be started.");
            return OPE_NOT_FOUND;
        }
        return OPE_OK;
    }
    if (cfg[0]) {
        const char *why = config_name_why(cfg);
        if (why[0]) {
            SAY(o, "%s", why);
            return OPE_ARG;
        }
        if (!hc_cfgov_exists(s.path, cfg)) {
            SAY(o, "That entry has no config of that name.");
            return OPE_NOT_FOUND;
        }
        snprintf(s.config, sizeof(s.config), "%s", cfg);
    } else if (!mode[0] && s.entry >= 0) {
        hc_entry_start_config(s.entry, s.config, sizeof(s.config));        // T290 D8: its auto config
    }
    return OPE_OK;
}

static int start_go(const HcUiStart &s, OpOut &o)
{
    SAY(o, "Starting %s", s.title);
    if (g_board) {
        hc_ui_start_run(s);
        return OPE_OK;
    }
    return hc_ui_start_later(s) ? OPE_OK : asks(o);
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
    static HcUiStart s;
    memset(&s, 0, sizeof(s));
    s.entry = i;
    snprintf(s.path, sizeof(s.path), "%s", hc_cfg().e[i].path);
    snprintf(s.title, sizeof(s.title), "%s", hc_cfg().e[i].name);
    const int r = start_with(s, a.s(1), a.s(2), a.s(3), o);
    return r == OPE_OK ? start_go(s, o) : r;
}

static int op_file_start(CoreCtx *, const OpArgs &a, OpOut &o)
{
    static HcUiStart s;
    static CfwInfo ci;
    memset(&s, 0, sizeof(s));
    s.entry = -1;
    int r = file_arg(a.s(0), s.path, sizeof(s.path), o);
    if (r != OPE_OK) {
        return r;
    }
    if (!hc_is_full(s.path)) {
        SAY(o, "That is no core and no firmware that can be started.");
        return OPE_FAILED;
    }
    FileSource f(s.path);
    const cfw_result_t cr = f.ok() ? cfw_probe(f, cfw_host_idcode(), ci) : CFW_ERR_IO;
    if (cr != CFW_OK) {
        SAY(o, "refused: %s", cfw_result_str(cr));
        return OPE_FAILED;
    }
    snprintf(s.title, sizeof(s.title), "%s", cfw_title(ci));
    r = start_with(s, a.s(1), a.s(2), a.s(3), o);
    return r == OPE_OK ? start_go(s, o) : r;
}

// ---- entries ---------------------------------------------------------------------------------------------------------------------------------------------------
static int op_rename(CoreCtx *, const OpArgs &a, OpOut &o)
{
    const int i = webapi_find(&hc_cfg(), a.s(0));
    if (i < 0) {
        return gone(o);
    }
    const int r = hc_entry_rename(i, a.s(1));
    if (r == HCR_REFUSED) {
        SAY(o, "That name cannot be used");
        return OPE_ARG;
    }
    hc_ui_cfg_after(r);
    hc_ui_list_changed();
    const bool ok = hc_cfg_readback_ok(i);
    SAY(o, ok ? "Renamed to %s (read back)" : "Renamed to %s, but the boot menu does not hold it", hc_cfg().e[i].name);
    return ok ? OPE_OK : OPE_IO;
}

static bool check_run(const char *id, char *msg, int n)
{
    const int i = webapi_find(&hc_cfg(), id);
    if (i < 0 || !hc_ui_env().fo) {
        snprintf(msg, (size_t)n, "That entry is not in the boot menu any more.");
        return false;
    }
    hc_note_clear();
    hc_fo_recheck(*hc_ui_env().fo, i);
    if (hc_ui_env().lazy_mark) {
        hc_ui_env().lazy_mark(hc_ui_env().ctx, i);
    }
    snprintf(msg, (size_t)n, "%s", hc_nav().note);
    return hc_nav().note_tone != HCT_BAD && hc_nav().note_tone != HCT_WARN;
}
static int op_check(CoreCtx *, const OpArgs &a, OpOut &o)
{
    const int i = webapi_find(&hc_cfg(), a.s(0));
    char t[72];
    snprintf(t, sizeof(t), "Checking %s", i < 0 ? "" : hc_cfg().e[i].name);
    return i < 0 ? gone(o) : later(o, t, check_run, a.s(0));
}
static int op_check_all(CoreCtx *, const OpArgs &, OpOut &o)
{
    int open = 0;
    for (int i = 0; i < hc_cfg().n; i++) {
        open += hc_est(i) != ES_OK;
    }
    if (!open) {
        SAY(o, hc_cfg().n ? "All cores are ready. Nothing to check." : "The boot menu is empty.");
        return OPE_OK;
    }
    return flow(o, HUF_CHECKALL, "", "Checking", "the entries that are not ready");
}

// ---- configs ---------------------------------------------------------------------------------------------------------------------------------------------------
// What an operation on configs is for: an entry of the boot menu by its id, or a file by its path (the File Browser has the overlay for a core that is no entry, too)
struct Whose {
    char path[240], name[96];
    int entry;
};
static int whose(const char *arg, Whose *w, OpOut &o)
{
    if (arg[0] == '/') {
        const int r = file_arg(arg, w->path, sizeof(w->path), o);
        if (r != OPE_OK) {
            return r;
        }
        w->entry = hc_in_menu(w->path);
    } else {
        w->entry = webapi_find(&hc_cfg(), arg);
        if (w->entry < 0) {
            return gone(o);
        }
        snprintf(w->path, sizeof(w->path), "%s", hc_cfg().e[w->entry].path);
    }
    snprintf(w->name, sizeof(w->name), "%s", w->entry >= 0 ? hc_cfg().e[w->entry].name : strrchr(w->path, '/') + 1);
    return OPE_OK;
}

static int config_op(int op, const char *entry, const char *x, const char *y, const char *z, const char *done, OpOut &o)
{
    Whose w;
    if (const int r = whose(entry, &w, o)) {
        return r;
    }
    const char *why = "";
    const int st = hc_web_cfg_op(op, w.path, w.entry, x, y, z, &why);
    hc_ui_list_changed();
    hc_ui_changed();
    SAY(o, "%s", st ? why : done);
    return web_ope(st);
}
static int op_cfg_default(CoreCtx *, const OpArgs &a, OpOut &o)       // a patch of the list configs is named "@<file>"
{
    return config_op(HWC_AUTO, a.s(0), a.s(1), "", "", a.s(1)[0] ? "Auto config set. Auto, Last and RETURN on the row use it." : "No auto config: the core starts without one.", o);
}
static int op_cfg_rename(CoreCtx *, const OpArgs &a, OpOut &o) { return config_op(HWC_RENAME, a.s(0), a.s(1), a.s(2), "", "Config renamed.", o); }
static int op_cfg_create(CoreCtx *, const OpArgs &a, OpOut &o) { return config_op(HWC_CREATE, a.s(0), a.s(1), a.s(2), "", "Config made.", o); }
static int op_cfg_set(CoreCtx *, const OpArgs &a, OpOut &o) { return config_op(HWC_SET, a.s(0), a.s(1), a.s(2), a.s(3), "Set.", o); }
static int op_cfg_delete(CoreCtx *, const OpArgs &a, OpOut &o)
{
    Whose w;
    if (const int r = whose(a.s(0), &w, o)) {
        return r;
    }
    if (hc_txp_defcfg(a.s(1)) || !hc_cfgov_exists(w.path, a.s(1))) {
        SAY(o, "That entry has no config of that name.");
        return OPE_NOT_FOUND;
    }
    char q[220];
    snprintf(q, sizeof(q), "Delete the config \"%s\" of %s?", a.s(1), w.name);
    return confirmed("Delete a config", q) ? config_op(HWC_DELETE, a.s(0), a.s(1), "", "", "Config deleted.", o) : asks(o);
}
static int op_cfg_get(CoreCtx *, const OpArgs &a, OpOut &o)
{
    Whose w;
    if (const int r = whose(a.s(0), &w, o)) {
        return r;
    }
    HcCfgRows r;
    const char *why;
    if (const int st = hc_web_cfg_rows(w.path, a.s(2), &r, &why)) {
        SAY(o, "%s", why);
        return web_ope(st);
    }
    const bool there = hc_web_cfg_value(r, a.s(1), o.msg, o.msglen);
    hc_web_cfg_rows_end(&r);
    if (!there) {
        SAY(o, "This core has no such setting. The list config has them.");
    }
    return there ? OPE_OK : OPE_NOT_FOUND;
}
static int op_cfg_take(CoreCtx *, const OpArgs &a, OpOut &o)
{
    Whose w, src;
    if (const int r = whose(a.s(0), &w, o)) {
        return r;
    }
    if (const int r = whose(a.s(1), &src, o)) {
        return r;
    }
    const char *why = "";
    if (!strcasecmp(src.path, w.path) || !hc_cfgov_stock(w.path) || !hc_cfgov_take_has(src.path)) {
        SAY(o, !hc_cfgov_stock(w.path) ? "Only a stock firmware takes the settings of another one." : "There are no settings to take from that entry.");
        return OPE_FAILED;
    }
    char q[300];
    snprintf(q, sizeof(q), "Take the settings of %s for %s? Its own settings are replaced.", src.name, w.name);
    if (!confirmed("Take over settings", q)) {
        return asks(o);
    }
    const bool ok = hc_cfgov_take_paths_run(src.path, w.path, &why);
    if (ok) {
        SAY(o, "Settings of %s taken over. In use from the next start.", src.name);
    } else {
        SAY(o, "%s", why);
    }
    return ok ? OPE_OK : OPE_FAILED;
}

static int op_pick_medium(CoreCtx *, const OpArgs &a, OpOut &o)
{
    const int k = a.i(0) - 1;
    const int r = hc_pick_medium(k);
    SAY(o, "%s", r > 0 ? setloc_menu_text(' ') : r < 0 ? "The answer could not be saved in the flash." : "Nobody asks which medium has the settings.");
    hc_ui_changed();
    return r > 0 ? OPE_OK : r < 0 ? OPE_IO : OPE_FAILED;
}

// ---- files -----------------------------------------------------------------------------------------------------------------------------------------------------
static int op_info(CoreCtx *, const OpArgs &a, OpOut &o)
{
    char p[240], sz[24];
    const int r = file_arg(a.s(0), p, sizeof(p), o);
    if (r != OPE_OK) {
        return r;
    }
    FoStat st;
    hostfs_fo()->stat(p, &st);
    ui_size_text(sz, sizeof(sz), st.size);
    FileSource f(p);
    const char *dot = strrchr(p, '.');
    if (cfw_is_name(p) || (dot && !strcasecmp(dot, ".cor"))) {
        static CfwInfo ci;
        const cfw_result_t cr = f.ok() ? cfw_probe(f, cfw_host_idcode(), ci) : CFW_ERR_IO;
        if (cr == CFW_OK) {
            SAY(o, "%s%s%s, %s", cfw_title(ci), ci.self_ver[0] ? ", version " : "", ci.self_ver, sz);
        } else {
            SAY(o, "%s, %s", cfw_result_str(cr), sz);
        }
        return OPE_OK;
    }
    SAY(o, "%s, %s", dot ? dot + 1 : "file", sz);
    return OPE_OK;
}
static int op_file_rename(CoreCtx *, const OpArgs &a, OpOut &o)
{
    char p[240];
    const char *why = "";
    int st = webfile_check(a.s(0), p, sizeof(p), &why, WFU_AWAY);
    FoStat fst;
    if (!st && !hostfs_fo()->stat(p, &fst)) {
        st = 404;
        why = "That file is not there.";
    }
    if (!st) {
        st = hostapi_name_commit(0, p, a.s(1), &why);
    }
    SAY(o, "%s", !st ? "Renamed" : why && why[0] ? why : "That name cannot be used.");
    return web_ope(st);
}
static int op_mkdir(CoreCtx *, const OpArgs &a, OpOut &o)
{
    char p[260];
    const char *why = "", *nm = a.s(0);
    int st = webfile_check(nm, p, sizeof(p), &why, WFU_NAME);
    char *sl = st ? 0 : strrchr(p, '/');
    if (sl) {
        *sl = 0;
        st = hostapi_name_commit(1, p, sl + 1, &why);
    }
    SAY(o, "%s", !st ? "Folder made" : why && why[0] ? why : "name is the full path of the new folder.");
    return web_ope(st);
}
// T403 D3: the home folder of the File Browser. No path (or an empty one): the folder that is shown; "/" (the list of media): none.
// T414 D7: roms.folder sets the ROM folder after the same pattern: `what` "home folder" / "ROM folder", `title` the same with a capital.
static int folder_set(const OpArgs &a, OpOut &o, bool (*set)(const char *), const char *what, const char *title)
{
    const char *path = a.s(0)[0] ? a.s(0) : hc_nav().bpath;
    char p[220] = "";
    if (strcmp(path, "/")) {
        FoStat st;
        if (!webapi_path_ok(path, p, sizeof(p))) {
            SAY(o, "That is not a folder of a drive.");
            return OPE_ARG;
        }
        if (strlen(p) > HS_HOME_MAX) {
            SAY(o, "That path is too long for a %s.", what);
            return OPE_ARG;
        }
        if (!hostfs_fo()->stat(p, &st) || !st.dir) {
            SAY(o, "That folder is not there.");
            return OPE_NOT_FOUND;
        }
    }
    if (!set(p)) {
        SAY(o, "The %s could not be saved.", what);
        hc_ui_note(o.msg, HCT_BAD);
        return OPE_IO;
    }
    if (p[0]) {
        const int n = (int)strlen(p);
        if (n <= 76) {
            SAY(o, "%s: %s", title, p);
        } else {                                // two lines at 480p: the start and the end of the path (UX review)
            char head[24];
            int h = 20, t = n - 50;
            while (h > 0 && (p[h] & 0xC0) == 0x80) {
                h--;
            }
            while (t < n && (p[t] & 0xC0) == 0x80) {
                t++;
            }
            memcpy(head, p, h);
            head[h] = 0;
            SAY(o, "%s: %s...%s", title, head, p + t);
        }
    } else {
        SAY(o, "No %s now.", what);
    }
    if (hc_nav().view == HCV_BROWSE && hc_browse_at_media()) {
        hc_browse_load();                       // the "[Home]" row comes or goes
    }
    hc_ui_note(o.msg, HCT_OK);
    hc_ui_changed();
    return OPE_OK;
}

static int op_set_home(CoreCtx *, const OpArgs &a, OpOut &o) { return folder_set(a, o, hs_home_set, "home folder", "Home folder"); }
static int op_rom_folder(CoreCtx *, const OpArgs &a, OpOut &o) { return folder_set(a, o, hs_romdir_set, "ROM folder", "ROM folder"); }

// A flow of the screen for one file
static int file_flow(const char *path, int kind, const char *what, bool ok, const char *no, OpOut &o)
{
    char p[240];
    const int r = file_arg(path, p, sizeof(p), o);
    if (r != OPE_OK) {
        return r;
    }
    if (!ok) {
        SAY(o, "%s", no);
        return OPE_ARG;
    }
    return flow(o, kind, p, what, p);
}
static int op_convert(CoreCtx *, const OpArgs &a, OpOut &o) { return file_flow(a.s(0), HUF_CONVERT, "Converting", cfw_is_name(a.s(0)), "That is not a firmware file (.cfw, .ue2).", o); }
static int op_inspect(CoreCtx *, const OpArgs &a, OpOut &o) { return file_flow(a.s(0), HUF_INSPECT, "Looking into", hc_esp_pickable(a.s(0)), "That is not a .cfw or .ue2 file", o); }

static int folder_flow(const char *pre, const char *path, OpOut &o)
{
    char p[240], t[260];
    const char *why = "";
    FoStat st;
    if (const char *b = hc_fh_blocked()) {
        SAY(o, "%s", b);
        return OPE_BUSY;
    }
    if (g_board) {
        snprintf(t, sizeof(t), "%s%s", path[0] ? pre : "", path);
        return flow(o, HUF_MCMOVE, t, "", "");
    }
    p[0] = 0;
    if (path[0] == '/' && path[1] && path[1] != '.' && !strchr(path + 1, '/') && strcasecmp(path + 1, "Flash") && strlen(path) < sizeof(p) && hostfs_fo()->stat(path, &st) && st.dir) {
        snprintf(p, sizeof(p), "%s", path);                      // the drive itself: webfile_check takes only what lies inside one
    } else if (path[0] && (webfile_check(path, p, sizeof(p), &why) || !hostfs_fo()->stat(p, &st) || !st.dir)) {
        SAY(o, "%s", why[0] ? why : "That folder is not there.");
        return why[0] ? OPE_ARG : OPE_NOT_FOUND;
    }
    snprintf(t, sizeof(t), "%s%s", p[0] ? pre : "", p);
    return flow(o, HUF_MCMOVE, t, "MultiCore folder:", p);
}
static int op_folder_use(CoreCtx *, const OpArgs &a, OpOut &o)
{
    if (!a.s(0)[0]) {
        SAY(o, "The folder that holds the folder cores is needed.");
        return OPE_ARG;
    }
    return folder_flow("use:", a.s(0), o);
}
static int op_folder_move(CoreCtx *, const OpArgs &a, OpOut &o) { return folder_flow("to:", a.s(0), o); }

// ---- cores and registries --------------------------------------------------------------------------------------------------------------------------------------
static int board_core(const char *id, int what)      // F5: at once, with its own box
{
    const int r = hc_dl_act_now(id, what);
    return !r ? OPE_OK : r == 1 ? OPE_NOT_FOUND : OPE_FAILED;
}
static int op_download(CoreCtx *, const OpArgs &a, OpOut &o)
{
    if (g_board) {
        return board_core(a.s(0), 2);
    }
    if (!hc_ui_env().flow) {
        return asks(o);
    }
    hc_note_clear();
    const int r = hc_dl_download_start(a.s(0), o.msg, o.msglen);
    return r ? r == 1 ? OPE_NOT_FOUND : OPE_FAILED : started(o, "Downloading", a.s(0));
}
static int op_core_remove(CoreCtx *, const OpArgs &a, OpOut &o)
{
    char nm[72], ver[72], q[200];
    int code;
    if (!hc_dl_removable(a.s(0), nm, sizeof(nm), o.msg, o.msglen, &code)) {
        return code == 1 ? OPE_NOT_FOUND : OPE_FAILED;
    }
    hc_dl_before_text(ver, sizeof(ver));
    snprintf(q, sizeof(q), "Remove %s%s? Its folder stays.", nm, ver);
    if (!confirmed("Remove a core", q)) {
        return asks(o);
    }
    return hc_dl_remove_run(a.s(0), o.msg, o.msglen) ? OPE_OK : OPE_FAILED;
}
static int op_core_previous(CoreCtx *, const OpArgs &a, OpOut &o)                          // T412 D3
{
    char q[200];
    int code;
    if (!hc_dl_previous_ask(a.s(0), q, sizeof(q), o.msg, o.msglen, &code)) {
        return code == 1 ? OPE_NOT_FOUND : OPE_FAILED;
    }
    if (!confirmed("Change version", q)) {
        return asks(o);
    }
    return hc_dl_previous_run(a.s(0), o.msg, o.msglen) ? OPE_OK : OPE_FAILED;
}
static int op_update_all(CoreCtx *, const OpArgs &, OpOut &o)
{
    if (g_board) {
        hc_dl_update_all_now();
        return OPE_OK;
    }
    const int n = hc_dl_updates(o.msg, o.msglen);
    if (n <= 0) {
        if (!n) {
            SAY(o, "Nothing to update.");
        }
        return n ? OPE_FAILED : OPE_OK;
    }
    char q[80];
    snprintf(q, sizeof(q), "Install all updates (%d)?", n);
    if (!confirmed("Update all", q)) {
        return asks(o);
    }
    hc_note_clear();
    return hc_dl_update_all_start(o.msg, o.msglen) ? OPE_FAILED : started(o, "Updating", "all cores");
}
static int op_read(CoreCtx *, const OpArgs &, OpOut &o)
{
    if (g_board) {
        hc_dl_read_now();
        return OPE_OK;
    }
    if (!hc_dl_read_start(o.msg, o.msglen)) {
        return OPE_FAILED;
    }
    SAY(o, "Reading the registries. The list cores says when they are read.");
    return OPE_OK;
}
static int op_reg_add(CoreCtx *, const OpArgs &a, OpOut &o)
{
    const bool ok = hc_reg_add(a.s(0), o.msg, o.msglen);
    hc_ui_rows_changed();
    return ok ? OPE_OK : OPE_FAILED;
}
static int op_reg_remove(CoreCtx *, const OpArgs &a, OpOut &o)
{
    if (!hc_reg_count()) {
        hc_reg_read();
    }
    int i = 0;
    while (i < hc_reg_count() && strcmp(hc_reg_name(i), a.s(0)) && strcmp(hc_reg_url(i), a.s(0))) {
        i++;
    }
    if (i == hc_reg_count()) {
        SAY(o, "No registry of that name. The list registry has them.");
        return OPE_NOT_FOUND;
    }
    if (hc_reg_official(i)) {
        SAY(o, "The official registry stays.");
        return OPE_FAILED;
    }
    char q[120];
    snprintf(q, sizeof(q), "Remove the registry %s?", hc_reg_name(i));
    if (!confirmed("Remove a registry", q)) {
        return asks(o);
    }
    const bool ok = hc_reg_remove(i, o.msg, o.msglen);
    hc_ui_rows_changed();
    return ok ? OPE_OK : OPE_FAILED;
}

// ---- network drives --------------------------------------------------------------------------------------------------------------------------------------------
static int drive_of(const char *name)
{
    hc_nd_refresh();
    for (int i = 0; i < hc_nd_count(); i++) {
        if (!strcasecmp(hc_nd_row(i)->name, name)) {
            return i;
        }
    }
    return -1;
}
static int no_drive(OpOut &o)
{
    SAY(o, "No network drive of that name. The list netdrives has them.");
    return OPE_NOT_FOUND;
}
// `fields`: lines name=value (D2). Null, or what is wrong
static const char *drive_fields(HcNdForm &f, const char *t)
{
    HcNdRow &r = f.row;
    const struct { const char *name; char *to; size_t cap; } S[] = { { "name", r.name, sizeof(r.name) }, { "server", r.server, sizeof(r.server) }, { "path", r.path, sizeof(r.path) },
                                                                    { "user", r.user, sizeof(r.user) }, { "password", f.password, sizeof(f.password) } };
    while (*t) {
        char k[16] = "", v[132] = "";
        size_t n = 0;
        for (; *t && *t != '=' && *t != '\n'; t++) {
            if (n < sizeof(k) - 1) {
                k[n++] = *t;
                k[n] = 0;
            }
        }
        if (*t == '=') {
            t++;
        }
        for (n = 0; *t && *t != '\n'; t++) {
            if (n >= sizeof(v) - 1) {
                return "A value is too long.";
            }
            v[n++] = *t;
            v[n] = 0;
        }
        t += *t == '\n';
        bool known = !k[0];
        for (const auto &s : S) {
            if (!strcmp(k, s.name)) {
                if (n >= s.cap) {
                    return "A value is too long.";
                }
                snprintf(s.to, s.cap, "%s", v);
                known = true;
            }
        }
        if (!strcmp(k, "password")) {
            f.pw_mode = v[0] ? HCND_PW_NEW : HCND_PW_NONE;
        } else if (!strcmp(k, "type") && (!strcasecmp(v, "smb") || !strcasecmp(v, "nfs"))) {
            r.type = !strcasecmp(v, "nfs") ? HCND_NFS : HCND_SMB;
            known = true;
        } else if (!strcmp(k, "access") && (!strcmp(v, "read") || !strcmp(v, "write"))) {
            r.read_only = v[0] == 'r';
            known = true;
        } else if (!strcmp(k, "start") && (!strcmp(v, "yes") || !strcmp(v, "no"))) {
            r.connect_at_start = v[0] == 'y';
            known = true;
        }
        if (!known) {
            return "fields: name, type (smb, nfs), server, path, user, password, access (read, write), start (yes, no), one name=value a line.";
        }
    }
    return r.name[0] && r.server[0] ? 0 : "A drive needs a name and a server.";
}
static int drive_save(HcNdForm &f, int at, const char *fields, OpOut &o)
{
    if (!hc_nd_available()) {
        SAY(o, "%s", hc_nd_unavailable());
        return OPE_FAILED;
    }
    if (const char *why = drive_fields(f, fields)) {
        SAY(o, "%s", why);
        return OPE_ARG;
    }
    const bool ok = hc_nd_save(f, at, o.msg, o.msglen);
    memset(f.password, 0, sizeof(f.password));
    hc_ui_rows_changed();
    return ok ? OPE_OK : OPE_FAILED;
}
static HcNdForm g_form;
static int op_nd_add(CoreCtx *, const OpArgs &a, OpOut &o)
{
    if (!g_board && (drive_of(a.s(0)) >= 0 || hc_nd_count() >= HC_ND_MAX)) {      // the board's page says so before it asks, the store after
        SAY(o, hc_nd_count() >= HC_ND_MAX ? "8 drives: remove one first." : "A drive of that name is there already.");
        return OPE_FAILED;
    }
    hc_nd_form_of(-1, &g_form);
    snprintf(g_form.row.name, sizeof(g_form.row.name), "%s", a.s(0));
    return drive_save(g_form, -1, a.s(1), o);
}
static int op_nd_set(CoreCtx *, const OpArgs &a, OpOut &o)
{
    const int at = drive_of(a.s(0));
    if (at < 0) {
        return no_drive(o);
    }
    hc_nd_form_of(at, &g_form);
    return drive_save(g_form, at, a.s(1), o);
}
static int op_nd_remove(CoreCtx *, const OpArgs &a, OpOut &o)
{
    const int at = drive_of(a.s(0));
    if (at < 0) {
        return no_drive(o);
    }
    char q[80];
    snprintf(q, sizeof(q), "Remove network drive %s?", hc_nd_row(at)->name);
    if (!confirmed("Remove a network drive", q)) {
        return asks(o);
    }
    const bool ok = hc_nd_remove(at, o.msg, o.msglen);
    hc_ui_rows_changed();
    return ok ? OPE_OK : OPE_FAILED;
}
static int op_nd_test(CoreCtx *, const OpArgs &a, OpOut &o)       // the answer comes as a note, and as the drive's state in the list
{
    const int at = drive_of(a.s(0));
    return at < 0 ? no_drive(o) : hc_nd_test(at, o.msg, o.msglen) ? OPE_OK : OPE_FAILED;
}

// ---- the rest --------------------------------------------------------------------------------------------------------------------------------------------------
static bool clean_run(const char *, char *msg, int n) { return hc_cm_clean_run(*hc_ui_env().cm, msg, n); }
static int clean_look(const char *, char *msg, int n)
{
    const int k = hc_cm_clean_scan(*hc_ui_env().cm, msg, n);
    if (k > 0) {
        snprintf(msg, (size_t)n, "Delete %d entries that belong to no core? No undo.", k);
    } else if (!k) {
        snprintf(msg, (size_t)n, "Nothing belongs to no core: nothing to delete.");
    }
    return k;
}
static int op_roms_clean(CoreCtx *, const OpArgs &, OpOut &o)       // the page's second Y deletes what its scan found; from outside the scan is the job's first step
{
    return !hc_ui_env().cm ? asks(o) : later(o, "Delete what belongs to no core", clean_run, "", clean_look);
}

static int op_pin(CoreCtx *, const OpArgs &a, OpOut &o)
{
    char key[UIC_TOKEN_LEN + 1];
    if (!hc_key_text(key) && hc_key_unread()) {
        SAY(o, "The PIN cannot be changed now. Put the card or stick with the settings in, then try again.");
        return OPE_FAILED;
    }
    const bool ok = hc_ui_pin_store(a.s(0), o.msg, o.msglen);
    return ok ? OPE_OK : uic_pin_valid(a.s(0)) ? OPE_IO : OPE_ARG;
}
static int op_key_new(CoreCtx *, const OpArgs &, OpOut &o)
{
    char key[UIC_TOKEN_LEN + 1];
    if (!hc_key_text(key) && hc_key_unread()) {
        SAY(o, "The access key cannot be read now. Put the card or stick with the settings in, then try again.");
        return OPE_FAILED;
    }
    return board_run(8, "New access key", "Make a new access key? The old one ends at once.", false, o);
}

static int op_setup(CoreCtx *, const OpArgs &, OpOut &o)
{
    hc_wiz_open(HCW_PICK);
    hc_ui_changed();
    SAY(o, "Setup is open at the board.");
    return hc_wiz_is_open() ? OPE_OK : OPE_FAILED;
}
static int op_colors(CoreCtx *, const OpArgs &, OpOut &o)
{
    hc_nav_colors_open();
    hc_ui_changed();
    SAY(o, "The colour test is on the screen; a key at the board ends it.");
    return OPE_OK;
}

static bool wifi_there(OpOut &o)
{
    wifi_net_status(hc_ui_env().wifi->st);
    const char *why = hc_wifi_unavailable(*hc_ui_env().wifi->st);
    if (why) {
        SAY(o, "%s", why);
    }
    return !why;
}
static int op_wifi_scan(CoreCtx *, const OpArgs &, OpOut &o)
{
    const HcUiEnv &e = hc_ui_env();
    if (!e.wifi) {
        return asks(o);
    }
    if (!wifi_there(o)) {
        return OPE_FAILED;
    }
    if (e.wifi->st->busy) {
        SAY(o, "The module is busy with the last action");
        return OPE_BUSY;
    }
    wifi_net_rescan();
    SAY(o, "Searching. The list wifi has the access points in a few seconds.");
    return OPE_OK;
}
static int wifi_do(int act, OpOut &o)
{
    return !hc_ui_env().wifi ? asks(o) : hc_wifi_action(*hc_ui_env().wifi, act, o.msg, o.msglen) ? OPE_OK : OPE_FAILED;
}
static int op_wifi_last(CoreCtx *, const OpArgs &, OpOut &o) { return wifi_do(HCA_WIFI_LAST, o); }
static int op_wifi_off(CoreCtx *, const OpArgs &, OpOut &o) { return wifi_do(HCA_WIFI_DISCONNECT, o); }
static int op_wifi_forget(CoreCtx *, const OpArgs &, OpOut &o)
{
    if (hc_ui_env().wifi && !g_board && !wifi_there(o)) {      // the board's key says it in hc_wifi_action
        return OPE_FAILED;
    }
    return confirmed("Forget the WiFi", "Forget all stored access points?") ? wifi_do(HCA_WIFI_FORGET, o) : asks(o);
}

static const ArgSpec A_ENTRY[] = { ARG_STRING("entry", 15) };
static const ArgSpec A_START[] = { ARG_STRING("entry", 15), ARG_STRING("config", 95), ARG_STRING("patch", 95), ARG_STRING("mode", 8) };
static const ArgSpec A_FSTART[] = { ARG_PATH("path"), ARG_STRING("config", 95), ARG_STRING("patch", 95), ARG_STRING("mode", 8) };
static const ArgSpec A_ENAME[] = { ARG_STRING("entry", 15), ARG_STRING("name", 95) };
static const ArgSpec A_CFG[] = { ARG_STRING("entry", 199), ARG_STRING("config", 95) };
static const ArgSpec A_CREN[] = { ARG_STRING("entry", 199), ARG_STRING("config", 95), ARG_STRING("name", 95) };
static const ArgSpec A_CNEW[] = { ARG_STRING("entry", 199), ARG_STRING("name", 95), ARG_STRING("from", 95) };
static const ArgSpec A_CGET[] = { ARG_STRING("entry", 199), ARG_STRING("key", 63), ARG_STRING("config", 95) };
static const ArgSpec A_CSET[] = { ARG_STRING("entry", 199), ARG_STRING("key", 63), ARG_STRING("value", 200), ARG_STRING("config", 95) };
static const ArgSpec A_TAKE[] = { ARG_STRING("entry", 199), ARG_STRING("from", 199) };
static const ArgSpec A_PICK[] = { ARG_INT("medium", 1, 2) };
static const ArgSpec A_REN[] = { ARG_PATH("path"), ARG_STRING("name", 255) };
static const ArgSpec A_NAME[] = { ARG_STRING("name", 255) };
static const ArgSpec A_URL[] = { ARG_STRING("url", RC_URL_MAX - 1) };
static const ArgSpec A_DRIVE[] = { ARG_STRING("name", 23), ARG_STRING("fields", 500) };
static const ArgSpec A_PIN[] = { ARG_STRING("pin", UIC_PIN_LEN) };
static const ArgSpec A_MOVE[] = { ARG_STRING("entry", 15), ARG_INT("to", 0, BOOT_MAX - 1) };
static const ArgSpec A_PATH[] = { ARG_PATH("path") };
static const ArgSpec A_WHERE[] = { ARG_STRING("path", 239) };      // may be empty: the operation asks
static const ArgSpec A_HOME[] = { { "path", AT_STRING, 1, 0, 0, 200 } };     // lo 1: may be left out (ops.cc)
static const ArgSpec A_FROM_TO[] = { ARG_PATH("from"), ARG_PATH("to") };
static const ArgSpec A_WIFI[] = { ARG_STRING("ssid", 32), ARG_STRING("key", 64) };
static const ArgSpec A_ID[] = { ARG_STRING("id", 63) };
static const ArgSpec A_MEDIUM[] = { ARG_STRING("medium", 23) };
static const ArgSpec A_SET[] = { ARG_STRING("name", UIC_ID_MAX), ARG_STRING("value", 120) };

static const struct { const char *name; const ArgSpec *args; int n; op_fn fn; } OPS[] = {
    { "menu.start", A_START, 4, op_start },       { "menu.default", A_ENTRY, 1, op_default }, { "menu.move", A_MOVE, 2, op_move },
    { "menu.add", A_PATH, 1, op_add },            { "menu.remove", A_ENTRY, 1, op_remove },   { "firmware.update", A_PATH, 1, op_update },
    { "app.add", A_PATH, 1, op_app_add },
    { "roms.import", A_HOME, 1, op_roms },        { "roms.folder", A_HOME, 1, op_rom_folder },        { "roms.drop", A_PATH, 1, op_roms_drop },        { "settings.set", A_SET, 2, op_setting },   { "diag.bug_report", 0, 0, op_report },
    { "board.power_cycle", 0, 0, op_power_cycle }, { "board.power_off", 0, 0, op_power_off },  { "firmware.restore", A_PATH, 1, op_restore },
    { "files.format", A_MEDIUM, 1, op_format },   { "flash.format", 0, 0, op_flash_format },  { "flash.free", 0, 0, op_flash_free },
    { "flash.compact", 0, 0, op_flash_compact },  { "flash.delete_copy", 0, 0, op_flash_delcopy },
    { "files.copy", A_FROM_TO, 2, op_copy },      { "files.move", A_FROM_TO, 2, op_file_move },  { "files.delete", A_PATH, 1, op_delete },
    { "wifi.join", A_WIFI, 2, op_wifi_join },     { "cores.install", A_ID, 1, op_install },
    { "menu.rename", A_ENAME, 2, op_rename },
    { "menu.check", A_ENTRY, 1, op_check },
    { "menu.check_all", 0, 0, op_check_all },
    { "config.default", A_CFG, 2, op_cfg_default },
    { "config.rename", A_CREN, 3, op_cfg_rename },
    { "config.delete", A_CFG, 2, op_cfg_delete },
    { "config.create", A_CNEW, 3, op_cfg_create },
    { "config.get", A_CGET, 3, op_cfg_get },
    { "config.set", A_CSET, 4, op_cfg_set },
    { "config.take", A_TAKE, 2, op_cfg_take },
    { "settings.pick_medium", A_PICK, 1, op_pick_medium },
    { "files.info", A_PATH, 1, op_info },
    { "files.rename", A_REN, 2, op_file_rename },
    { "files.mkdir", A_NAME, 1, op_mkdir },
    { "files.set_home", A_HOME, 1, op_set_home },
    { "files.start", A_FSTART, 4, op_file_start },
    { "firmware.convert", A_PATH, 1, op_convert },
    { "folder.use", A_PATH, 1, op_folder_use },
    { "folder.move", A_WHERE, 1, op_folder_move },
    { "cores.download", A_ID, 1, op_download },
    { "cores.remove", A_ID, 1, op_core_remove },
    { "cores.previous", A_ID, 1, op_core_previous },
    { "cores.update_all", 0, 0, op_update_all },
    { "cores.read", 0, 0, op_read },
    { "registry.add", A_URL, 1, op_reg_add },
    { "registry.remove", A_NAME, 1, op_reg_remove },
    { "netdrive.add", A_DRIVE, 2, op_nd_add },
    { "netdrive.set", A_DRIVE, 2, op_nd_set },
    { "netdrive.remove", A_NAME, 1, op_nd_remove },
    { "netdrive.test", A_NAME, 1, op_nd_test },
    { "roms.clean", 0, 0, op_roms_clean },
    { "access.pin", A_PIN, 1, op_pin },
    { "access.key_new", 0, 0, op_key_new },
    { "esp.inspect", A_PATH, 1, op_inspect },
    { "setup.start", 0, 0, op_setup },
    { "picture.test", 0, 0, op_colors },
    { "wifi.scan", 0, 0, op_wifi_scan },
    { "wifi.last", 0, 0, op_wifi_last },
    { "wifi.disconnect", 0, 0, op_wifi_off },
    { "wifi.forget", 0, 0, op_wifi_forget },
};

static const OpDesc DESC[] = {
    { "menu.start", "Start", "Starts an entry with its auto config, or with a config, a patch or a mode: safe, defaults, plain.", "/start", 3, 0 },
    { "menu.default", "Make auto", "Makes an entry of the boot menu the core that starts at power-on.", "/auto", 0, 0 },
    { "menu.move", "Move", "Puts an entry of the boot menu at another place; the first place is 0.", "/order", 0, 0 },
    { "menu.add", "Add to the boot menu", "Checks a core or firmware file and adds it to the boot menu; a patch goes to the patches.", "/add", 0, OD_JOB },
    { "app.add", "Add to apps", "Copies an application file (.u2a) into the apps folder of the MultiCore folder under its own name; asks before it replaces one.", "!addapp", 0, OD_JOB },
    { "menu.remove", "Remove from the menu", "Takes an entry out of the boot menu; the file stays.", "/remove", 0, OD_ASKS },
    { "firmware.update", "Install an update", "Checks an update file (.txu), asks, and writes it to the flash.", "/update", 0, OD_JOB | OD_ASKS },
    { "roms.import", "Import ROMs", "Looks for ROM files in a drive or folder (without a path: the ROM folder), shows what each core gets, asks, and copies them.", "/roms", 1, OD_JOB | OD_ASKS },
    { "roms.folder", "Set as ROM folder", "Makes a folder the ROM folder, which is imported from and searched when a core starts without a ROM; without a path the folder that is shown, / for none.", "!romdir", 1, 0 },
    { "roms.drop", "Folder for ROM files", "Makes the empty folder on a drive that ROM files are uploaded into; roms.import takes it and removes it.", "/dropbox", 0, 0 },
    { "settings.set", "Change a setting", "Sets a setting of the host by its name; the list settings has the names and values.", "/set", 0, 0 },
    { "diag.bug_report", "Bug report", "Writes a report about the board and its settings to a card or stick.", "/report", 0, 0 },
    { "board.power_cycle", "Power cycle", "Switches the board off and on again.", "/power", 0, OD_ASKS },
    { "board.power_off", "Power off", "Switches the board off.", "/off", 0, OD_ASKS },
    { "firmware.restore", "Restore a firmware", "Checks a firmware file or a backup, asks twice, and writes it to the flash in place of MultiCore.", "/restore", 0, OD_JOB | OD_ASKS },
    { "files.format", "Format a medium", "Erases a medium and makes one exFAT partition; it asks for the medium's name as a text.", "!format", 0, OD_JOB | OD_ASKS },
    { "flash.format", "Format the flash drive", "Erases everything on the flash drive.", "/flashformat", 0, OD_JOB | OD_ASKS },
    { "flash.free", "Free lost clusters", "Gives clusters of the flash drive back that belong to no file.", "/flashfree", 0, OD_ASKS },
    { "flash.compact", "Compact the flash drive", "Backs the files of the flash drive up and writes them again without gaps.", "/compact", 0, OD_JOB | OD_ASKS },
    { "flash.delete_copy", "Delete the core copy", "Deletes the core copy on the flash drive; the next large core start writes it again.", "/delcopy", 0, OD_ASKS },
    { "files.copy", "Copy", "Copies a file, or a folder with everything in it, into a folder or to a full path and reads each file back; asks before it writes over a file.", "!copy", 0, OD_JOB },
    { "files.move", "Move", "Moves a file, or a folder with everything in it, into a folder or to a full path; asks before it writes over a file.", "!move", 0, OD_JOB },
    { "files.delete", "Delete", "Deletes a file, or a folder with everything in it.", "!delete", 0, OD_ASKS },
    { "wifi.join", "Join a WiFi", "Joins an access point by its name; without the key it asks for it as a hidden text.", "/join", 1, OD_JOB },
    { "cores.install", "Install a core", "Downloads a row of the list cores, checks it and installs or updates it.", "/install", 0, OD_JOB },
    { "menu.rename", "Rename an entry", "Gives an entry of the boot menu another name; the file keeps its own.", "!rename", 0, 0 },
    { "menu.check", "Check an entry", "Reads the file of an entry in full and takes it as it is now.", "/check", 0, OD_JOB },
    { "menu.check_all", "Check all", "Checks every entry that is not ready.", "/checkall", 0, OD_JOB },
    { "config.default", "Auto config", "Makes a config of an entry the one it starts with; without a name none. entry: an id, or a file's path.", "/autoconfig", 1, 0 },
    { "config.rename", "Rename a config", "Gives a config of an entry another name.", "!renameconfig", 0, 0 },
    { "config.delete", "Delete a config", "Deletes a config of an entry.", "!deleteconfig", 0, OD_ASKS },
    { "config.create", "New config", "Makes a config from the saved settings of a core, or from another config of it.", "/newconfig", 1, 0 },
    { "config.get", "Read a core setting", "Gives the value of a setting of a core that is not running; the list config has them all.", "/getconfig", 1, 0 },
    { "config.set", "Change a core setting", "Changes a setting of a core that is not running, in its saved settings or in a config.", "/setconfig", 1, 0 },
    { "config.take", "Take over settings", "Takes the settings of another stock firmware for this one.", "/take", 0, OD_ASKS },
    { "settings.pick_medium", "Medium of the settings", "Says which of two media has the settings, 1 or 2, when the boot menu asks.", "/pick", 0, 0 },
    { "files.info", "What a file is", "Says what a file is: the name, version and size of a core or firmware.", "!info", 0, 0 },
    { "files.rename", "Rename a file", "Gives a file or folder another name in its folder.", "!ren", 0, 0 },
    { "files.mkdir", "New folder", "Makes a folder; name is its full path.", "!mkdir", 0, 0 },
    { "files.set_home", "Set as home folder", "Makes a folder the home folder, which the File Browser opens in; without a path the folder that is shown, / for none.", "!home", 1, 0 },
    { "files.start", "Start a file", "Starts a core or firmware file once, without an entry in the boot menu.", "/run", 3, 0 },
    { "firmware.convert", "Convert a firmware", "Makes a .cor of a firmware file, or a patch of a file with only an application.", "/convert", 0, OD_JOB },
    { "folder.use", "Use a MultiCore folder", "Uses a folder that holds the folder cores as the MultiCore folder from the next start on.", "/usefolder", 0, OD_JOB | OD_ASKS },
    { "folder.move", "Move the MultiCore folder", "Gathers the files of MultiCore or moves its folder; without a path it asks where to.", "/movefolder", 1, OD_JOB | OD_ASKS },
    { "cores.download", "Download a core", "Downloads a row of the list cores and checks it; nothing is installed.", "/download", 0, OD_JOB },
    { "cores.remove", "Remove a core", "Removes an installed core; its folder with ROMs, saves and configs stays.", "/uninstall", 0, OD_ASKS },
    { "cores.previous", "Change version", "An installed core and the version it had before its last update change places.", "/previous", 0, OD_ASKS },
    { "cores.update_all", "Update all", "Installs every update the registries have.", "/updateall", 0, OD_JOB | OD_ASKS },
    { "cores.read", "Read the registries", "Reads the registries again; the list cores says when it is done.", "/read", 0, 0 },
    { "registry.add", "Add a registry", "Adds a registry by the URL of its repository.", "/addregistry", 0, 0 },
    { "registry.remove", "Remove a registry", "Removes a registry by its name or URL; its cores stay.", "/removeregistry", 0, OD_ASKS },
    { "netdrive.add", "Add a network drive", "Adds a drive; fields are lines name=value: type, server, path, user, password, access, start.", "/adddrive", 0, 0 },
    { "netdrive.set", "Change a network drive", "Changes the named fields of a drive; the others stay.", "/setdrive", 0, 0 },
    { "netdrive.remove", "Remove a network drive", "Removes a network drive from the list.", "/removedrive", 0, OD_ASKS },
    { "netdrive.test", "Test a network drive", "Connects to a drive; the answer is a note and the state in the list netdrives.", "/testdrive", 0, 0 },
    { "roms.clean", "Delete what belongs to no core", "Looks for files in the core folders that belong to no core and deletes them.", "/clean", 0, OD_JOB | OD_ASKS },
    { "access.pin", "Web PIN", "Sets the four digits the web page asks for.", "/pin", 0, 0 },
    { "access.key_new", "New access key", "Makes a new access key; the old one ends at once.", "/newkey", 0, OD_ASKS },
    { "esp.inspect", "Look for ESP32 software", "Looks into a firmware file for software of the ESP32 and offers to write it.", "/esp", 0, OD_JOB | OD_ASKS },
    { "setup.start", "Setup", "Opens the setup at the board.", "/setup", 0, 0 },
    { "picture.test", "Colour test", "Shows the colour test on the screen.", "/colours", 0, 0 },
    { "wifi.scan", "Search for WiFi", "Searches for access points; the list wifi has them.", "/scan", 0, 0 },
    { "wifi.last", "Last access point", "Joins the last access point again.", "/lastwifi", 0, 0 },
    { "wifi.disconnect", "Leave the WiFi", "Leaves the access point; it stays stored.", "/leave", 0, 0 },
    { "wifi.forget", "Forget the WiFi", "Forgets all stored access points.", "/forget", 0, OD_ASKS },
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
    ops_register_apps(*r);                                  // T324 D4: app.open, app.close (hostapps.cc installs what runs them)
    svc_describe(app_op_descs, 2);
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
