#include "menuctl.h"
#include "medialabel.h"
#include "listgrow.h"
#include "keyboard.h"
#include "ops_glue.h"
#include "libfiles.h"
#include "libtab.h"
#include "diag.h"
#include "settings_ops.h"
#include "contrib.h"
#include "menuvlist.h"
#include "menuflows.h"
#include "picmodes.h"
#include "picture.h"
#include "romapi.h"
#include "boot.h"
#include "listwin.h"
#include "setloc.h"
#include "coretour.h"                 // T299: the core's tour (tour.h, the shared player)
#include "textcopy.h"                 // nf_copy: no string precision in a format (the board's printf has none)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include "../../host-app/software/components/u64_str.h"   // u64_dec: the board's printf has no 64 bit conversion (T251 D1)

int (*ui_row_of_id)(MenuCtl *, const char *) = 0;       // ui.h: here, because every build with a menu links this file (ui.cc is not in all of them)

#define FOLDER_SHOW 60   // T266 D4: the longest path a folder row shows whole (the row's own limit); a longer one (F3 "Set as home folder" keeps 63) is cut in the middle


// T262 review 2: every operation the menu calls runs with CoreCtx::menu_op raised and with no question left over from an earlier call, so a question (ops_ask_list through the
// service) belongs to the call that asked it and is never raised by a later, unrelated menu call; a call from any other door finds menu_op down and asks nothing.
struct MenuOpScope {
    CoreCtx *c;
    explicit MenuOpScope(CoreCtx *cc) : c(cc)
    {
        if (!c->menu_op) {
            c->want_prompt.kind = 0;
        }
        c->menu_op++;
    }
    ~MenuOpScope() { c->menu_op--; }
};
static int m_call(CoreCtx *c, const char *name, const OpIn *in, int nin, OpResult *r) { MenuOpScope g(c); return ops_call(c, name, in, nin, r); }
static int m_call_direct(CoreCtx *c, const char *name, const OpIn *in, int nin, OpResult *r) { MenuOpScope g(c); return ops_call_direct(c, name, in, nin, r); }
static int m_run_bound(CoreCtx *c, const char *op, const OpBind *bind, int nbind, const char *file, OpResult *r, int32_t ask = 0, const char *ask_text = 0)
{
    MenuOpScope g(c);
    return ops_run_bound(c, op, bind, nbind, file, r, ask, ask_text);
}

static const char *base_name_of(const char *p);

static void fm_say(void *user, const char *text, bool bad);
static bool fm_on_browser(void *user);

MenuCtl::MenuCtl(CoreCtx *c, MenuHost *h) : c_(c), h_(h), fm_(c, FileMgr::Port{ this, fm_say, fm_on_browser }), area_(0), tab_(0), status_bad_(false), chooser_(false),
    chooser_ft_(0), chooser_sel_(0), chooser_acts_(0), chooser_n_(0), entry_text_mode_(false), entry_task_(0),
    pick_(false), pick_task_(0), pick_set_(-1), pick_folder_(false), pick_n_(0), pick_sel_(0), pick_ok_(true), busy_(false), job_started_(false), job_bare_(false), job_node_(false), job_seen_pct_(false), job_task_(0),
    entry_(false), entry_act_(0), entry_def_(0), entry_n_(0), entry_fresh_(false), app_mode_(false), flow_q_(0)
{
    pick_list_ = 0;
    pick_cap_ = 0;
    pick_more_ = false;
    follow_last_[0] = 0;
    node_busy_[0] = 0;
    close_req_ = false;
    pump_close_ = false;
    entry_set_ = -1;
    le_init(&entry_le_, "", 40, 0);
    page_rows_ = 10;
    { bool ps; press_seq_ = rawkeys_usb_press(&ps); }               // a press before this menu is not its press
    folder_sheet_ = false;
    search_edit_ = false;
    confirm_task_ = 0;
    entry_rename_ = false;
    entry_mset_ = false;
    pick_sets_ = false;
    pick_dyn_ = false;
    pick_modes_ = false;
    rename_path_[0] = 0;
    confirm_node_ = 0;
    confirm_q_[0] = 0;
    ask_node_ = 0;
    prompt_ = false;
    ask_q_[0] = 0;
    pick_path_[0] = 0;
    job_name_[0] = 0;
    rebuild();
    memset(sel_, 0, sizeof(sel_));
    memset(last_tab_, 0, sizeof(last_tab_));
    status_[0] = 0;
    chooser_file_[0] = 0;
    entry_file_[0] = 0;
    entry_digits_[0] = 0;
    le_init(&entry_le_, "", 40, 0);
}

static void fm_say(void *user, const char *text, bool bad)
{
    ((MenuCtl *)user)->say(text, bad);
}

static bool fm_on_browser(void *user)
{
    return ((MenuCtl *)user)->browsing();
}

// The menu has opened and the machine is held: the flows a module owns get their turn (menuflows.cc: the question about a changed cartridge). An operation answers a note for the
// status line; a question it put up is shown as a confirmation (RETURN yes, <- no).
MenuCtl::~MenuCtl()
{
    if (find_.open) {
        find_end(&find_);
    }
    picklist_free(&pl_);
    free(tour_);
}

void MenuCtl::held_open()
{
    int n;
    const MenuFlow *fl = menu_flows(&n);
    for (int i = 0; i < n; i++) {
        OpResult r;
        r.msg[0] = 0;
        if (m_call(c_, fl[i].open, 0, 0, &r) == OPE_NOT_FOUND) {
            continue;                                           // the module that asks (saves: writeback.open) is not in this application: no question, no status line
        }
        if (r.msg[0]) {
            set_status(r.msg, true);
        }
        const char *q = ops_state(c_, fl[i].ask);
        if (q && q[0]) {
            entry_ = true;
            entry_text_mode_ = true;
            entry_task_ = 0;
            entry_set_ = -1;
            ask_node_ = 0;
            prompt_ = false;
            confirm_node_ = 0;
            confirm_task_ = 0;
            flow_q_ = &fl[i];
            snprintf(confirm_q_, sizeof(confirm_q_), "%s", q);
            set_status(fl[i].hint, false);
            return;
        }
    }
}

static const char *node_state_text(void *user, const char *name);
static bool when_holds(void *user, const char *name);

// gate fix 7 (T228 DC5): a setting with show_state is listed only while its state holds - in a flat list and in a sections list alike (a screen reads it per draw, item())
static bool setting_off(const CoreCtx *c, int idx)
{
    const Setting &s = c->desc->settings[idx];
    return s.show_state && !cond_holds(s.show_state, node_state_text, const_cast<CoreCtx *>(c));
}

static bool task_off(const CoreCtx *c, int idx)
{
    const Task &t = c->desc->tasks[idx];
    return t.show_state && !cond_holds(t.show_state, node_state_text, const_cast<CoreCtx *>(c));
}

static bool page_cond(void *user, const char *cond)
{
    return cond_holds(cond, node_state_text, user);
}

void MenuCtl::build_tree()
{
    menu_build_for(c_, &tree_, page_cond, const_cast<CoreCtx *>(c_));
    bool tour_row = !tour_have_;                                     // T299 D12: "Menu tour" under F8's Support, after "Keys and help"; where a core's own node
    for (int pass = 0; pass < 2 && !tour_row; pass++) {             // took that row's place (add_fixed), after "Bug report"
        const EntryKind after = pass == 0 ? EK_KEYS_HELP : EK_BUG_REPORT;
        for (int a = 0; !tour_row && a < tree_.nareas; a++) {
            for (int b = 0; !tour_row && b < tree_.a[a].ntabs; b++) {
                const MenuTab &tb = tree_.a[a].tabs[b];
                for (int i = 0; !tour_row && i < tb.count; i++) {
                    if (tree_.e[tb.first + i].kind == after) {
                        menu_insert_entry(&tree_, a, b, i + 1, EK_TOUR, "Menu tour", 0);
                        tour_row = true;
                    }
                }
            }
        }
    }
    // T228 DC1: a node's `hide` ("not shown while the state has a value") holds in a flat list too. A screen reads it at every draw (item()); a list's
    // rows are fixed, so the row is taken out here, when the menu is built (at start and once the libraries are loaded)
    for (int a = 0; a < tree_.nareas; a++) {
        for (int b = 0; b < tree_.a[a].ntabs; b++) {
            const MenuTab &tb = tree_.a[a].tabs[b];
            char ln[24];
            ui_name(tb.layout, ln, sizeof(ln));
            const bool flat = !ln[0];                                // no screen layout: the tab is a list, with or without sections
            for (int i = tb.count - 1; flat && i >= 0; i--) {
                const MenuEntry &e = tree_.e[tb.first + i];
                char spec[64], v[16];
                if (e.kind == EK_SETTING && setting_off(c_, e.index)) {
                    menu_drop_entry(&tree_, a, b, i);
                    continue;
                }
                if (e.kind == EK_TASK && task_off(c_, e.index)) {                 // T228 R21: a task whose show_state does not hold is not listed
                    menu_drop_entry(&tree_, a, b, i);
                    continue;
                }
                if (tb.layout || e.kind != EK_NODE || !ui_attr(tree_.nodes[e.index].attr, "hide", spec, sizeof(spec))) {
                    continue;
                }
                spec_text(spec, v, sizeof(v));
                if (v[0]) {
                    menu_drop_entry(&tree_, a, b, i);
                }
            }
        }
    }
    show_sig_ = show_sig();
}

uint32_t MenuCtl::show_sig() const
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < c_->desc->nsettings; i++) {
        if (c_->desc->settings[i].show_state) {
            h = (h ^ (setting_off(c_, i) ? 1u : 2u)) * 16777619u;
        }
    }
    for (int i = 0; i < c_->desc->ntasks; i++) {
        if (c_->desc->tasks[i].show_state) {
            h = (h ^ (task_off(c_, i) ? 3u : 4u)) * 16777619u;
        }
    }
    for (int i = 0; i < tree_.nnodes; i++) {                           // T228 R21: a node's `hide` in a flat list is read when the tree is made: a change of the state makes it again
        char spec[64], v[16];
        if (ui_attr(tree_.nodes[i].attr, "hide", spec, sizeof(spec))) {
            spec_text(spec, v, sizeof(v));
            h = (h ^ (v[0] ? 1u : 2u)) * 16777619u;
        }
    }
    for (int a = 0; a < tree_.nareas; a++) {                          // T262 P3: a tab that comes or goes with its `show` state
        for (int b = 0; b < tree_.a[a].ntabs; b++) {
            h = (h ^ (tab_off(a, b) ? 5u : 6u)) * 16777619u;
        }
    }
    return h;
}

bool MenuCtl::sync_show()
{
    if (show_sig() == show_sig_) {
        return false;
    }
    const MenuTab &was = cur();
    char was_id[40];
    snprintf(was_id, sizeof(was_id), "%s", was.id ? was.id : "");
    MenuEntry keep = { EK_HEADING, 0, -1, false };
    if (was.count > 0 && sel_[area_][tab_] >= 0 && sel_[area_][tab_] < was.count) {
        keep = tree_.e[was.first + sel_[area_][tab_]];
    }
    build_tree();
    if (area_ >= tree_.nareas) {                                       // a page that came or went moves the tabs after it: find this one again by its id
        area_ = 0;
    }
    {
        int t = -1;
        for (int b = 0; was_id[0] && b < tree_.a[area_].ntabs; b++) {
            if (tree_.a[area_].tabs[b].id && !strcmp(tree_.a[area_].tabs[b].id, was_id)) {
                t = b;
                break;
            }
        }
        if (t >= 0) {
            tab_ = t;
        } else if (tab_ >= tree_.a[area_].ntabs) {
            tab_ = 0;
        }
    }
    for (int a = 0; a < tree_.nareas; a++) {
        for (int b = 0; b < tree_.a[a].ntabs; b++) {
            const int n = tree_.a[a].tabs[b].count;
            if (sel_[a][b] >= n) {
                sel_[a][b] = n > 0 ? n - 1 : 0;
            }
            if (first_[a][b] >= n) {
                first_[a][b] = n > 0 ? n - 1 : 0;
            }
        }
    }
    const MenuTab &now = cur();
    for (int i = 0; keep.index >= 0 && i < now.count; i++) {           // the row the cursor stood on, by what it is
        const MenuEntry &e = tree_.e[now.first + i];
        if (e.kind == keep.kind && e.index == keep.index && e.label == keep.label) {
            sel_[area_][tab_] = i;
            break;
        }
    }
    if (tab_off(area_, tab_)) {                                         // T262 P3: the tab on screen went away with its state: the first tab that is shown
        const int f = first_shown_tab(area_);                           // (every tab of the area off: that is the first tab, and the cursor is there already - go() would only reset the screen again)
        if (f != tab_) {
            go(area_, f);
        }
    }
    refocus();
    find_refresh();                                                    // T192.4: an open overlay indexes the tree that is now
    return true;
}

// T262 P8: on a screen the focused row may hide (its `hide` state got a value): the focus goes to the next row that takes it, else to the one before. A hidden row stays an entry of the tab
// (item() reads `hide` per draw), so the cursor would stay on a row nobody sees.
void MenuCtl::refocus()
{
    if (!screen() || is_browser() || rows() == 0) {
        return;
    }
    int &s = sel_[area_][tab_];
    const int n = rows();
    Item it;
    if (s < 0 || s >= n) {
        return;
    }
    item(s, &it);
    if (!it.hidden) {
        return;
    }
    for (int dir = 1; dir >= -1; dir -= 2) {
        for (int k = s + dir; k >= 0 && k < n; k += dir) {
            item(k, &it);
            if (it.kind != IK_VALUE && it.kind != IK_HEADING && it.kind != IK_INFO && !it.hidden) {
                s = k;
                return;
            }
        }
    }
}

// The tree from the descriptor and what is contributed to it (contrib.h). The run loop calls it again once the libraries are loaded.
void MenuCtl::rebuild()
{
    tour_have_ = coretour_exists(c_);                              // T299 D12: the F8 row of a core that ships a tour (its file on the card or in its .cor)
    build_tree();
    if (area_ >= tree_.nareas) {
        area_ = 0;
    }
    if (tab_ >= tree_.a[area_].ntabs) {
        tab_ = 0;
    }
    memset(sel_, 0, sizeof(sel_));
    memset(first_, 0, sizeof(first_));
    memset(last_tab_, 0, sizeof(last_tab_));
    unheading();
    find_refresh();
    if (pick_ && pick_dyn_ && pl_mode_ == PL_NODE) {                 // T262 review 4: pl_node_ points into the tree that is gone: the list is closed, nothing runs
        pick_ = pick_dyn_ = false;
        picklist_free(&pl_);
        pl_mode_ = PL_OP;
        pl_node_ = 0;
        set_status("The menu changed", false);
    }
    if (sf_kept_) {
        pick_ = pick_form_ = false;                                  // the results the form kept belong to a source of the tree that is gone
        sf_drop_kept();
    }
    sf_src_ = -1;                                                    // the search form's source is an index into the sources of the tree that is gone: This device
    if (pick_modes_) {                                               // T187 D5: the screen changed under the page: the rows are made again, the cursor keeps its mode
        pick_modes_refresh(true);
        pick_n_ = pm_.n;
    }
}

bool MenuCtl::closable() const
{
    return !(c_->desc->needs_program && !c_->program_loaded);
}

const char *MenuCtl::session_word(bool upper) const
{
    if (c_->paused) {
        return upper ? "PAUSED" : "Paused";
    }
    if (!closable()) {
        return upper ? "WAITING" : "Waiting";
    }
    if (c_->menu_open && c_->started && libtab_holds()) {          // a core without the freeze block has nothing held: its machine runs under the menu
        return upper ? "FROZEN" : "Frozen";
    }
    return upper ? "RUNNING" : "Running";
}

void MenuCtl::set_status(const char *s, bool bad)
{
    snprintf(status_, sizeof(status_), "%s", s);
    if (const RomsApi *rx = roms_api()) {
        rx->parts_one_line(status_);                         // T258 D12: the status is one line: the names of an image parts read on as one; other texts with lines stay as they were
    }
    status_bad_ = bad;
}

// The tab whose only entry is the browser; -1 when the core has none (it always has one today).
static void find_browser(const MenuTree &t, int *area, int *tab)
{
    *area = *tab = 0;
    for (int a = 0; a < t.nareas; a++) {
        for (int b = 0; b < t.a[a].ntabs; b++) {
            const MenuTab &tb = t.a[a].tabs[b];
            if (tb.count == 1 && t.e[tb.first].kind == EK_BROWSER) {
                *area = a;
                *tab = b;
                return;
            }
        }
    }
}

bool MenuCtl::is_browser() const
{
    const MenuTab &tb = cur();
    return tb.count == 1 && tree_.e[tb.first].kind == EK_BROWSER;
}

bool MenuCtl::is_home() const
{
    const MenuTab &tb = cur();
    return tb.home && !pick_;                                       // T307: a pick screen opened from Home (Load config...) is a list page with its window, not Home's panel
}

// What is in a media slot, null when it is empty: a state with no text is an empty slot as one with none is (the session line reads it so too)
static const char *slot_text(CoreCtx *c, const MediaSlot &m)
{
    const char *w = ops_state(c, m.state);
    return w && *w ? w : 0;
}

// The dominant line of the Home panel: the program the machine is running, or what it is waiting for.
void MenuCtl::session_line(char *out, int n) const
{
    for (int i = 0; i < c_->desc->nmedia; i++) {
        const char *w = ops_state(c_, c_->desc->media[i].state);
        if (w && *w) {
            snprintf(out, n, "%s", w);
            return;
        }
    }
    snprintf(out, n, "%s", c_->started ? c_->desc->title : (c_->desc->needs_program ? c_->desc->needs_program : "held"));
}

void MenuCtl::info_line(int which, char *out, int n) const
{
    out[0] = 0;
    h_->info(which, out, n);
}

void MenuCtl::video_line(char *out, int n) const
{
    const char *w = ops_state(c_, menu_facts()->video_line);
    snprintf(out, n, "%s", w ? w : "");
}

static bool is_switch(const Setting &s);

bool MenuCtl::on_setting() const
{
    if (is_browser() || cur().count == 0) {
        return false;
    }
    const MenuEntry &e = tree_.e[cur().first + sel_[area_][tab_]];
    // a switch changes on RETURN and SPACE only: left and right are for choices and numbers (and a stray right arrow must not turn a drive off)
    return e.kind == EK_SETTING && !c_->desc->settings[e.index].kind && !is_switch(c_->desc->settings[e.index]);
}

bool MenuCtl::is_settings() const
{
    const MenuTab &tb = cur();
    return tb.count > 0 && tree_.e[tb.first].kind == EK_SETTING;
}

void MenuCtl::go(int area, int tab)
{
    if (area < 0 || area >= tree_.nareas) {
        return;
    }
    bool moved = area != area_ || tab != tab_;
    if (mount_slot_ >= 0 && tab_ >= 0 && !(tree_.a[area].ntabs > tab && tab >= 0 && tree_.a[area].tabs[tab].count == 1 && tree_.e[tree_.a[area].tabs[tab].first].kind == EK_BROWSER)) {
        end_mount();                                                // T212: the Library mount ends when the person leaves the Library
    }
    area_ = area;
    tab_ = (tab >= 0 && tab < tree_.a[area].ntabs) ? tab : 0;
    if (tab_off(area, tab_)) {                                       // T262 P3: a tab whose `show` state is empty is not a place to be
        tab_ = first_shown_tab(area);
    }
    last_tab_[area] = cur().page && cur().parent >= 0 ? cur().parent : tab_;      // the key of the area comes back to the tab, not to the page it opened
    if (moved) {                                                     // a message of the tab before is not about this one; a switch that has a message of its own sets it after go()
        status_[0] = 0;
        status_bad_ = false;
        paged_ = false;                                              // T296: "this list is longer than its window" belongs to the page that drew it; the next frame says it again (Home's page never says it: + and - are the volume there, T307 D6)
    }
    chooser_ = false;
    entry_ = false;
    learn_ = -1;
    pick_ = false;
    pick_dyn_ = false;
    pick_form_ = false;
    pick_new_ = false;
    sf_edit_ = -1;
    sf_kept_ = false;
    pl_from_search_ = false;
    pick_release();
    pick_sets_ = false;
    pick_modes_ = false;
    fm_.view = false;
    search_edit_ = false;
    entry_rename_ = false;
    entry_mset_ = false;
    if (app_mode_ && moved) {
        app_start();                                                // the application's own tab is shown now: its `enter` operation runs
        go_ran_ = true;
    } else if (!app_mode_) {
        char gn[40];
        if (layout_is("terminal") && layout_param("grid", gn, sizeof(gn)) && menu_grid_enter(gn)) {      // a text screen of a library starts what it needs when it is shown (the monitor's session)
            go_ran_ = true;
        }
    }
    if (moved && cur().page) {                                      // T228 R21: a page that is opened reads what its device holds (FW at_open_config): a node with ui `open = <op>` runs it
        const MenuTab &pg = cur();
        for (int i = 0; i < pg.count; i++) {
            const MenuEntry &pe = tree_.e[pg.first + i];
            char oop[64];
            if (pe.kind == EK_NODE && tree_.nodes[pe.index].attr && ui_attr(tree_.nodes[pe.index].attr, "open", oop, sizeof(oop)) && oop[0]) {
                OpResult pr;
                m_call(c_, oop, 0, 0, &pr);
                go_ran_ = true;
            }
        }
    }
    if (is_browser()) {
        if (fm_.vmode == 1 && !search_tab()) {                         // the search's list belongs to its own tab
            fm_.vmode = 0;
        }
        fm_.refresh_roots();                                            // the media chips: an FTP host set since the last visit, a result list that came
        if (!(search_tab() && !fm_.vmode)) {                            // T262 D4: the idle Search tab lists no folder: reading one (a long one, a network medium) held the tab blank for a second
            fm_.load_dir();
        }
        if (search_tab() && !fm_.vmode) {
            fm_.nlist = 0;                                                      // no folder listing under a field that has not been used
            fm_.lib_sync();
            set_status("Press RETURN and type a part of the name", false);   // 1-3 stay the tab keys until a field is open
        }
    }
    fm_.lib_sync();
    settle();
}

bool MenuCtl::heading(int i)
{
    if (busy_page() || wizard() || pick_ || entry_ || is_browser() || i < 0 || i >= cur().count) {
        return false;
    }
    const MenuEntry &e = tree_.e[cur().first + i];
    // T212 R10: a row that only shows (a heading, an information line, a media slot that is no drive) takes no focus
    return e.kind == EK_HEADING || e.kind == EK_INFO || (e.kind == EK_MEDIA && !menu_slot_is_drive(c_->desc->media[e.index]))
        || (e.kind == EK_NODE && tree_.nodes[e.index].kind == LN_STATE);          // a state line of a TOML (Uptime, SD card, Ethernet status ...) only shows
}

bool MenuCtl::title_row(int i)
{
    if (!heading(i)) {
        return false;
    }
    return tree_.e[cur().first + i].kind == EK_HEADING;
}

int MenuCtl::first_hint() const
{
    return is_browser() ? 0 : first_[area_][tab_];
}

void MenuCtl::note_first(int first)
{
    win_first_ = first;
    if (!is_browser() && !pick_ && !busy_page() && !wizard() && !entry_) {
        first_[area_][tab_] = first;
    }
}

// A flat list that opens (or is built again) with a heading selected: the next row that takes the focus, else the one before.
void MenuCtl::unheading()
{
    int n = rows();
    int &s = sel_[area_][tab_];
    if (!heading(s)) {
        return;
    }
    int k = s;
    while (k < n && heading(k)) {
        k++;
    }
    if (k >= n) {
        k = s;
        while (k >= 0 && heading(k)) {
            k--;
        }
    }
    if (k >= 0 && k < n) {
        s = k;
    }
}

void MenuCtl::settle()
{
    unheading();
    if (!screen() || is_browser() || rows() == 0) {
        return;
    }
    Item it;
    for (int tries = 0; tries < rows(); tries++) {                  // the first row that takes focus: not a value line, not hidden, not greyed
        item(sel_[area_][tab_], &it);
        if (!(it.kind == IK_VALUE || it.kind == IK_HEADING || it.kind == IK_INFO || it.hidden)) {
            break;
        }
        int before = sel_[area_][tab_];
        move(1);
        if (sel_[area_][tab_] == before) {
            break;
        }
    }
    if (app_mode_) {                                                // an application's screen starts on something that does something: its first button (a question's rows are only text)
        int first = -1, any = -1;
        for (int i = 0; i < rows() && first < 0; i++) {
            Item b;
            item(i, &b);
            if (b.kind == IK_BUTTON && !b.hidden && b.enabled) {
                if (any < 0) {
                    any = i;
                }
                if (b.primary) {
                    first = i;
                }
            }
        }
        if (first < 0) {
            first = any;
        }
        Item cur_it;
        item(sel_[area_][tab_], &cur_it);
        if (first >= 0 && !(cur_it.kind == IK_BUTTON && !cur_it.hidden && cur_it.enabled)) {
            sel_[area_][tab_] = first;
        }
    }
}

void MenuCtl::open()
{
    find_close();                           // T192.4: a close that did not pass leave() (exit_to_machine) left the overlay open: it would swallow every key with nothing drawn
    pend_on_ = false;
    wait_on_ = false;
    sync_show();                            // T228 R21: what the machine holds may have changed while the menu was closed (a GEOS RAM drive in the REU)
    chooser_ = false;
    entry_ = false;
    pick_new_ = false;
    learn_ = -1;
    area_ = 0;
    tab_ = 0;
    if (!closable()) {                      // a core that waits for a program opens in the browser
        int a, b;
        find_browser(tree_, &a, &b);
        area_ = a;
        tab_ = b;
    }
    if (tab_off(area_, tab_)) {             // T262 P3: sync_show() above did not look when nothing changed; a tab that is off is not a place to open on
        tab_ = first_shown_tab(area_);
    }
    status_[0] = 0;
    status_bad_ = false;
    fm_.open_home_if_set();                                         // the Library opens where the host's File Browser does: on the media level ("/"), and later where it was left (T104.2, Alex 2026-10-29)
    fm_.load_dir();
    settle();
    if (reopen_.valid && !app_mode_ && closable() && fm_.reopen_last()) {   // T192.3 D30: where it was left
        reopen_restore();
    }
    if (!app_mode_) {
        take_screen();                                                  // T228 R1: a hotkey of the core asked for a screen (Timewarp, Monitor): the menu opens there
    }
    if (pend_goto_[0]) {                                                // T256 D13: goto_screen of a library while the menu was closed
        char spec[sizeof(pend_goto_)];
        strcpy(spec, pend_goto_);
        pend_goto_[0] = 0;
        goto_spec(spec);
    }
    if (!app_mode_) {
        take_ask();                                                     // T305 S3: a Power cycle / Power off hotkey: the menu opens on its F8 row with the question up
    }
    if (pend_say_[0]) {
        set_status(pend_say_, pend_say_bad_);
        pend_say_[0] = 0;
    }
    if (!closable() && c_->desc->needs_program) {                  // after the moves above: go() clears the status of the place it leaves
        set_status(c_->desc->needs_program, false);
    }
    if (c_->notice_pending) {
        set_status(c_->notice, true);
        c_->notice_pending = false;
    }
}

void MenuCtl::leave()
{
    find_close();
    tour_end();                                                     // T299: a tour does not outlive the menu
    wait_on_ = false;                       // T305 (third review): a confirmed operation that waits and has not run yet does not run after the menu is gone
    if (app_mode_) {
        return;
    }
    Reopen &r = reopen_;
    r = Reopen();
    r.valid = true;
    r.area = area_;
    r.tab = tab_;
    snprintf(r.area_name, sizeof(r.area_name), "%s", tree_.a[area_].name ? tree_.a[area_].name : "");
    snprintf(r.tab_id, sizeof(r.tab_id), "%s", tab_id());
    r.scroll = scroll_;
    if (is_browser()) {
        if (!fm_.vmode && fm_.image_ft < 0) {
            snprintf(r.folder, sizeof(r.folder), "%s", fm_.path);
        }
        if (fm_.sel >= 0 && fm_.sel < fm_.nlist) {
            snprintf(r.row, sizeof(r.row), "%s", fm_.list[fm_.sel].name);
        }
    } else if (rows() > 0 && sel_[area_][tab_] < rows()) {
        Item it;
        item(sel_[area_][tab_], &it);
        snprintf(r.row, sizeof(r.row), "%s", it.ident);
    }
}

// open() has put the menu on Home; the place of the last leave() is looked up in the tree as it is now. Whatever is gone falls back: an area to Home, a tab to the area's
// first, a folder to the nearest one above that still lists, a row to the tab's first.
void MenuCtl::reopen_restore()
{
    const Reopen &r = reopen_;
    int a = 0;
    for (int i = 0; i < tree_.nareas; i++) {
        if (!strcmp(tree_.a[i].name ? tree_.a[i].name : "", r.area_name)) {
            a = i;
            break;
        }
    }
    int t = -1;
    for (int i = 0; i < tree_.a[a].ntabs && r.tab_id[0]; i++) {
        const char *id = tree_.a[a].tabs[i].id;
        if (id && !strcmp(id, r.tab_id)) {
            t = i;
            break;
        }
    }
    bool exact = t >= 0;
    if (t < 0) {
        t = (!r.tab_id[0] && a == r.area && r.tab < tree_.a[a].ntabs) ? r.tab : 0;
        exact = !r.tab_id[0] && a == r.area && t == r.tab;
    }
    if (tab_is_hidden(a, t)) {
        t = 0;
        exact = false;
    }
    if (a != area_ || t != tab_) {
        go(a, t);
    }
    bool same_view = exact && (a == r.area || !strcmp(tree_.a[a].name ? tree_.a[a].name : "", r.area_name));
    if (is_browser()) {
        if (r.folder[0] && !fm_.vmode) {
            fm_.vmode = 0;
            fm_.image_ft = -1;
            if (strcmp(fm_.path, r.folder)) {
                snprintf(fm_.path, sizeof(fm_.path), "%s", r.folder);
                fm_.sel = 0;
                fm_.load_dir();
            }
            while (!fm_.dir_ok && strcmp(fm_.path, "/")) {
                fm_.parent_dir();                                    // the folder is gone: the nearest one above that lists
                same_view = false;
            }
        }
        int found = -1;
        for (int i = 0; i < fm_.nlist && r.row[0]; i++) {
            if (!strcmp(fm_.list[i].name, r.row)) {
                found = i;
                break;
            }
        }
        fm_.sel = found >= 0 ? found : 0;
        same_view = same_view && found >= 0;
        fm_.lib_sync();
    } else {
        int found = -1;
        for (int i = 0; i < rows() && r.row[0]; i++) {
            Item it;
            item(i, &it);
            if (!strcmp(it.ident, r.row)) {
                found = i;
                break;
            }
        }
        sel_[area_][tab_] = found >= 0 ? found : 0;
        same_view = same_view && found >= 0;
        settle();
    }
    scroll_ = same_view ? r.scroll : 0;                              // the screen starts its window there
    scroll_rev_++;
}

// The drive page's title is the slot's own name, worked out at every paint: the name may follow a setting (the bus ID, T292 P1) that changes while the page is open.
void MenuCtl::fill_drive_title() const
{
    media_label(c_, c_->desc->media[drive_slot_], drive_title_, sizeof(drive_title_));
    for (size_t k = strlen(drive_title_); k > 0 && drive_title_[k - 1] == ':'; k--) {      // without the colon a descriptor keeps in the name ("Drive 8:")
        drive_title_[k - 1] = 0;
    }
}

const char *MenuCtl::drive_title() const
{
    if (drive_slot_ < 0 || !cur().id || strcmp(cur().id, "drive")) {
        return cur().name;
    }
    fill_drive_title();
    return drive_title_;
}

const char *MenuCtl::title() const
{
    if (pick_) {
        return pick_form_ ? "Search" : pick_modes_ ? "Picture" : pick_sets_ ? "Load config" : pick_dyn_ ? pl_title_ : pick_path_;
    }
    if (busy_) {
        if (job_node_) {                                             // T262 D4: the words of the job stand in its row; the title says it once only when it is another text
            char bz[64];
            job_busy(bz, sizeof(bz));
            if (!strcmp(bz, job_task_->label)) {
                snprintf(title_buf_, sizeof(title_buf_), "%s", cur().name ? cur().name : "");
                return title_buf_;
            }
        }
        return job_task_->label;
    }
    if (const MenuWizard *w = wizard()) {
        const char *t = ops_state(c_, w->title);
        return t ? t : "";
    }
    return is_browser() ? fm_.path : drive_title();
}







// The media the browser lists can turn up later than the menu does (a USB stick still being mounted while the core starts): the run loop asks every two seconds. The
// Library's own folder is read again and the cursor follows its entry by name (filemgr.cc). Nothing is read while a prompt, a sheet or a job holds the screen.
bool MenuCtl::relist()
{
    if (!is_browser() || chooser_ || entry_ || pick_ || busy_ || (search_tab() && !fm_.vmode)) {      // the idle Search tab lists nothing, so there is nothing to read again
        return false;
    }
    return fm_.relist();
}

void MenuCtl::browse_row(int i, BrowseRow *r) const
{
    char marks[160];
    marks[0] = 0;
    if (!layout_param("marks", marks, sizeof(marks))) {                  // the tab's ui `marks` = "A=state,C=state": [A] in drive A, [C] in the port, [P] the last program
        marks[0] = 0;
    }
    fm_.browse_row(i, r, marks);
}

int MenuCtl::entries()
{
    return rows() - (is_browser() && !chooser_ && !entry_ && !pick_ && !busy_ && list_cut() ? 1 : 0);
}

int MenuCtl::rows()
{
    if (busy_page() || wizard()) {
        return 1;
    }
    if (pick_) {
        if (pick_form_) {
            return sf_edit_ >= 0 ? 1 : sf_rows();                    // T262 P5: the form, or the one line being typed
        }
        if (pick_new_) {
            return 1;                                                // the name of the new folder being typed
        }
        return pick_modes_ ? pm_.n : pick_sets_ ? pick_n_ : pick_dyn_ ? pick_dyn_rows() : pick_head() + pick_n_;
    }
    if (entry_ && entry_text_mode_) {
        return 1;
    }
    if (is_browser()) {
        if (entry_) {
            return 1;
        }
        if (chooser_) {
            return chooser_n_;
        }
        return fm_.nlist + (fm_.has_note() ? 1 : 0);                // the line "... more not shown" (or Loading, or the medium's reason) is the last row, no entry
    }
    return cur().count;
}

int MenuCtl::selected() const
{
    if (busy_page() || wizard()) {
        return 0;
    }
    if (pick_) {
        return (pick_form_ && sf_edit_ >= 0) || pick_new_ ? 0 : pick_sel_;
    }
    if (entry_ && entry_text_mode_) {
        return 0;
    }
    if (is_browser()) {
        return entry_ ? 0 : (chooser_ ? chooser_sel_ : fm_.sel);
    }
    return sel_[area_][tab_];
}

// The entry's text and the cursor in the row's value: the cursor is a '_' where the next character goes; a text that does not fit scrolls so the cursor
// stays in sight, ".." marks what is hidden (app/edit le_row). mask: a secret shows that character for every one.
void MenuCtl::entry_row(char *right, int rn, char mask)
{
    const int vis = ENTRY_VIS < rn - 1 ? ENTRY_VIS : rn - 1;
    le_row(&entry_le_, vis, mask, right, rn);
}

void MenuCtl::entry_load(const char *text, int max)
{
    le_init(&entry_le_, text, max > LE_MAX ? LE_MAX : max, 0);
}

void MenuCtl::row(int i, char *left, int ln, char *right, int rn, bool *active, char *sub, int sn)
{
    left[0] = right[0] = 0;
    if (sub && sn) {
        sub[0] = 0;
    }
    *active = true;
    if (busy_page()) {
        job_text(left, ln, right, rn, sub, sub ? sn : 0);
        return;
    }
    if (const MenuWizard *w = wizard()) {                           // a wizard of a module is up: its three texts
        const char *l = ops_state(c_, w->left), *r = ops_state(c_, w->right), *sb = ops_state(c_, w->sub);
        snprintf(left, ln, "%s", l ? l : "");
        snprintf(right, rn, "%s", r ? r : "");
        if (sub && sn) {
            snprintf(sub, sn, "%s", sb ? sb : "");
        }
        return;
    }
    if (pick_ && pick_form_) {                                       // T262 P5: the search form
        const int last = sf_rows() - 1;
        if (sf_edit_ >= 0) {                                          // the text being typed
            sf_label(sf_edit_, left, ln);
            entry_row(right, rn);
            if (sub && sn) {
                snprintf(sub, sn, "Type the text, DEL deletes, RETURN takes it, <- cancels");
            }
            return;
        }
        sf_label(i, left, ln);
        if (i == 0) {
            char nm[40] = "This device";
            if (sf_src_ >= 0 && sf_src_ < c_->merge->nsrcs && !ui_attr(c_->merge->srcs[sf_src_].n.attr, "search", nm, sizeof(nm))) {
                snprintf(nm, sizeof(nm), "Library");
            }
            snprintf(right, rn, "%s", nm);
        } else if (sf_kept_ && i == last - 1) {
            int cnt = 0;
            for (int k = 0; k < pl_.n; k++) {
                PickRow kr;
                picklist_get(pl_, k, &kr);
                cnt += !kr.note && !kr.more;
            }
            snprintf(right, rn, "%d >", cnt);
        } else if (i != last) {
            snprintf(right, rn, "%s", sf_value(i)[0] ? sf_value(i) : "Any");
        }
        if (sub && sn) {
            snprintf(sub, sn, "%s", sf_kept_ && i == last - 1 ? "RETURN opens the last results, <- cancels" : i == 0 ? "RETURN or RIGHT takes the next source" : i == last ? "RETURN searches, <- cancels" : "RETURN types the text, <- cancels");
        }
        return;
    }
    if (pick_ && pick_modes_) {                                      // T187 D5: name, then the refresh and the tags
        *active = true;
        if (i < pm_.n) {
            const PictureModeRow &m = pm_.row[i];
            snprintf(left, ln, "%s", m.name);
            if (right && rn) {
                char hz[20] = "";
                if (m.refresh_dhz) {
                    snprintf(hz, sizeof(hz), "%u.%u Hz", (unsigned)(m.refresh_dhz / 10), (unsigned)(m.refresh_dhz % 10));
                }
                snprintf(right, rn, "%s%s%s%s%s%s%s", m.now ? "now" : "", m.now && m.native ? " " : "", m.native ? "native" : "", (m.now || m.native) && m.named ? " " : "", m.named ? "EDID" : "", hz[0] && (m.now || m.native || m.named) ? "   " : "", hz);   // T187 F3: the tags stand left of the Hz so the Hz column is the right edge on every row; T316 D2: "EDID" marks a row of a core's table the screen names
            }
        }
        return;
    }
    if (pick_ && pick_dyn_) {                                       // T228 R21: a list made at run time
        PickRow pr;
        if (pl_row_at(i, &pr)) {
            *active = !pr.note && pr.tone != 5;                                // T262 D4: the tone `disabled` greys the whole row
            snprintf(left, ln, "%s", pr.label);
            if (right && rn) {
                snprintf(right, rn, "%s", pr.right);
            }
            if (sub && sn) {
                {                                                                   // T262 P1: the side lines of a list row stand in the side panel (list_side), not in the foot
                    snprintf(sub, sn, "%s", pr.note ? "Wait, the list fills by itself" : pr.more ? "RETURN asks for more rows, <- goes back" : pl_mode_ == PL_LIST ? "RETURN opens this row, <- goes back" : "RETURN takes this one, <- cancels");
                }
            }
        } else if (pick_manual()) {                                  // the last row: type the value
            *active = true;
            snprintf(left, ln, "Enter manually");
            if (sub && sn) {
                snprintf(sub, sn, "RETURN opens the text editor, <- cancels");
            }
        } else {
            *active = false;
            snprintf(left, ln, "Nothing to choose from");
        }
        return;
    }
    if (pick_ && pick_sets_) {
        if (i < pick_n_) {
            snprintf(left, ln, "%s", sets_[i]);
            if (sub && sn) {
                snprintf(sub, sn, "RETURN loads this set and resets the core");
            }
        }
        return;
    }
    if (pick_ && pick_new_) {                                       // the picker's "Create folder here": the one line being typed
        snprintf(left, ln, "New folder");
        entry_row(right, rn);
        if (sub && sn) {
            snprintf(sub, sn, "in %s - DEL deletes, RETURN creates, <- cancels", pick_path_);
        }
        return;
    }
    if (pick_ && pick_set_ >= 0 && pick_folder_) {                  // T266 D1, D2: the picker of a folder setting: "[ use this folder ]", "No folder", "Create folder here", then the folders
        if (i == 0) {
            snprintf(left, ln, "[ use this folder ]");
            if (strcmp(pick_path_, "/") == 0) {
                snprintf(left, ln, "Open a medium first");
                *active = false;
            } else if (sub && sn) {
                snprintf(sub, sn, "%s", pick_path_);
            }
        } else if (i == 1) {
            snprintf(left, ln, "No folder");
            if (sub && sn) {
                snprintf(sub, sn, "RETURN clears the setting");
            }
        } else if (i == 2) {
            snprintf(left, ln, "Create folder here");
            *active = pick_can_create();
        } else if (i - pick_head() < pick_n_) {
            const char *nm = pick_list_[i - pick_head()].name;
            snprintf(left, ln, "%s%s", nm, strcmp(nm, "..") ? "/" : "");
            if (!pick_ok_ && sub && sn) {
                snprintf(sub, sn, "This folder cannot be read");
            }
        }
        return;
    }
    if (pick_ && pick_set_ >= 0) {                                  // T185 D4: the selector of a file
        if (i == 0) {
            snprintf(left, ln, "No file");
            if (sub && sn) {
                snprintf(sub, sn, "RETURN clears the selection");
            }
        } else if (i - 1 < pick_n_) {
            const FsEntry &fe = pick_list_[i - 1];
            snprintf(left, ln, "%s%s", fe.name, fe.dir && strcmp(fe.name, "..") ? "/" : "");
            if (!fe.dir && right && rn) {
                char sz[21];
                if (fs_size_known(fe.size)) {
                    snprintf(right, rn, "%s bytes", u64_dec(fe.size, sz));     // T251 D1: exFAT files can exceed 4 GiB
                } else {
                    snprintf(right, rn, "-");
                }
            }
            if (!pick_ok_ && sub && sn) {
                snprintf(sub, sn, "This folder cannot be read");
            }
        }
        return;
    }
    if (pick_) {
        if (i == 0) {
            snprintf(left, ln, "%s", pick_task_ && pick_task_->pick_label ? pick_task_->pick_label : "Create here");
            if (strcmp(pick_path_, "/") == 0) {
                snprintf(left, ln, "Open a medium first");
                *active = false;
            } else if (sub && sn) {
                snprintf(sub, sn, "%s", pick_path_);
            }
        } else if (i - 1 < pick_n_) {
            snprintf(left, ln, "%s%s", pick_list_[i - 1].name, strcmp(pick_list_[i - 1].name, "..") ? "/" : "");
            if (!pick_ok_ && sub && sn) {
                snprintf(sub, sn, "This folder cannot be read");
            }
        }
        return;
    }
    if (entry_ && entry_text_mode_) {
        if (learn_ >= 0) {                                                        // T207: the row being learned says what it waits for
            const Setting &ls = c_->desc->settings[learn_];
            snprintf(left, ln, "%s", hkx_learn_is_modifier(c_, learn_) ? "Press the new modifier key" : "Press the new key");
            snprintf(right, rn, "<- or RUN/STOP cancels");   // <- is ESC (menukeytab.cc KS_ALIAS): text_key cancels; RUN/STOP (a USB ESC): learn_poll
            if (sub && sn) {
                snprintf(sub, sn, "For %s", ls.label);
            }
            return;
        }
        if (confirm_node_ || confirm_task_ || flow_q_ || remote_q_) {             // a question: RETURN does it, ESC does not
            snprintf(left, ln, "%s", confirm_q_);
            snprintf(right, rn, remote_q_ && remote_all_ ? "RETURN yes   A all   <- no" : "RETURN yes   <- no");
            if (sub && sn) {
                snprintf(sub, sn, "Nothing happens until you answer");
            }
            return;
        }
        if (entry_mset_) {
            snprintf(left, ln, "Save config as");
            entry_row(right, rn);
            if (sub && sn) {
                snprintf(sub, sn, "What is mounted now, in the core's media folder - DEL deletes, RETURN saves, <- cancels");
            }
            return;
        }
        if (entry_rename_ || search_edit_) {
            snprintf(left, ln, "%s", search_edit_ ? "Search the Library" : (rename_path_[0] ? "Rename to" : "New folder"));
            entry_row(right, rn);
            if (sub && sn) {
                snprintf(sub, sn, search_edit_ ? "? is any character - RETURN searches, DEL deletes, <- cancels" : "DEL deletes, RETURN renames, <- cancels");
            }
            return;
        }
        if (prompt_) {
            snprintf(left, ln, "%s", prompt_q_);
            entry_row(right, rn, prompt_secret_ ? '*' : 0);
            if (sub && sn) {
                snprintf(sub, sn, "Type the text, DEL deletes, RETURN takes it, <- cancels");
            }
            return;
        }
        if (ask_node_) {
            snprintf(left, ln, "%s", ask_q_);
            entry_row(right, rn);
            if (sub && sn) {
                snprintf(sub, sn, "Into %s - DEL deletes, RETURN takes it, <- cancels", c_->media_dir[0] ? c_->media_dir : "the first medium");
            }
            return;
        }
        if (entry_set_ >= 0) {                                       // a text setting
            snprintf(left, ln, "%s", c_->desc->settings[entry_set_].label ? c_->desc->settings[entry_set_].label : c_->desc->settings[entry_set_].key);
            entry_row(right, rn, c_->desc->settings[entry_set_].kind == 2 ? '*' : 0);
            if (sub && sn) {
                snprintf(sub, sn, "Type the text, DEL deletes, RETURN takes it, <- cancels");
            }
            return;
        }
        snprintf(left, ln, "%s", entry_task_->ask);
        entry_row(right, rn);
        if (sub && sn) {
            if (c_->media_dir[0] && entry_task_->pick_dir) {
                snprintf(sub, sn, "Into %s - DEL deletes, RETURN takes it, <- cancels", c_->media_dir);
            } else {
                snprintf(sub, sn, "Type the name, DEL deletes, RETURN takes it, <- cancels");
            }
        }
        return;
    }
    if (is_browser()) {
        if (entry_) {
            snprintf(left, ln, "%s", entry_act_->ask);
            entry_text(right, rn);
            if (sub && sn) {
                snprintf(sub, sn, "Hex digits, DEL deletes, RETURN starts, <- cancels");
            }
            return;
        }
        if (chooser_) {
            snprintf(left, ln, "%s", chooser_acts_[i].label);
            return;
        }
        if (i == fm_.nlist && fm_.has_note()) {
            fm_.note_text(left, ln);
            return;
        }
        if (i >= fm_.nlist) {
            return;
        }
        snprintf(left, ln, "%s%s", fm_.list[i].name, fm_.list[i].dir ? "/" : "");
        if (!fm_.list[i].dir) {
            fs_size_kb(right, (size_t)rn, fm_.list[i].size);
        }
        return;
    }
    const MenuEntry &e = tree_.e[cur().first + i];
    if (e.kind == EK_MEDIA) {
        media_label(c_, c_->desc->media[e.index], left, (size_t)ln);
    } else {
        snprintf(left, ln, "%s", e.label);
    }
    switch (e.kind) {
    case EK_TASK:
        if (e.dialog) {                                  // T216 D11: a dialog task in a settings tab shows ">" like Hotkeys
            snprintf(right, rn, ">");
        }
        break;
    case EK_MEDIA: {
        const char *w = slot_text(c_, c_->desc->media[e.index]);
        const bool drive = menu_slot_is_drive(c_->desc->media[e.index]);
        snprintf(right, rn, "%s", w ? w : (c_->desc->media[e.index].mount ? "Empty - RETURN to mount" : (drive ? "Empty" : "Not set")));      // T212 R11: an empty drive says how to fill it
        *active = drive;
        break;
    }
    case EK_SETTING: {
        const Setting &s = c_->desc->settings[e.index];
        int v = c_->settings->value(e.index);
        if (s.kind == 3) {                                             // a selected file: the file's name, RETURN opens the selector
            const char *t = c_->settings->text(e.index);
            const char *base = strrchr(t, '/');
            snprintf(right, rn, "%s", *t ? (base ? base + 1 : t) : "Not selected");
            const char *nt = s.note_state ? ops_state(c_, s.note_state) : 0;        // T258 D10: what the row needs, in the foot while it is selected
            if (sub && sn && (nt && *nt)) {
                snprintf(sub, sn, "%s", nt);
            } else if (sub && sn && *t) {
                snprintf(sub, sn, "%s", t);
            }
            break;
        }
        if (rom_choice_is(s)) {                                        // T311 D1: a ROM role's file: its name, Auto when none is chosen; the foot says when the chosen file was not used
            const char *t = c_->settings->text(e.index);
            while (*t == ' ') {
                t++;
            }
            const char *nt = rx_note(c_->desc, s);
            const char *ver = nt[0] ? "" : rx_version(c_->desc, &s);        // T378: the version of the file in the machine, when it is a known dump
            if (ver[0] && !*t) {
                snprintf(right, rn, "%s (%s)", s.values[1], ver);
            } else {
                snprintf(right, rn, "%s", nt[0] ? nt : *t ? t : s.values[1]);      // a chosen file that was not used: the row says so (amber) in place of the name
            }
            if (sub && sn && ver[0]) {
                snprintf(sub, sn, "In use: %s. RETURN lists the files that fit", ver);
            } else if (sub && sn) {
                snprintf(sub, sn, "%s", nt[0] ? nt : "RETURN lists the files of the core's roms folder that fit");
            }
            break;
        }
        if (s.kind) {                                                  // a text: RETURN edits it
            const char *t = c_->settings->text(e.index);
            while (*t == ' ') {
                t++;
            }
            if (s.kind == 2 && *t) {
                int n = (int)strlen(t) < 12 ? (int)strlen(t) : 12;
                for (int k = 0; k < n; k++) {
                    right[k < rn - 1 ? k : rn - 2] = '*';
                }
                right[n < rn - 1 ? n : rn - 1] = 0;
            } else if (s.kind == 4 && *t) {                          // T266 D4: a folder's path, cut in the middle when it is long
                const int len = (int)strlen(t);
                if (len <= FOLDER_SHOW) {
                    snprintf(right, rn, "%s", t);
                } else {
                    const int head = (FOLDER_SHOW - 3) / 3, tail = FOLDER_SHOW - 3 - head;
                    char h[FOLDER_SHOW];                             // the board's printf knows no string precision (printf lint): the head is copied
                    memcpy(h, t, (size_t)head);
                    h[head] = 0;
                    snprintf(right, rn, "%s...%s", h, t + len - tail);
                }
                if (sub && sn) {
                    snprintf(sub, sn, "%s", t);                          // the whole path in the foot while the row is selected, as a file row's
                }
            } else {
                snprintf(right, rn, "%s", *t ? t : (s.nvalues > 1 ? s.values[1] : "Not set"));
            }
            break;
        }
        if (const char *lk = setting_lock(s)) {                          // T228 R21 (FW ConfigItem override): the state's text stands in place of the value
            snprintf(right, rn, "%s", lk);
            break;
        }
        if (s.apply && !strcmp(s.apply, PICTURE_OP) && !strcasecmp(s.key, PICTURE_KEY)) {                  // T187 D5: the row opens the page of the modes; its value is the mode in force
            snprintf(right, rn, "%s >", s.values[v]);
            break;
        }
        if (rx_set_row(c_, s, s.values[v], right, rn, sub, sn)) {         // T396 D4: the ROM set's choice: a long name cut, the file in use in the foot
            break;
        }
        snprintf(right, rn, "%s", s.values[v]);                          // T187 D3/D9: a setting that takes effect at the next reset has no second line; row_reset() says it, the row draws a mark
        break;
    }
    case EK_INFO:
        h_->info(e.index, right, rn);
        if (e.index == 4) {                                            // T311 D3: "ROMs": a role whose chosen file was not used is told first, with the role
            char warn[120];
            if (rx_warning(c_->desc, warn, sizeof(warn))) {
                char all[160];
                snprintf(all, sizeof(all), "%s; %s", warn, right);
                snprintf(right, rn, "%s", all);
            }
        }
        *active = false;
        break;
    case EK_NODE: {
        const MenuNode &n = tree_.nodes[e.index];
        if (n.kind == LN_STATE) {
            const char *w = n.state ? ops_state(c_, n.state) : 0;           // a display row (a `sub` or `chip`) names no state
            snprintf(right, rn, "%s", w ? w : "Not set");
            *active = false;
        } else if (n.kind == LN_GROUP) {
            *active = false;
        } else if (n.kind == LN_LIST) {                                      // T262 P1: the number of rows the node's state holds now; RETURN opens them
            const int cnt = picklist_count_rows(n.state ? ops_state(c_, n.state) : 0);
            if (cnt) {
                snprintf(right, rn, "%d >", cnt);
            } else {
                char em[40];
                snprintf(right, rn, "%s", ui_attr(n.attr, "empty", em, sizeof(em)) ? em : "None yet");
            }
            *active = node_ready(n);
            if (!*active && sub && sn) {
                snprintf(sub, sn, "Not available now");
            }
        } else {
            *active = node_ready(n);
            if (!*active && sub && sn) {
                snprintf(sub, sn, "Not available now");
            }
        }
        break;
    }
    case EK_HEADING:
        *active = false;
        break;
    case EK_OPENS: {                                                // T187 D2: a row that opens a page; its value is the page's first setting (the Hotkeys' modifier), then ">"
        if (e.index < 0) {                                          // T228 D18: a page of a group, no setting's value to show
            snprintf(right, rn, ">");
            break;
        }
        const Setting &s = c_->desc->settings[e.index];
        snprintf(right, rn, "%s >", s.kind ? "" : s.values[c_->settings->value(e.index)]);
        break;
    }
    default: {                                                          // the fixed entries: what a row shows is data (FixedDef)
        const FixedDef *fd = menu_fixed(e.kind, e.index);
        if (fd && fd->value_state) {
            const char *w = ops_state(c_, fd->value_state);
            snprintf(right, rn, "%s%s", w ? w : fd->value_none, fd->value_suffix ? fd->value_suffix : "");
        }
        if (fd && fd->sub_state && sub && sn) {
            const char *l = ops_state(c_, fd->sub_state);
            if (l) {
                snprintf(sub, sn, "%s", l);
            }
        }
        break;
    }
    }
}

// T187 D9: the row i of the open list is a setting whose value takes effect at the next reset (a text or a file selector has no such mark: its second line is the value).
bool MenuCtl::row_reset(int i) const
{
    if (busy_page() || wizard() || pick_ || entry_ || is_browser() || i < 0 || i >= cur().count) {
        return false;
    }
    const MenuEntry &e = tree_.e[cur().first + i];
    return e.kind == EK_SETTING && c_->desc->settings[e.index].when == WHEN_RESET && !c_->desc->settings[e.index].kind;
}

bool MenuCtl::row_warn(int i) const
{
    if (busy_page() || wizard() || pick_ || entry_ || is_browser() || i < 0 || i >= cur().count) {
        return false;
    }
    const MenuEntry &e = tree_.e[cur().first + i];
    if (e.kind == EK_SETTING) {
        const Setting &s = c_->desc->settings[e.index];
        return rom_choice_is(s) && rx_note(c_->desc, s)[0];
    }
    char w[120];
    return e.kind == EK_INFO && e.index == 4 && rx_warning(c_->desc, w, sizeof(w));
}

// The line that explains the mark: shown at the foot of a list that has marked rows while the status row says nothing else.
bool MenuCtl::ring_listed() const
{
    for (int i = 0; i < cur().count; i++) {
        if (row_reset(i)) {
            return true;
        }
    }
    return false;
}

// T209 S3 (R5): a row has one line; what else it has to say - the reason it is greyed, what RETURN does, the path behind a file name - is said here and shown
// in the foot while the row is selected. A screen's item says it in `sub`, a flat list's row in the same word.
const char *MenuCtl::sel_detail()
{
    detail_[0] = 0;
    int n = rows(), s = selected();
    if (n <= 0 || s < 0 || s >= n || (is_browser() && !chooser_)) {
        return detail_;
    }
    if (screen() && !is_browser()) {
        Item it;
        item(s, &it);
        snprintf(detail_, sizeof(detail_), "%s", it.sub);
        return detail_;
    }
    char l[120], r[120];
    bool active;
    row(s, l, sizeof(l), r, sizeof(r), &active, detail_, sizeof(detail_));
    return detail_;
}

// T187 F4 / T209: the foot line. The status says its word, else the selected row says its own; when a row of the list carries the ring, the legend of the ring stands alone
// when there is no note (T216 D10: one line, a note and the legend never share it). A status the toast chip already says is not repeated.
const char *MenuCtl::foot_line()
{
    if (status_[0] && !strcmp(status_, toast_)) {
        return "";
    }
    const char *what = status_[0] ? status_ : sel_detail();
    if (busy_ || wizard() || pick_ || entry_ || is_browser() || !ring_listed()) {
        return what;
    }
    return what[0] ? what : reset_legend();                        // T216 D10: one line; while a note shows, the ring legend is left out
}

void MenuCtl::move(int d)
{
    int n = rows();
    if (!n || entry_) {
        return;
    }
    int &s = is_browser() ? (chooser_ ? chooser_sel_ : fm_.sel) : sel_[area_][tab_];
    int was = s;
    s += d;
    if (s < 0) s = 0;
    if (s >= n) s = n - 1;
    if (is_browser() && !chooser_ && s >= fm_.nlist && fm_.nlist > 0) {      // the information line of a cut list takes no focus (ux-review R10)
        s = fm_.nlist - 1;
    }
    if (!is_browser() && heading(s)) {                              // T187: a heading takes no focus: the next row that does in the direction of the key, else the other way
        int dir = d < 0 ? -1 : 1, k = s;
        while (k >= 0 && k < n && heading(k)) {
            k += dir;
        }
        if (k < 0 || k >= n) {
            k = s;
            while (k >= 0 && k < n && heading(k)) {
                k -= dir;
            }
        }
        s = (k >= 0 && k < n) ? k : was;
    }
    // On a screen the lines that only show a value or a heading take no focus: the next one that does is the target (a step of one; a page jumps).
    if (screen() && !is_browser() && (d == 1 || d == -1)) {
        int step = d, k = s;
        while (k >= 0 && k < n) {
            Item it;
            item(k, &it);
            if (it.kind != IK_VALUE && it.kind != IK_HEADING && it.kind != IK_INFO && !it.hidden) {
                s = k;
                return;
            }
            k += step;
        }
        s = was;                                                    // nothing further that takes it: stay
    }
}

// T180 D7, T296: a page. In the F3 browser (its list, not a sheet or a text) it is listwin_page over the rows the list shows (listwin.h, the one list code of the host and
// the core application: the window moves by exactly the rows it shows, the selection keeps its row inside the margin); the sheet of a file's actions and a tab's rows the same over their own windows;
// a text field (no window of rows) moves ten.
void MenuCtl::page(int dir)
{
    if (!is_browser() && !chooser_ && !entry_ && !pick_ && !busy_ && !wizard()) {        // a page of the open tab: listwin_page over the window the screen laid out (page_rows_, win_first_)
        const int n = rows();
        int s = sel_[area_][tab_], f = win_first_;
        const int s0 = s;
        listwin_fix(s, n, page_rows_ > 0 ? page_rows_ : 1, &f);   // the window the screen draws holds the selection (a key after the last draw)
        if (n > 0 && listwin_page(&s, &f, n, page_rows_ > 0 ? page_rows_ : 1, dir)) {
            if (s != s0) {
                move(s - s0);
            }
            want_first(f);
        }
        return;
    }
    if (chooser_ && !entry_ && !pick_ && !busy_) {                  // the sheet of a file's actions (T296): the rows its window shows, as the list under it
        int s = chooser_sel_, f = scroll_;
        listwin_fix(s, chooser_n_, page_rows_ > 0 ? page_rows_ : 1, &f);
        if (listwin_page(&s, &f, chooser_n_, page_rows_ > 0 ? page_rows_ : 1, dir)) {
            chooser_sel_ = s;
            scroll_ = f;
            scroll_rev_++;
        }
        return;
    }
    if (!(is_browser() && !chooser_ && !entry_ && !pick_ && !busy_)) {
        move(dir * 10);                                             // a text field and what else has no window of rows
        return;
    }
    const int n = rows();
    int s = fm_.sel, f = scroll_;
    listwin_fix(s, n, page_rows_ > 0 ? page_rows_ : 1, &f);
    if (!listwin_page(&s, &f, n, page_rows_ > 0 ? page_rows_ : 1, dir)) {
        return;
    }
    if (s >= fm_.nlist && fm_.nlist > 0) {                          // the information line of a cut list takes no focus (R10)
        s = fm_.nlist - 1;
    }
    fm_.sel = s;
    scroll_ = f;                                                    // the screen starts its window there (as after a reopen)
    scroll_rev_++;
    want_first(f);
}

// The Library header (ux-review R5, the words of the host's browser): "773-784 of 784" - the entries only, ".." and the "more not shown" line not counted - once the list
// is longer than its window; a cut list adds "+" ("49-59 of 59+"). A list that fits says "N items".
void MenuCtl::pos_text(char *b, int n, int first, int rows_shown)
{
    int skip = fm_.nlist > 0 && !strcmp(fm_.list[0].name, "..") ? 1 : 0;
    int total = fm_.nlist - skip;
    const char *plus = list_cut() ? "+" : "";
    if (total < 0) {
        total = 0;
    }
    if (this->rows() <= rows_shown || total <= 0) {
        snprintf(b, n, "%d%s items", total, plus);
        return;
    }
    int a = first - skip < 0 ? 0 : first - skip;
    int z = first + rows_shown - skip > total ? total : first + rows_shown - skip;
    a = a >= total ? total - 1 : a;
    snprintf(b, n, "%d-%d of %d%s", a + 1, z, total, plus);
}

void MenuCtl::begin_entry(const FileAction &a, const char *file)
{
    // the default is the word the file itself holds (a PRG's load address); a file that cannot be read starts on 0
    uint8_t w[2] = { 0, 0 };
    if (CoreFile *f = c_->fs->open(file, false)) {
        if (!f->read((uint64_t)(a.ask_off < 0 ? 0 : a.ask_off), w, 2)) {
            w[0] = w[1] = 0;
        }
        c_->fs->close(f);
    }
    entry_def_ = (uint16_t)(w[0] | (w[1] << 8));
    entry_ = true;
    entry_text_mode_ = false;
    entry_act_ = &a;
    snprintf(entry_file_, sizeof(entry_file_), "%s", file);
    entry_n_ = 0;
    entry_digits_[0] = 0;
    entry_fresh_ = true;
    set_status("Type the address in hex; RETURN takes it", false);
}

void MenuCtl::entry_text(char *out, int n) const
{
    if (entry_fresh_) {
        snprintf(out, n, "$%04X", (unsigned)entry_def_);
    } else {
        snprintf(out, n, "$%s%s", entry_digits_, entry_n_ < 4 ? "_" : "");
    }
}

static int hex_value(int k)
{
    if (k >= '0' && k <= '9') return k - '0';
    if (k >= 'a' && k <= 'f') return k - 'a' + 10;
    if (k >= 'A' && k <= 'F') return k - 'A' + 10;
    return -1;
}

// Returns true when the prompt took the key. A key that leaves it (a function key, a closing key) ends the prompt and goes on to
// the normal handling; every other key is swallowed, so a digit is never a tab number while a number is being typed.
bool MenuCtl::entry_key(int k, Result *out)
{
    if (entry_text_mode_) {
        return text_key(k, out);
    }
    int h = hex_value(k);
    if (h >= 0) {
        if (entry_fresh_) {                         // the first digit replaces the default
            entry_fresh_ = false;
            entry_n_ = 0;
        }
        if (entry_n_ < 4) {
            entry_digits_[entry_n_++] = "0123456789ABCDEF"[h];
            entry_digits_[entry_n_] = 0;
        }
        *out = R_REDRAW;
        return true;
    }
    switch (k) {
    case KEY_BACK:
        if (entry_fresh_) {
            entry_fresh_ = false;
            entry_n_ = 0;
        } else if (entry_n_ > 0) {
            entry_digits_[--entry_n_] = 0;
        }
        *out = R_REDRAW;
        return true;
    case KEY_ESCAPE:
        entry_ = false;                             // back to the chooser the prompt came from; nothing runs
        set_status("Cancelled", false);
        *out = R_REDRAW;
        return true;
    case KEY_RETURN: {
        uint32_t v = entry_def_;
        if (!entry_fresh_ && entry_n_ > 0) {        // nothing typed (or typed away again): the default
            v = (uint32_t)strtoul(entry_digits_, 0, 16);
        }
        entry_ = false;
        char file[sizeof(entry_file_)];
        snprintf(file, sizeof(file), "%s", entry_file_);
        *out = run_action(*entry_act_, file, (int32_t)v);
        return true;
    }
    case KEY_F1: case KEY_F2: case KEY_F3: case KEY_F4: case KEY_F5: case KEY_F6: case KEY_F7: case KEY_F8:
    case KEY_BREAK: case KEY_F10: case KEY_SCRLOCK: case KEY_MENU:
        entry_ = false;
        return false;                               // goes on to the normal handling
    default:
        *out = R_NONE;
        return true;
    }
}

// ---- the name prompt of a task that asks (Create, Save): the text of the prompt is edited in place, the free name is the start ------------
// A new image goes into the folder the browser is on (T122 D2). On the list of the media ("/") and inside a disk image there is no folder to write
// to: the field stays empty and the first medium takes it.
void MenuCtl::note_folder()
{
    if (strcmp(fm_.path, "/") != 0 && fm_.image_ft < 0) {
        snprintf(c_->media_dir, sizeof(c_->media_dir), "%s", fm_.path);
    } else {
        c_->media_dir[0] = 0;
    }
}

// a character of a file name: not the ones FAT, the browser or a path cannot hold
static bool name_char_ok(int k)
{
    return k >= 0x20 && k <= 0x7E && !strchr("/\\:*?\"<>|", k);
}

void MenuCtl::begin_text(const Task &t)
{
    if (!t.pick_dir) {                              // a task that picked its folder has set it (begin_pick); the others write where the menu is
        note_folder();
    }
    entry_ = true;
    entry_text_mode_ = true;
    entry_task_ = &t;
    ask_node_ = 0;
    prompt_ = false;
    confirm_node_ = 0;
    char sug[LE_MAX + 1];
    sug[0] = 0;
    if (t.ask_state) {
        // The suggestion is a name. Whatever a state hands over is taken only as far as it is one: a character a name cannot hold, or the end
        // of the field, ends it, so a state that returned something else shows an empty field, never garbage (T122 board 2026-10-24).
        if (const char *p = ops_state(c_, t.ask_state)) {
            int n = 0;
            while (n < 24 && p[n] && name_char_ok((unsigned char)p[n])) {
                sug[n] = p[n];
                n++;
            }
            sug[n] = 0;
        }
    }
    entry_load(sug, 24);
    set_status("Type the name; RETURN takes it. Empty: the next free name", false);
}

void MenuCtl::begin_confirm_job(const Task *t, const char *question)
{
    entry_ = true;
    entry_text_mode_ = true;
    entry_task_ = 0;
    entry_set_ = -1;
    ask_node_ = 0;
    prompt_ = false;
    confirm_node_ = 0;
    confirm_task_ = t;
    snprintf(confirm_q_, sizeof(confirm_q_), "%s", question);
    set_status("RETURN confirms, <- cancels", false);
}

// T207: the prompt of a hotkey row or a pad-key row (T232). The keys are read from the physical keys (the USB keyboard's raw matrix and the C64 keyboard), not from the menu's key
// codes, so a key the menu itself uses (F1-F8, cursor keys, RETURN) can be learned; ESC (RUN/STOP) cancels.
void MenuCtl::begin_learn(int set)
{
    entry_ = true;
    entry_text_mode_ = true;
    entry_task_ = 0;
    entry_set_ = -1;
    ask_node_ = 0;
    prompt_ = false;
    confirm_node_ = 0;
    confirm_task_ = 0;
    learn_ = set;
    lrn_.begin(hk_read_keys(c_), hkx_learn_is_modifier(c_, set) || padkeys_is_row(c_->desc->settings[set]), c_->io->now_ms(), padkeys_is_row(c_->desc->settings[set]));   // T232: a pad-key row takes the keys held as the modifier does (SHIFT + cursor arrives as two keys); SHIFT alone does not end it
    status_[0] = 0;                                                  // the row and the foot already say it
    status_bad_ = false;
}

bool MenuCtl::learn_poll()
{
    if (learn_ < 0) {
        return false;
    }
    HkKeys got;
    if (!lrn_.poll(hk_read_keys(c_), c_->io->now_ms(), &got)) {
        return false;
    }
    const int set = learn_;
    learn_ = -1;
    entry_ = false;
    if ((got.k >> 63) & 1) {                                        // RUN/STOP is the USB keyboard's ESC: it cancels
        set_status("Cancelled", false);
        return true;
    }
    char line[96];
    const int v = hkx_learn_value(c_, set, got, line, sizeof(line));
    if (v < 0) {
        set_status(line, true);
        return true;
    }
    const Setting &s = c_->desc->settings[set];
    OpResult r;
    int rc = settings_set(c_, s.key, s.values[v], &r);
    if (rc) {
        set_status(r.msg, true);
    } else {
        snprintf(line, sizeof(line), "%s: %s", s.label, s.values[v]);
        set_status(line, false);
    }
    return true;
}

void MenuCtl::begin_confirm(const MenuNode *n, const char *question)
{
    entry_ = true;
    entry_text_mode_ = true;
    entry_task_ = 0;
    entry_set_ = -1;
    ask_node_ = 0;
    prompt_ = false;
    confirm_node_ = n;
    confirm_wait_ = 0;                                               // run_fixed sets it after this for a fixed entry that waits
    snprintf(confirm_q_, sizeof(confirm_q_), "%s", question);
    set_status("RETURN confirms, <- cancels", false);
}

void MenuCtl::begin_ask(const MenuNode *n, const char *prompt)
{
    note_folder();
    prompt_ = false;
    entry_ = true;
    entry_text_mode_ = true;
    entry_task_ = 0;
    entry_set_ = -1;
    ask_node_ = n;
    snprintf(ask_q_, sizeof(ask_q_), "%s", prompt);
    char mx[16];                                                     // T262 D4: the limit and the characters are the node's: `ask_max` (default 24), `ask_any` (a free text takes every printable character)
    int lim = ui_attr(n->attr, "ask_max", mx, sizeof(mx)) ? atoi(mx) : 24;
    lim = lim < 1 ? 24 : lim > LE_MAX ? LE_MAX : lim;
    ask_any_ = ui_attr(n->attr, "ask_any");
    char sug[LE_MAX + 1];
    sug[0] = 0;
    char st[64];
    if (ui_attr(n->attr, "ask_state", st, sizeof(st))) {
        if (const char *p = ops_state(c_, st)) {
            int k = 0;
            while (k < lim && p[k] && (ask_any_ ? (unsigned char)p[k] >= 0x20 && (unsigned char)p[k] <= 0x7E : name_char_ok((unsigned char)p[k]))) {
                sug[k] = p[k];
                k++;
            }
            sug[k] = 0;
        }
    }
    entry_load(sug, lim);
    set_status(ask_any_ ? "Type the text; RETURN takes it, <- cancels" : "Type the name; RETURN takes it, <- cancels", false);
}

void MenuCtl::begin_text_setting(int idx)
{
    const Setting &s = c_->desc->settings[idx];
    entry_ = true;
    entry_text_mode_ = true;
    entry_task_ = 0;
    ask_node_ = 0;
    prompt_ = false;
    confirm_node_ = 0;
    entry_set_ = idx;
    const int smax = s.base > 0 && s.base <= LE_MAX ? (int)s.base : 40;
    const char *t = s.kind == 2 ? "" : c_->settings->text(idx);
    while (*t == ' ') {
        t++;
    }
    entry_load(t, smax);
    set_status("Type the text; RETURN takes it, an empty text clears it, <- cancels", false);
}

// ---- the folder browser of a Create task ----------------------------------------------------------------------------------------------------
// Where it starts: the folder the menu's browser is on, else the folder of the last file the menu mounted, else the first USB stick that can be
// read. Never /sd by default (T122 board 2026-10-24: "it simply puts them in /sd"); with no stick it starts on the list of the media.
void MenuCtl::start_path(char *out, int n) const
{
    if (strcmp(fm_.path, "/") != 0 && fm_.image_ft < 0) {
        snprintf(out, n, "%s", fm_.path);
        return;
    }
    if (fm_.last_dir[0]) {
        snprintf(out, n, "%s", fm_.last_dir);
        return;
    }
    FsEntry probe[1];
    char roots[SETLOC_VOLS_MAX][SETLOC_ROOT_MAX];                    // T358 D15: each volume of the sticks ("/usb0", "/usb1/Part2"), then the card's, which is skipped
    const int nr = setloc_roots(roots, SETLOC_VOLS_MAX, false);
    for (int i = 0; i < nr; i++) {
        if (strncasecmp(roots[i], "/sd", 3) != 0 && c_->fs->list(roots[i], probe, 1) >= 0) {
            snprintf(out, n, "%s", roots[i]);
            return;
        }
    }
    snprintf(out, n, "/");
}

// The folder browser is closed: its entries go back to the heap.
void MenuCtl::pick_release()
{
    free(pick_list_);
    pick_list_ = 0;
    pick_cap_ = 0;
    pick_more_ = false;
    if (!pick_dyn_) {
        picklist_free(&pl_);                                         // a list made at run time that is not up any more gives its rows back
    }
}

void MenuCtl::load_pick()
{
    const int up = strcmp(pick_path_, "/") != 0 ? 1 : 0;           // listed into pick_list_ itself, after the ".." row; the folders are moved to the front
    int n = ListGrow::read(c_->fs, pick_path_, &pick_list_, &pick_cap_, up, &pick_more_);
    pick_ok_ = n >= 0;
    pick_n_ = 0;
    if (up && pick_list_) {
        memset(&pick_list_[0], 0, sizeof(FsEntry));
        strcpy(pick_list_[0].name, "..");
        pick_list_[0].dir = true;
        pick_n_ = 1;
    }
    for (int i = 0; i < n; i++) {
        if (pick_list_[up + i].dir || (pick_set_ >= 0 && !pick_folder_)) {         // the folder browser of a task and the picker of a folder list folders only, the selector of a file everything
            if (pick_n_ != up + i) {
                pick_list_[pick_n_] = pick_list_[up + i];
            }
            pick_n_++;
        }
    }
    if (pick_sel_ > pick_n_) {
        pick_sel_ = pick_n_;
    }
}

void MenuCtl::pick_status()
{
    char s[220];
    if (pick_set_ >= 0 && pick_folder_) {
        snprintf(s, sizeof(s), "Choose the folder for \"%s\"; \"[ use this folder ]\" takes it, LEFT goes up, <- cancels", setting_label(pick_set_));
    } else if (pick_set_ >= 0) {
        snprintf(s, sizeof(s), "Choose the file for \"%s\"; RETURN takes it, LEFT goes up, <- cancels", setting_label(pick_set_));
    } else {
        snprintf(s, sizeof(s), "Choose the folder; \"%s\" takes it, LEFT goes up, <- cancels", pick_task_ && pick_task_->pick_label ? pick_task_->pick_label : "Create here");
    }
    if (pick_more_) {                                               // the folder is longer than the memory budget (listgrow.h): said, never just cut
        size_t l = strlen(s);
        snprintf(s + l, sizeof(s) - l, " - more entries are not shown");
    }
    set_status(s, false);
}

// T185 D4: a setting of kind 3 is a file the person selects. The selector opens in the folder of the file selected now (when it can still be read), else
// where the folder browser of a Create task opens; "No file" on top clears the selection.
void MenuCtl::begin_pick_file(int idx)
{
    pick_ = true;
    pick_task_ = 0;
    pick_set_ = idx;
    pick_folder_ = c_->desc->settings[idx].kind == 4;              // T266 D1: a folder setting opens the same screen with folders only
    pick_sets_ = false;
    pick_dyn_ = false;
    pick_path_[0] = 0;
    const char *cur = c_->settings->text(idx);
    const char *slash = strrchr(cur, '/');
    bool loaded = false;                                           // T266: the folder set now was read already; not a second time
    if (pick_folder_) {                                            // opens at the folder set now, else where the Create task's browser opens, else the list of the media
        while (*cur == ' ') {
            cur++;
        }
        size_t cl = strlen(cur);
        while (cl > 1 && cur[cl - 1] == '/') {
            cl--;
        }
        pick_ok_ = false;
        if (cl && cl < sizeof(pick_path_)) {
            memcpy(pick_path_, cur, cl);
            pick_path_[cl] = 0;
            pick_sel_ = 0;
            load_pick();
            loaded = pick_ok_;
        }
        if (!loaded) {
            start_path(pick_path_, sizeof(pick_path_));
        }
    } else if (slash && slash != cur && (size_t)(slash - cur) < sizeof(pick_path_)) {
        memcpy(pick_path_, cur, (size_t)(slash - cur));
        pick_path_[slash - cur] = 0;
    } else {
        start_path(pick_path_, sizeof(pick_path_));
    }
    pick_sel_ = 0;
    if (!loaded) {
        load_pick();
    }
    if (!pick_ok_ && strcmp(pick_path_, "/") != 0) {
        snprintf(pick_path_, sizeof(pick_path_), "/");
        load_pick();
    }
    pick_status();
}

void MenuCtl::begin_pick(const Task &t)
{
    pick_ = true;
    pick_task_ = &t;
    pick_set_ = -1;
    start_path(pick_path_, sizeof(pick_path_));
    pick_sel_ = 0;
    load_pick();
    if (!pick_ok_ && strcmp(pick_path_, "/") != 0) {                // the remembered folder is gone: the list of the media
        snprintf(pick_path_, sizeof(pick_path_), "/");
        load_pick();
    }
    pick_status();
}

// T198 (T180 D5): "Save as config..." asks for a name like New folder does; the list of "Load config..." is the pick screen with the configs as its rows.
void MenuCtl::begin_set_save()
{
    entry_ = true;
    entry_text_mode_ = true;
    entry_task_ = 0;
    entry_set_ = -1;
    ask_node_ = 0;
    prompt_ = false;
    confirm_node_ = 0;
    entry_rename_ = false;
    entry_mset_ = true;
    entry_load("", CONFIG_NAME_MAX);
    set_status("Type the name of the config; RETURN saves the media and the settings, <- cancels", false);
}

// ---- T228 R21: the pick list made at run time and the text prompt of an operation -------------------------------------------------------------
void MenuCtl::begin_pick_list(const char *title, const char *src, const char *op, int phase, int setting)
{
    pick_ = true;
    pick_dyn_ = true;
    pl_close_ = false;
    pick_modes_ = pick_sets_ = false;
    pick_task_ = 0;
    pick_set_ = -1;
    pick_n_ = 0;
    pick_path_[0] = 0;
    pl_mode_ = PL_OP;
    pl_node_ = 0;
    pl_from_search_ = false;
    sf_kept_ = false;
    pl_more_[0] = 0;
    snprintf(pl_title_, sizeof(pl_title_), "%s", title);
    snprintf(pl_src_, sizeof(pl_src_), "%s", src);
    snprintf(pl_op_, sizeof(pl_op_), "%s", op);
    pl_phase_ = phase;
    pl_set_ = setting;
    pl_last_ = c_->io->now_ms();
    picklist_free(&pl_);
    pick_sel_ = 0;
    if (setting >= 0 && rom_choice_is(c_->desc->settings[setting])) {
        rx_list(c_, setting, true);
    }
    pick_list_refresh();
    pick_sel_ = 0;
    if (setting >= 0) {                                              // the cursor starts on the value in force
        int f = picklist_find(pl_, c_->settings->text(setting));
        const char *v = c_->settings->text(setting);
        while (*v == ' ') {
            v++;
        }
        if (f < 0 && !v[0]) {
            f = picklist_find(pl_, "");
        }
        pick_sel_ = f >= 0 ? f : (v[0] && pick_manual()) ? pl_.n : 0;                 // a value that is in no row was typed: the cursor on "Enter manually" (a ROM role's choice that is gone: Auto)
    }
    for (int k = 0; k < pl_.n && pick_sel_ < pl_.n; k++) {
        PickRow pr;
        picklist_get(pl_, pick_sel_, &pr);
        if (!pr.note) {
            break;
        }
        pick_sel_ = pick_sel_ + 1 < pl_.n ? pick_sel_ + 1 : 0;
    }
    if (pl_.cut) {
        set_status("Not every row fits the memory: the last ones are not shown", true);
    } else {
        set_status("Choose; RETURN takes it, <- cancels", false);
    }
}

// T262 P2: a node with ui `pick = "@state"`: RETURN opens the state's rows as a list, the choice runs the node's operation with the value bound by B_TEXT (as `ask` does with the typed text).
void MenuCtl::begin_pick_node(const MenuNode &n, const char *label, const char *src)
{
    begin_pick_list(label, src, "", 0, -1);
    pl_mode_ = PL_NODE;
    pl_node_ = &n;
}

// T262 P1: a node of kind `list`: the state's rows, RETURN on one calls `op` with its index, the last row that starts with '+' calls `more`.
void MenuCtl::list_side(int i, int k, char *out, int n) const
{
    PickRow r;
    out[0] = 0;
    if (k >= 0 && list_view() && pl_row_at(i, &r) && k < r.nside) {
        snprintf(out, (size_t)n, "%s", r.side[k]);
    }
}

void MenuCtl::begin_list_view(const char *title, const char *src, const char *op, const char *more)
{
    begin_pick_list(title, src, op, 0, -1);
    pl_mode_ = PL_LIST;
    snprintf(pl_more_, sizeof(pl_more_), "%s", more ? more : "");
    if (!pl_.cut) {
        set_status("RETURN opens the row, <- goes back", false);
    }
}

// The rows come from the state's text each time: a scan that finishes fills the list while it is up. The cursor stays on the same value.
bool MenuCtl::pick_list_refresh()
{
    const char *t = pl_set_ >= 0 && rom_choice_is(c_->desc->settings[pl_set_]) ? rx_list(c_, pl_set_, false) : ops_state(c_, pl_src_);       // T311 D2: a ROM role's files are listed once, when the list opens
    if (picklist_same(pl_, t)) {
        return false;
    }
    char cur[sizeof(PickRow::value)] = "";
    PickRow pr;
    const int was = pick_sel_;
    bool had = was >= 0 && was < pl_.n;
    if (had) {
        picklist_get(pl_, was, &pr);
        had = !pr.note && !pr.more;
        if (had) {
            snprintf(cur, sizeof(cur), "%s", pr.value);
        }
    }
    picklist_parse(&pl_, t);
    if (pl_.cut) {
        set_status("Not every row fits the memory: the last ones are not shown", true);
    }
    int f = had && pl_mode_ != PL_LIST ? picklist_find(pl_, cur) : -1;
    if (pl_mode_ == PL_LIST && was >= 0 && pl_.n) {                   // a list's rows have no identity: the cursor stays on its row number (the "more" row that was taken is now the first new row)
        f = was < pl_.n ? was : pl_.n - 1;
    }
    if (f >= 0) {
        pick_sel_ = f;
    } else {
        pick_sel_ = 0;
        while (pick_sel_ + 1 < pl_.n) {
            picklist_get(pl_, pick_sel_, &pr);
            if (!pr.note) {
                break;
            }
            pick_sel_++;
        }
    }
    return true;
}

// The operation of a list row gets the arguments it declares: `index` (the row, 0 first) and `answer` (the row's value text); an argument it does not declare is not passed.
MenuCtl::Result MenuCtl::list_call(const char *op, int index, const char *answer)
{
    OpIn in[2];
    int nin = 0;
    const OpDef *d = ops_of(c_)->find_op(op);
    for (int i = 0; d && i < d->nargs && nin < 2; i++) {
        if (!strcmp(d->args[i].name, "index")) {
            in[nin++] = in_int("index", index);
        } else if (!strcmp(d->args[i].name, "answer")) {
            in[nin++] = in_str("answer", answer);
        }
    }
    OpResult r;
    int rc = m_call(c_, op, in, nin, &r);
    if (rc) {
        set_status(r.msg[0] ? r.msg : "failed", true);
        return R_REDRAW;
    }
    if (take_prompt()) {
        return R_REDRAW;
    }
    if (take_screen()) {                                            // T262 D5 finding 15: the operation of a list row went to a screen (browse_at, browse_sheet, goto_screen)
        return R_REDRAW;
    }
    set_status(r.msg[0] ? r.msg : "done", false);
    fm_.apply_pending();
    return R_REDRAW;
}

MenuCtl::Result MenuCtl::pick_list_take()
{
    PickRow pr;
    picklist_get(pl_, pick_sel_, &pr);
    char value[sizeof(pr.value)];
    snprintf(value, sizeof(value), "%s", pr.value);
    const int set = pl_set_;
    char op[sizeof(pl_op_)];
    snprintf(op, sizeof(op), "%s", pl_op_);
    const int phase = pl_phase_;
    if (pl_mode_ == PL_LIST) {                                       // the page stays: the library works on the row, the rows are read again
        const int idx = pick_sel_;
        Result res;
        if (pr.more) {
            char mo[sizeof(pl_more_)];
            snprintf(mo, sizeof(mo), "%s", pl_more_);
            res = mo[0] ? list_call(mo, idx, value) : R_NONE;
        } else {
            res = list_call(op, idx, value);
        }
        if (pick_ && pick_dyn_) {
            pick_list_refresh();
        }
        return res;
    }
    const MenuNode *node = pl_node_;
    pick_ = pick_dyn_ = false;
    picklist_free(&pl_);
    pl_mode_ = PL_OP;
    pl_node_ = 0;
    OpResult r;
    int rc;
    if (node) {                                                      // T262 P2: the node's operation with the chosen value as its text
        rc = m_run_bound(c_, node->op, node->bind, node->nbind, 0, &r, 0, value);
        if (rc) {
            set_status(r.msg[0] ? r.msg : "failed", true);
            return R_REDRAW;
        }
        if (take_prompt()) {
            return R_REDRAW;
        }
        if (take_screen()) {                                         // T262 D5 finding 15
            return R_REDRAW;
        }
        set_status(r.msg[0] ? r.msg : "done", false);
        fm_.apply_pending();
        return node->closes_menu ? R_CLOSE : R_REDRAW;
    }
    if (set >= 0) {                                                  // a setting: the same operation a REST client calls (a blank text clears it)
        const bool rom = rom_choice_is(c_->desc->settings[set]);
        const uint32_t gen = rx_generation();
        rc = settings_set(c_, c_->desc->settings[set].key, value[0] ? value : " ", &r);
        set_status(r.msg, rc != 0);
        return rom && !rc && gen != rx_generation() && closable() ? R_CLOSE : R_REDRAW;       // T311 D4: the machine was reset with the new ROM: the menu closes as after any reset
    }
    OpIn in[2] = { in_int("phase", phase), in_str("answer", value) };
    rc = m_call(c_, op, in, 2, &r);
    if (rc) {
        pl_close_ = false;
        set_status(r.msg[0] ? r.msg : "failed", true);
        return R_REDRAW;
    }
    if (take_prompt()) {
        return R_REDRAW;
    }
    if (take_screen()) {                                            // T262 D5 finding 15: the operation an ask_list answer calls
        pl_close_ = false;
        return R_REDRAW;
    }
    set_status(r.msg[0] ? r.msg : "done", false);
    if (pl_close_) {
        pl_close_ = false;
        return R_CLOSE;
    }
    return R_REDRAW;
}

void MenuCtl::begin_prompt(const char *op, int phase, const char *q, int maxlen, bool secret, bool any)
{
    prompt_any_ = any;
    entry_ = true;
    entry_text_mode_ = true;
    entry_task_ = 0;
    entry_set_ = -1;
    ask_node_ = 0;
    confirm_node_ = 0;
    prompt_ = true;
    prompt_secret_ = secret;
    prompt_phase_ = phase;
    snprintf(prompt_op_, sizeof(prompt_op_), "%s", op);
    snprintf(prompt_q_, sizeof(prompt_q_), "%s", q);
    entry_load("", maxlen > 0 ? maxlen : 40);
    set_status("Type the text; RETURN takes it, <- cancels", false);
}

MenuCtl::Result MenuCtl::prompt_done(const char *answer)
{
    char op[sizeof(prompt_op_)];
    snprintf(op, sizeof(op), "%s", prompt_op_);
    OpIn in[2] = { in_int("phase", prompt_phase_), in_str("answer", answer) };
    OpResult r;
    int rc = m_call(c_, op, in, 2, &r);
    if (rc) {
        set_status(r.msg[0] ? r.msg : "failed", true);
        return R_REDRAW;
    }
    if (take_prompt()) {
        return R_REDRAW;
    }
    set_status(r.msg[0] ? r.msg : "done", false);
    return R_REDRAW;
}

// An operation asked something (ops_ask_text / ops_ask_list): the prompt or the list is up now.
bool MenuCtl::take_prompt()
{
    if (!c_->want_prompt.kind) {
        return false;
    }
    const auto w = c_->want_prompt;
    c_->want_prompt.kind = 0;
    if (w.kind == 3) {
        begin_pick_list(w.prompt, w.src, w.op, w.phase, -1);
    } else {
        begin_prompt(w.op, w.phase, w.prompt, w.maxlen, w.kind == 2, w.any);
    }
    return true;
}

void MenuCtl::begin_set_load()
{
    const ConfigList *cl = 0;
    int n = configs_cached(c_, &cl);
    if (n < 0) {
        set_status("This core has no folder, so no configs", true);
        return;
    }
    if (n == 0) {
        set_status("No config saved yet - \"Save as config...\" makes one", true);
        return;
    }
    for (int i = 0; i < n; i++) {
        snprintf(sets_[i], sizeof(sets_[i]), "%s", cl->name[i]);
    }
    pick_ = true;
    pick_sets_ = true;
    pick_set_ = -1;
    pick_n_ = n;
    pick_sel_ = 0;
    pick_path_[0] = 0;
    set_status("Choose the config; RETURN loads it and resets the core, <- cancels", false);
}

// The file the selector took ("" clears): the setting's operation checks it; refused, the selector stays up and the status says why; kept, it closes.
// "Create folder here" of a folder setting's picker: the name is typed in the picker's place, the new folder is opened with the cursor on "[ use this folder ]".
bool MenuCtl::pick_can_create() const
{
    return strcmp(pick_path_, "/") != 0 && pick_ok_ && c_->fs->writable(pick_path_);
}

void MenuCtl::begin_pick_new()
{
    pick_new_ = true;
    entry_ = true;
    entry_text_mode_ = true;
    entry_task_ = 0;
    entry_set_ = -1;
    ask_node_ = 0;
    prompt_ = false;
    confirm_node_ = 0;
    confirm_task_ = 0;
    entry_rename_ = false;
    entry_mset_ = false;
    search_edit_ = false;
    entry_load("", NAME_LONG_MAX);
    set_status("Name of the new folder", false);
}

void MenuCtl::pick_new_done(char *name)
{
    pick_new_ = false;
    entry_ = false;
    FileMgr::trim_name(name);
    if (!name[0]) {
        pick_status();
        return;
    }
    const size_t l = strlen(pick_path_);
    if (l + 1 + strlen(name) >= sizeof(pick_path_)) {
        set_status("The path is too long", true);
        return;
    }
    char dir[sizeof(c_->media_dir)];                                // files.mkdir makes it in the media folder: that one is the picker's for this call only
    snprintf(dir, sizeof(dir), "%s", c_->media_dir);
    snprintf(c_->media_dir, sizeof(c_->media_dir), "%s", pick_path_);
    OpIn in = in_str("name", name);
    OpResult r;
    const int rc = m_call(c_, "files.mkdir", &in, 1, &r);
    snprintf(c_->media_dir, sizeof(c_->media_dir), "%s", dir);
    if (rc) {
        set_status(r.msg[0] ? r.msg : "The folder was not made", true);
        return;
    }
    snprintf(pick_path_ + l, sizeof(pick_path_) - l, "/%s", name);
    pick_sel_ = 0;
    load_pick();
    set_status(r.msg, false);
}

MenuCtl::Result MenuCtl::pick_take(const char *path)
{
    const Setting &s = c_->desc->settings[pick_set_];
    if (pick_folder_ && s.base > 0 && strlen(path) > (size_t)s.base) {      // T266 D4: the text keeps at most `base` characters; say so in words, not as the call's refusal
        char m[120];
        snprintf(m, sizeof(m), "This folder's path is longer than %d characters; choose a folder higher up", (int)s.base);
        set_status(m, true);
        return R_REDRAW;
    }
    OpIn in = in_str("path", path);
    OpResult r;
    int rc = pick_folder_ ? settings_set(c_, s.key, path[0] ? path : " ", &r) : m_call(c_, s.apply, &in, 1, &r);   // T266: a folder is kept as the text the REST setting call keeps
    if (rc) {
        set_status(r.msg[0] ? r.msg : "The file was not taken", true);
        return R_REDRAW;
    }
    pick_ = false;
    pick_release();
    if (pick_folder_ && !path[0]) {                                  // T266 D2: the call echoes the blank it keeps; say what the row says
        snprintf(r.msg, sizeof(r.msg), "%s: Not set", setting_label(pick_set_));
    }
    pick_set_ = -1;
    pick_folder_ = false;
    set_status(r.msg, false);
    return R_REDRAW;
}

bool MenuCtl::picture_row(const MenuEntry &e) const
{
    return e.kind == EK_SETTING && c_->desc->settings[e.index].apply && !strcmp(c_->desc->settings[e.index].apply, PICTURE_OP) &&
           !strcasecmp(c_->desc->settings[e.index].key, PICTURE_KEY);
}

// T187 D5 (GitHub #50): the Picture row opens the page of the modes (T259 D12: Default from Host, Default from EDID, the resolutions the screen names). Browsing applies nothing; RETURN on another row applies it through the setting's
// operation (the one REST and the web call) and starts the confirm of picture_service; RETURN on the mode in force, <- and ESC close it with no change.
void MenuCtl::pick_modes_refresh(bool keep_cursor)
{
    char keep[48] = "";
    int keep_mode = -1;
    if (keep_cursor && pick_sel_ < pm_.n) {
        snprintf(keep, sizeof(keep), "%s", pm_.row[pick_sel_].name);
        keep_mode = pm_.row[pick_sel_].mode;
    }
    picture_modes(c_, &pm_);
    if (keep[0]) {
        for (int i = 0; i < pm_.n; i++) {                            // the cursor keeps its mode by name; a mode that is gone: the one in force
            if (!strcmp(pm_.row[i].name, keep) && pm_.row[i].mode == keep_mode) {
                pick_sel_ = i;
                return;
            }
        }
        pick_sel_ = pm_.cur;
    }
    if (pick_sel_ >= pm_.n) {
        pick_sel_ = pm_.n - 1;
    }
}

void MenuCtl::begin_pick_modes()
{
    pick_ = true;
    pick_modes_ = true;
    pick_sets_ = false;
    pick_dyn_ = false;
    pick_set_ = -1;
    pick_task_ = 0;
    pick_path_[0] = 0;
    picture_modes(c_, &pm_);
    pick_n_ = pm_.n;
    pick_sel_ = pm_.cur < pm_.n ? pm_.cur : 0;
    char s[160];
    picmodes_info(&pm_, s, sizeof(s));
    set_status(s, false);
}

// T296: a page of a picker's list: the window moves by the rows it shows (page_rows_, from its first win_first_), the selection keeps its row; the screen takes the first.
void MenuCtl::pick_page_(int n, int dir)
{
    int f = win_first_;
    listwin_fix(pick_sel_, n, page_rows_ > 0 ? page_rows_ : 1, &f);   // the window holds the selection even when no draw followed the last key (END, then PAGE UP)
    if (listwin_page(&pick_sel_, &f, n, page_rows_ > 0 ? page_rows_ : 1, dir)) {
        want_first(f);
    }
}

bool MenuCtl::pick_key(int k, Result *out)
{
    if (pick_modes_) {
        int pk = k == KEY_UP ? PMK_UP : k == KEY_DOWN ? PMK_DOWN : k == KEY_HOME ? PMK_HOME : k == KEY_END ? PMK_END
               : k == KEY_RETURN || k == KEY_SPACE ? PMK_OK : k == KEY_LEFT || k == KEY_ESCAPE ? PMK_BACK : PMK_OTHER;
        switch (pk == PMK_OTHER ? PMA_NONE : picmodes_key(&pick_sel_, pm_.n, pm_.cur, pk)) {
        case PMA_REDRAW:
            *out = R_REDRAW;
            return true;
        case PMA_CLOSE:
            pick_ = pick_modes_ = false;
            set_status("", false);
            *out = R_REDRAW;
            return true;
        case PMA_APPLY: {
            int pi = picture_index(c_->desc);
            if (pi < 0) {
                pick_ = pick_modes_ = false;
                set_status("", false);
                *out = R_REDRAW;
                return true;
            }
            const Setting &s = c_->desc->settings[pi];
            OpResult r;
            int rc = settings_set(c_, s.key, s.values[pick_sel_], &r);
            pick_modes_refresh(true);
            if (rc) {
                set_status(r.msg[0] ? r.msg : "The mode was not taken", true);
            } else {
                char m[96], nm[64];
                snprintf(nm, sizeof(nm), "%s", pm_.row[pick_sel_].name);
                picmodes_kept_text(nm, m, sizeof(m));
                toast(m);                                            // T187 D4: the chip in the top bar
                set_status("", false);
            }
            *out = R_REDRAW;
            return true;
        }
        default:
            break;
        }
        switch (k) {
        case KEY_F1: case KEY_F2: case KEY_F3: case KEY_F4: case KEY_F5: case KEY_F6: case KEY_F7: case KEY_F8:
        case KEY_BREAK: case KEY_F10: case KEY_SCRLOCK: case KEY_MENU:
            pick_ = pick_modes_ = false;
            return false;
        default:
            *out = R_NONE;
            return true;
        }
    }
    if (pick_form_) {                                               // T262 P5: the search form (sf_*), raw input of the pick page
        const int cnt = sf_rows();
        auto cycle = [&]() {
            int idx[CONTRIB_SEARCH_MAX];
            const int n = search_sources(idx, CONTRIB_SEARCH_MAX);
            int pos = 0;                                                // 0 is This device, i + 1 the i-th source offered
            for (int i = 0; i < n; i++) {
                if (idx[i] == sf_src_) {
                    pos = i + 1;
                }
            }
            pos = (pos + 1) % (n + 1);
            const int was = sf_src_;
            sf_src_ = pos ? idx[pos - 1] : -1;
            if (sf_src_ != was) {
                sf_drop_kept();                                         // the kept results are the old source's: its Results row must not open them under the new one
            }
        };
        switch (k) {
        case KEY_UP: if (pick_sel_ > 0) pick_sel_--; *out = R_REDRAW; return true;
        case KEY_DOWN: if (pick_sel_ < cnt - 1) pick_sel_++; *out = R_REDRAW; return true;
        case KEY_HOME: pick_sel_ = 0; *out = R_REDRAW; return true;
        case KEY_END: pick_sel_ = cnt - 1; *out = R_REDRAW; return true;
        case KEY_RIGHT:
            if (pick_sel_ == 0) {
                cycle();
            }
            *out = R_REDRAW;
            return true;
        case KEY_RETURN:
        case KEY_SPACE:
            if (pick_sel_ == 0) {
                cycle();
                *out = R_REDRAW;
            } else if (pick_sel_ == cnt - 1) {
                *out = sf_run();
            } else if (sf_kept_ && pick_sel_ == cnt - 2) {              // T262 D4: the results the form kept
                pick_form_ = false;
                pick_dyn_ = true;
                sf_kept_ = false;
                pl_from_search_ = true;
                pick_sel_ = sf_res_sel_ < pl_.n ? sf_res_sel_ : pl_.n ? pl_.n - 1 : 0;
                pl_last_ = c_->io->now_ms();
                set_status("RETURN opens the row, <- goes back", false);
                *out = R_REDRAW;
            } else {                                                    // a text row: the one line editor, back to the form when it ends
                entry_ = true;
                entry_text_mode_ = true;
                entry_task_ = 0;
                entry_set_ = -1;
                ask_node_ = 0;
                prompt_ = false;
                confirm_node_ = 0;
                confirm_task_ = 0;
                entry_rename_ = false;
                entry_mset_ = false;
                search_edit_ = false;
                sf_edit_ = pick_sel_;
                entry_load(sf_value(pick_sel_), 38);
                set_status("Type the text; RETURN takes it, <- cancels", false);
                *out = R_REDRAW;
            }
            return true;
        case KEY_LEFT:
        case KEY_ESCAPE:
            pick_ = pick_form_ = false;
            sf_drop_kept();
            set_status("Cancelled", false);
            *out = R_REDRAW;
            return true;
        case KEY_F1: case KEY_F2: case KEY_F3: case KEY_F4: case KEY_F5: case KEY_F6: case KEY_F7: case KEY_F8:
        case KEY_BREAK: case KEY_F10: case KEY_SCRLOCK: case KEY_MENU:
            pick_ = pick_form_ = false;
            sf_drop_kept();
            return false;
        default:
            *out = R_NONE;
            return true;
        }
    }
    if (pick_dyn_) {
        const int cnt = pick_dyn_rows();
        switch (k) {
        case KEY_UP: if (pick_sel_ > 0) pick_sel_--; *out = R_REDRAW; return true;
        case KEY_DOWN: if (pick_sel_ < cnt - 1) pick_sel_++; *out = R_REDRAW; return true;
        case KEY_PAGEUP: case LISTWIN_KEY_UP: pick_page_(cnt, -1); *out = R_REDRAW; return true;
        case KEY_PAGEDOWN: case LISTWIN_KEY_DOWN: pick_page_(cnt, 1); *out = R_REDRAW; return true;
        case KEY_HOME: pick_sel_ = 0; *out = R_REDRAW; return true;
        case KEY_END: pick_sel_ = cnt - 1; *out = R_REDRAW; return true;
        case KEY_RETURN:
        case KEY_SPACE:
            if (pick_manual() && pick_sel_ == pl_.n) {               // "Enter manually": the text editor of the same setting (FW requestString)
                const int set = pl_set_;
                pick_ = pick_dyn_ = false;
                picklist_free(&pl_);
                begin_text_setting(set);
                *out = R_REDRAW;
                return true;
            }
            PickRow cr;
            if (!pl_row_at(pick_sel_, &cr) || cr.note || (cr.more && !pl_more_[0])) {
                *out = R_NONE;
                return true;
            }
            *out = pick_list_take();
            return true;
        case KEY_LEFT:
        case KEY_ESCAPE:
            if (pl_mode_ == PL_LIST && pl_from_search_) {                // T262 D4: the results of the form's source: back to the form, the results kept
                sf_back_to_form();
                *out = R_REDRAW;
                return true;
            }
            pick_ = pick_dyn_ = false;
            picklist_free(&pl_);
            pl_close_ = false;
            set_status("Cancelled", false);
            *out = R_REDRAW;
            return true;
        case KEY_F1: case KEY_F2: case KEY_F3: case KEY_F4: case KEY_F5: case KEY_F6: case KEY_F7: case KEY_F8:
        case KEY_BREAK: case KEY_F10: case KEY_SCRLOCK: case KEY_MENU:
            pick_ = pick_dyn_ = false;
            picklist_free(&pl_);
            pl_close_ = false;
            return false;
        default:
            *out = R_NONE;
            return true;
        }
    }
    if (pick_sets_) {
        switch (k) {
        case KEY_UP: if (pick_sel_ > 0) pick_sel_--; *out = R_REDRAW; return true;
        case KEY_DOWN: if (pick_sel_ < pick_n_ - 1) pick_sel_++; *out = R_REDRAW; return true;
        case KEY_PAGEUP: case LISTWIN_KEY_UP: pick_page_(pick_n_, -1); *out = R_REDRAW; return true;
        case KEY_PAGEDOWN: case LISTWIN_KEY_DOWN: pick_page_(pick_n_, 1); *out = R_REDRAW; return true;
        case KEY_HOME: pick_sel_ = 0; *out = R_REDRAW; return true;
        case KEY_END: pick_sel_ = pick_n_ - 1; *out = R_REDRAW; return true;
        case KEY_RETURN:
        case KEY_SPACE: {
            pick_ = pick_sets_ = false;
            if (c_->desc->mount_slots && c_->desc->mount_slots->steps) {      // T312 S3a, D6: a slot that loads in steps: the config loads as the menu's job (tick, config.load_job), which closes the menu once it is in
                *out = start_load(JOB_CONFIG, 0, "Load config", CONFIG_JOB_OP, sets_[pick_sel_], 0);
                return true;
            }
            OpIn in[1] = { in_str("name", sets_[pick_sel_]) };
            OpResult r;
            int rc = m_call(c_, menu_fixed(EK_LOAD_SET, 0)->op, in, 1, &r);
            set_status(r.msg[0] ? r.msg : (rc ? "failed" : "done"), rc != 0);
            *out = rc ? R_REDRAW : R_CLOSE;                        // the core was reset: it runs
            return true;
        }
        case KEY_LEFT:
        case KEY_ESCAPE:
            pick_ = pick_sets_ = false;
            set_status("Cancelled", false);
            *out = R_REDRAW;
            return true;
        case KEY_F1: case KEY_F2: case KEY_F3: case KEY_F4: case KEY_F5: case KEY_F6: case KEY_F7: case KEY_F8:
        case KEY_BREAK: case KEY_F10: case KEY_SCRLOCK: case KEY_MENU:
            pick_ = pick_sets_ = false;
            return false;
        default:
            *out = R_NONE;
            return true;
        }
    }
    int n = pick_head() + pick_n_;
    switch (k) {
    case KEY_UP: if (pick_sel_ > 0) pick_sel_--; *out = R_REDRAW; return true;
    case KEY_DOWN: if (pick_sel_ < n - 1) pick_sel_++; *out = R_REDRAW; return true;
    case KEY_PAGEUP: case LISTWIN_KEY_UP: pick_page_(n, -1); *out = R_REDRAW; return true;
    case KEY_PAGEDOWN: case LISTWIN_KEY_DOWN: pick_page_(n, 1); *out = R_REDRAW; return true;
    case KEY_HOME: pick_sel_ = 0; *out = R_REDRAW; return true;
    case KEY_END: pick_sel_ = n - 1; *out = R_REDRAW; return true;
    case KEY_LEFT: {
        char *slash = strrchr(pick_path_, '/');
        char left[sizeof(FsEntry::name)];                        // T403 D5: the cursor goes to the folder that is left, as in the Library
        snprintf(left, sizeof(left), "%s", slash ? slash + 1 : "");
        if (!slash || slash == pick_path_) {
            strcpy(pick_path_, "/");
        } else {
            *slash = 0;
        }
        pick_sel_ = 0;
        load_pick();
        for (int i = 0; i < pick_n_; i++) {
            if (!strcmp(pick_list_[i].name, left)) {
                pick_sel_ = pick_head() + i;
                break;
            }
        }
        *out = R_REDRAW;
        return true;
    }
    case KEY_RETURN:
    case KEY_SPACE:
    case KEY_RIGHT: {
        if (pick_folder_ && pick_set_ >= 0 && pick_sel_ < pick_head()) {      // T266 D1, D2: "[ use this folder ]" takes the folder shown, "No folder" clears the setting; "Create folder here" asks for a name
            if (k == KEY_RIGHT) {
                *out = R_NONE;
                return true;
            }
            if (pick_sel_ == 1) {
                *out = pick_take("");
                return true;
            }
            if (strcmp(pick_path_, "/") == 0) {
                set_status("Open a medium first; the list of the media is not a folder", true);
                *out = R_REDRAW;
                return true;
            }
            if (pick_sel_ == 2) {
                if (!pick_can_create()) {
                    set_status(pick_ok_ ? "That folder is read only" : "This folder cannot be read; <- goes up", true);
                } else {
                    begin_pick_new();
                }
                *out = R_REDRAW;
                return true;
            }
            if (!pick_ok_) {
                set_status("This folder cannot be read; <- goes up", true);
                *out = R_REDRAW;
                return true;
            }
            *out = pick_take(pick_path_);
            return true;
        }
        if (pick_sel_ == 0 && pick_set_ >= 0) {                      // "No file": the selection is cleared
            if (k == KEY_RIGHT) {
                *out = R_NONE;
                return true;
            }
            *out = pick_take("");
            return true;
        }
        if (pick_sel_ == 0) {
            if (k == KEY_RIGHT) {
                *out = R_NONE;
                return true;
            }
            if (strcmp(pick_path_, "/") == 0) {
                set_status("Open a medium first; the list of the media is not a folder", true);
                *out = R_REDRAW;
                return true;
            }
            if (!c_->fs->writable(pick_path_)) {                    // T228 R21: nothing is written, copied or created into a place that is read only
                set_status("That folder is read only", true);
                *out = R_REDRAW;
                return true;
            }
            snprintf(c_->media_dir, sizeof(c_->media_dir), "%s", pick_path_);
            pick_ = false;
            pick_release();
            if (!pick_task_->ask) {                                 // a job that asks for no name (copy, move): the folder is all it needs
                *out = start_job(*pick_task_, "");
                return true;
            }
            begin_text(*pick_task_);
            *out = R_REDRAW;
            return true;
        }
        const int row = pick_sel_ - pick_head();
        const char *name = pick_list_[row].name;
        if (!strcmp(name, "..")) {
            return pick_key(KEY_LEFT, out);
        }
        int l = (int)strlen(pick_path_);
        if (l + 1 + (int)strlen(name) >= (int)sizeof(pick_path_)) {
            set_status("The path is too long", true);
            *out = R_REDRAW;
            return true;
        }
        if (pick_set_ >= 0 && !pick_list_[row].dir) {      // a file: the setting's operation checks it and keeps it
            if (k == KEY_RIGHT) {
                *out = R_NONE;
                return true;
            }
            char full[200];
            snprintf(full, sizeof(full), "%s%s%s", pick_path_, l > 1 ? "/" : "", name);
            *out = pick_take(full);
            return true;
        }
        snprintf(pick_path_ + l, sizeof(pick_path_) - l, "%s%s", l > 1 ? "/" : "", name);
        pick_sel_ = 0;
        load_pick();
        pick_status();
        *out = R_REDRAW;
        return true;
    }
    case KEY_ESCAPE:
        pick_ = false;
        pick_release();
        set_status("Cancelled", false);
        *out = R_REDRAW;
        return true;
    case KEY_F1: case KEY_F2: case KEY_F3: case KEY_F4: case KEY_F5: case KEY_F6: case KEY_F7: case KEY_F8:
    case KEY_BREAK: case KEY_F10: case KEY_SCRLOCK: case KEY_MENU:
        pick_ = false;
        pick_release();
        return false;
    default:
        *out = R_NONE;
        return true;
    }
}

// ---- the job: a new file written in steps, with a progress display ---------------------------------------------------------------------------
MenuCtl::Result MenuCtl::start_job(const Task &t, const char *name, bool bare)
{
    const char *dir = c_->media_dir;
    int dl = (int)strlen(dir);
    if (bare) {                                                      // the operation places the name itself (ctx_target_path)
        snprintf(job_name_, sizeof(job_name_), "%s", name ? name : "");
    } else {
        snprintf(job_name_, sizeof(job_name_), "%s%s%s", dir, dl && dir[dl - 1] != '/' ? "/" : "", name ? name : "");
    }
    busy_ = true;
    job_started_ = false;
    job_task_ = &t;
    job_files_ = false;
    job_kind_ = JOB_TASK;                                            // start_load sets its own kind after this
    job_cancel_seen_ = false;
    job_cancel_calls_ = 0;
    job_fetch_ = false;
    mx_job_end();                                                // T312 (self-review S4): a new job; nothing of an earlier file action's job is noted as half in
    c_->job_pct = 0;
    c_->job_path[0] = 0;
    c_->job_note[0] = 0;
    c_->job_cancel = false;
    job_bare_ = bare;
    job_node_ = &t == &node_task_;                                   // T262 P4: a node's job says what the node says, and a percentage only once the operation reports one
    job_seen_pct_ = false;
    job_screen_ = job_node_ && cur().layout && cur().layout[0] && !is_browser() && !pick_ && !wizard() && cur().count > 0 && sel_[area_][tab_] < cur().count;
    job_entry_ = job_screen_ ? cur().first + sel_[area_][tab_] : -1;
    char sj[80];
    if (job_node_) {
        char bz[64];
        job_busy(bz, sizeof(bz));
        snprintf(sj, sizeof(sj), "%s ... <- cancels", bz);
    } else if (bare) {
        snprintf(sj, sizeof(sj), "%s ... <- cancels", t.label);
    }
    set_status(bare || job_node_ ? sj : t.op && !strcmp(t.op, "sectors.mount_folder") ? "Mounting the folder ... <- cancels" : "Building the image ... <- cancels", false);   // a folder mount builds no image (T128, discussion #36)
    return R_REDRAW;
}

void MenuCtl::show_files_job()
{
    static Task t;
    t.label = libfiles_job();
    t.op = "files.step";
    start_job(t, "", true);
    job_files_ = true;
}

// T312 S1-S4, D5: a load as the menu's job: a file action with `job` (a: the action, file: its file) or a config (a null, op CONFIG_JOB_OP, file: the config's name). The
// row says "Loading <file>" with the percentage and the bar (job_text), the status line "<- cancels"; tick calls the operation again while it answers `more`, then load_end
// closes the menu as the action would (closes_menu; a config always, it reset the core; not while a core that needs a program waits), or says "Cancelled: <label>".
MenuCtl::Result MenuCtl::start_load(int kind, const FileAction *a, const char *label, const char *op, const char *file, int32_t ask)
{
    if (snprintf(job_label_, sizeof(job_label_), "%s", label ? label : "") >= (int)sizeof(job_label_)) {
        memcpy(job_label_ + sizeof(job_label_) - 4, "...", 4);       // a label longer than the copy (the record sets no limit) is cut where it shows (self-review)
    }
    job_load_ = Task();
    job_load_.label = job_label_;
    job_load_.op = op;
    job_load_.job = true;
    job_act_ = FileAction();
    if (a) {
        job_act_ = *a;
        job_act_.label = job_label_;
        job_load_.bind = a->bind;
        job_load_.nbind = a->nbind;
        job_load_.closes_menu = menu_action_closes(c_, *a);
    } else {
        job_load_.closes_menu = true;
    }
    start_job(job_load_, file, true);                               // bare: job_name_ is the file (or the config's name) as given
    job_kind_ = kind;
    job_ask_ = ask;
    job_token_ = kind == JOB_CONFIG ? mx_config_token(c_) : 0;    // third review 3: config.load_job takes only this job's calls
    if (kind == JOB_ACTION) {                                        // final review A3: noted from here, before the first call: config.save, config.load and the Persist apply wait
        mx_job_begin(op, job_load_.bind, job_load_.nbind, job_name_, ask);    // for its end (a call queued right behind the first one would see the slot half in)
    }
    set_status("<- cancels", false);                                 // D5: the cancel key stands in the status line, not in the row
    return R_REDRAW;
}

// T262 P4: what a node's job is called while it runs: the node's `busy` text (a spec, resolved now), else the node's label.
void MenuCtl::job_busy(char *out, int n) const
{
    out[0] = 0;
    if (node_busy_[0]) {
        spec_text(node_busy_, out, n);
    }
    if (!out[0]) {
        snprintf(out, n, "%s", job_task_ && job_task_->label ? job_task_->label : "");
    }
}

void MenuCtl::job_text(char *left, int ln, char *right, int rn, char *sub, int sn) const
{
    if (job_kind_ != JOB_TASK) {                                     // T312 D5: "Loading <file>" (the path the operation reports, else the job's file or config), the percentage, the bar
        snprintf(left, ln, "Loading %s", base_name_of(c_->job_path[0] ? c_->job_path : job_name_));
        snprintf(right, rn, "%d%s", c_->job_pct, "%");              // the firmware's printf has no %%
        if (sub && sn) {
            char bar[24];
            int fill = c_->job_pct * 20 / 100;
            for (int i = 0; i < 20; i++) {
                bar[i] = i < fill ? '#' : '-';
            }
            bar[20] = 0;
            snprintf(sub, sn, "[%s]", bar);
        }
        return;
    }
    const bool pct = !job_node_ || job_seen_pct_ || c_->job_pct > 0;         // a node's job shows a percentage once the operation reports one; a file written by a task always does
    if (job_files_) {
        snprintf(left, ln, "%s %s", job_task_->label, c_->job_path);
    } else if (c_->job_path[0]) {
        snprintf(left, ln, "Writing %s", c_->job_path);
    } else if (c_->job_note[0]) {                                    // T143 D10: the operation says what it is doing (a ROM set read into the machine)
        snprintf(left, ln, "%s", c_->job_note);
    } else if (job_node_) {
        job_busy(left, ln);
    } else {
        snprintf(left, ln, "%s", job_bare_ && job_task_ ? job_task_->label : job_task_ && job_task_->op && !strcmp(job_task_->op, "sectors.mount_folder") ? "Mounting the folder" : "Building the image");
    }
    if (pct) {
        snprintf(right, rn, "%d%s", c_->job_pct, "%");              // the firmware's printf has no %%
    }
    if (sub && sn && !pct) {
        snprintf(sub, sn, "<- cancels");
    } else if (sub && sn) {
        char bar[24];
        int fill = c_->job_pct * 20 / 100;
        for (int i = 0; i < 20; i++) {
            bar[i] = i < fill ? '#' : '-';
        }
        bar[20] = 0;
        snprintf(sub, sn, "[%s] <- cancels", bar);
    }
}

bool MenuCtl::tick()
{
    if (!busy_ || remote_q_) {
        return false;
    }
    if (job_kind_ == JOB_ACTION && mx_job_dropped()) {          // T312 (self-review S4): the menu closed with the load half in and the base cancelled it (mediamounts.cc
        busy_ = false;                                               // action_drop_due): the job ends here, without a call
        c_->job_cancel = false;
        mx_job_end();
        job_pend_close(true);
        char cm[96];
        snprintf(cm, sizeof(cm), "Cancelled: %s (the menu closed)", job_task_->label);
        set_status(cm, false);
        return true;
    }
    if (!job_started_ && c_->job_cancel && !job_files_) {                          // cancelled before the first chunk: nothing exists yet
        busy_ = false;
        sf_after_ = -1;
        c_->job_cancel = false;
        if (job_kind_ == JOB_ACTION) {
            mx_job_end();                                        // final review A3: noted since start_load
            job_pend_close(true);                                    // self-review: the job's end closes run_action's pend_begin here too
        }
        if (job_bare_ && job_task_->label && job_task_->label[0]) {                       // the operation names its own target: say the task, not a file
            char cm[64];
            snprintf(cm, sizeof(cm), "Cancelled: %s", job_task_->label);
            set_status(cm, false);
        } else {
            set_status("Cancelled: nothing was written.", false);
        }
        return true;
    }
    const Task &t = *job_task_;
    OpResult r;
    r.queue_full = false;                                            // only Executor::call sets it: a call that does not reach the executor (no executor, a binding refused) is no full queue
    const bool cancel_asked = c_->job_cancel;                        // the operation clears it when it drops the job
    job_cancel_seen_ = job_cancel_seen_ || cancel_asked;             // T312 (self-review S2): a load that takes the cancel a call late still ends as cancelled
    const bool was_started = job_started_;
    c_->job_step = job_kind_ != JOB_CONFIG;                          // T312 (second review 5): config.load_job sets the flag for its own slots; raised here, an operation queued ahead of it would run stepped
    job_started_ = true;
    int rc;
    if (job_kind_ == JOB_ACTION) {                                   // T312 S1: the file action's own call, with its file and asked value
        if (!was_started) {
            c_->fs->file_loading(true);                              // final review A8: the flag of a file still being fetched is this first call's (taken below)
        }
        rc = m_run_bound(c_, t.op, t.bind, t.nbind, job_name_, &r, job_ask_);
    } else if (job_kind_ == JOB_CONFIG) {                            // T312 S3a: config.load_job with the name picked; `next` from the second call on; the job's token
        OpIn in[3] = { in_str("name", job_name_), in_int("next", was_started ? 1 : 0), in_int("token", job_token_) };
        rc = m_call(c_, t.op, in, 3, &r);
    } else {
        rc = m_run_bound(c_, t.op, t.bind, t.nbind, 0, &r, 0, job_name_);
    }
    c_->job_step = false;
    if (rc == OPE_BUSY && r.queue_full) {                            // T312 (review 2a, second review 3, third review 2): the executor's queue was full and the handler did not run (exec.cc
        job_started_ = was_started;                                  // Executor::call): the same call again at the next pass, for every kind of job; what the job holds (a partial load, a file,
        return false;                                                // a config that waits) stays as it is. A handler's own OPE_BUSY is a refusal: the job ends below, red, with its reason
    }
    if (job_kind_ == JOB_ACTION && !was_started) {
        job_fetch_ = c_->fs->file_loading(true);                     // final review A8: the first call opened the file; an open on another task later does not make the action pending
    }
    if (c_->job_pct > 0) {
        job_seen_pct_ = true;
    }
    if (rc) {
        busy_ = false;
        sf_after_ = -1;
        c_->job_cancel = false;
        set_status(r.msg[0] ? r.msg : "failed", true);
        if (job_kind_ == JOB_ACTION) {
            mx_job_end();
            job_pend_close(job_cancel_seen_);                        // T312: the action's pend_end comes when its job ends (an /Online file still fetching runs it again); not after <- (final review A7)
        }
        if (job_kind_ == JOB_CONFIG) {
            mx_config_abandon(c_);                                 // T312 (review 2a): a failed call leaves no load waiting (config.load_job ends it first); were one to, its cancel path drops it
        }
        if (job_kind_ == JOB_TASK && is_browser()) {                // a load wrote nothing: the folder stays as it is
            fm_.load_dir();
            fm_.up_while_gone();
        }
        return true;
    }
    if (r.more && job_kind_ != JOB_TASK) {
        if (job_kind_ == JOB_ACTION && !was_started) {               // T312 (self-review S4): the load is half in from here; should the menu close, the base cancels it
            mx_job_loading();
        }
        if (job_kind_ == JOB_ACTION && job_cancel_seen_ && ++job_cancel_calls_ >= STEP_STALL_MAX) {
            busy_ = false;                                           // final review A2: an operation that answers `more` to STEP_STALL_MAX calls since <- ignores the cancel; KS_BUSY takes every
            c_->job_cancel = false;                                  // key, so without this end nobody could leave the menu. The base knows no slot and ejects nothing: what the operation
            mx_job_end();                                        // holds stays with it (a config's load has its own bound, StepWatch)
            job_pend_close(true);
            char cm[OP_MSG_MAX];
            snprintf(cm, sizeof(cm), "Cancelled: %s (no answer to the cancel)", t.label);
            set_status(cm, false);
            return true;
        }
        set_status(job_cancel_seen_ ? "Cancelling ..." : "<- cancels", false);   // T312 D5: the row carries the file and the percentage; after <- the status keeps saying so
        return true;
    }
    if (r.more) {
        char s[240];
        if (job_files_) {
            snprintf(s, sizeof(s), "%s", c_->job_cancel ? "Cancelling ..." : "<- cancels");
        } else if (c_->job_path[0]) {
            snprintf(s, sizeof(s), "Writing %s: %d%s  (<- cancels)", c_->job_path, c_->job_pct, "%");
        } else if (c_->job_note[0]) {
            snprintf(s, sizeof(s), "%s: %d%s  (<- cancels)", c_->job_note, c_->job_pct, "%");
        } else if (job_node_ && !job_seen_pct_) {                                        // T262 P4: no percentage before the operation reports one
            char bz[64];
            job_busy(bz, sizeof(bz));
            snprintf(s, sizeof(s), "%s ...  (<- cancels)", bz);
        } else {
            snprintf(s, sizeof(s), "%s: %d%s  (<- cancels)", t.label, c_->job_pct, "%");     // a job that names no file (base 3.3: a task with job = true)
        }
        set_status(s, false);
        return true;
    }
    busy_ = false;
    const bool dropped = c_->job_cancel;
    c_->job_cancel = false;
    if (job_kind_ == JOB_CONFIG) {                                   // T312 (review 5): config.load_job says how it ended; a cancel it carried over from an earlier call shows only there
        return load_end(r, r.ndata > 0 && r.data[0] == CONFIG_JOB_CANCELLED);
    }
    if (job_kind_ != JOB_TASK) {
        mx_job_end();
        return load_end(r, job_cancel_seen_ || dropped);             // self-review S2: <- in any call of the job, not only this one
    }
    if (!job_files_) c_->lib.nmarked = c_->lib.marked_cut = 0;                                            // a job used the marks up
    if (is_browser()) {
        fm_.load_dir();
        fm_.up_while_gone();
    }
    char s[OP_MSG_MAX];
    if (r.msg[0]) {
        snprintf(s, sizeof(s), "%s", r.msg);
    } else {
        snprintf(s, sizeof(s), "%s: done", t.label);
    }
    set_status(s, false);
    if (sf_after_ >= 0) {                                                                // T262 P5: the search of a library source has ended: its rows open as a list
        const int src = sf_after_;
        sf_after_ = -1;
        if (!dropped) {
            sf_open_results(src);
        }
    }
    if (t.closes_menu && !job_node_ && !cancel_asked && !dropped) {                       // T143 D10: a job whose task closes the menu (a game loaded from a folder) closes it once it has run, as a key's R_CLOSE does
        leave();
        (app_mode_ ? close_req_ : pump_close_) = true;
    }
    return true;
}

// T312 S1, S3a, S4: a load's job has ended (the operation answered done). After a cancel the slot is empty, the menu stays open and the status says "Cancelled: <label>",
// with the operation's reason after it when it gives one: a file action's message after a full stop, a config's short reason in brackets ("Cancelled: Load config (no
// progress)", second review 6: config.load_job answers the reason only, the details are on the console); else as the action without `job` ends (run_action_inner): the
// folder of the file, the status "<label>: <file>" (a config: its message), a prompt the operation asked for, the menu closed - not while a core that needs a program
// waits for one (closable: the pump's close does not ask).
bool MenuCtl::load_end(const OpResult &r, bool cancelled)
{
    const Task &t = *job_task_;
    char s[OP_MSG_MAX];
    if (cancelled) {
        if (job_kind_ == JOB_ACTION) {
            job_pend_close(true);
        }
        int w = snprintf(s, sizeof(s), "Cancelled: %s", t.label);
        if (r.msg[0] && w > 0 && w < (int)sizeof(s)) {
            snprintf(s + w, sizeof(s) - w, job_kind_ == JOB_CONFIG ? " (%s)" : ". %s", r.msg);
        }
        set_status(s, false);
        return true;
    }
    if (job_kind_ == JOB_ACTION) {
        job_pend_close(false);
        if (pend_on_) {
            return true;                                             // an /Online file still fetching: pend_tick runs the action again
        }
        if (take_prompt()) {                                         // the operation asks which one (a zip of several): the menu stays up until the choice loads
            pl_close_ = t.closes_menu;
            return true;
        }
        note_last_dir(job_name_);
        char lb[120];
        media_action_label(c_, t.label, lb, sizeof(lb));
        snprintf(s, sizeof(s), "%s: %s", lb, base_name_of(job_name_));
        set_status(s, false);
    } else {
        set_status(r.msg[0] ? r.msg : "done", false);
    }
    if (t.closes_menu && closable()) {
        leave();
        (app_mode_ ? close_req_ : pump_close_) = true;
    }
    return true;
}

// T312: every end of a file action's job closes what run_action's pend_begin opened (run_action skips its own pend_end while the job runs): after a load that ran to its
// end or failed, the action is pending (pend_tick runs it again, as without job) when its first call found the file still being fetched (job_fetch_, final review A8:
// the flag of that call only; an /Online open on another task during the job does not count). The flag that stands now is taken all the same, as pend_end takes it. After
// a cancel (self-review nit: the early cancel, <-, the menu closed, no answer to the cancel; final review A7: also a failed call after <-) the action the person
// cancelled does not run again.
void MenuCtl::job_pend_close(bool cancelled)
{
    c_->fs->file_loading(true);
    pend_arm(job_act_, job_name_, job_ask_, job_fetch_ && !cancelled);
}

bool MenuCtl::text_key(int k, Result *out)
{
    if (learn_ >= 0) {                                                // T207: every key is the answer, read from the physical keys (learn_poll); only ESC cancels
        if (k == KEY_ESCAPE) {
            learn_ = -1;
            entry_ = false;
            set_status("Cancelled", false);
            *out = R_REDRAW;
        } else {
            *out = R_NONE;
        }
        return true;
    }
    if (remote_q_) {                                                  // T192.1 MVP: a confirmation a remote request asked; the screen answers it like any other
        switch (k) {
        case KEY_RETURN:
            remote_q_ = false;
            remote_ans_ = 1;
            entry_ = false;
            *out = R_REDRAW;
            return true;
        case 'a': case 'A':
            *out = R_NONE;
            if (remote_all_) {
                remote_q_ = false;
                remote_ans_ = 2;
                entry_ = false;
                *out = R_REDRAW;
            }
            return true;
        case KEY_ESCAPE:
            remote_q_ = false;
            remote_ans_ = 0;
            entry_ = false;
            set_status("Cancelled", false);
            *out = R_REDRAW;
            return true;
        case KEY_F1: case KEY_F2: case KEY_F3: case KEY_F4: case KEY_F5: case KEY_F6: case KEY_F7: case KEY_F8:
        case KEY_BREAK: case KEY_F10: case KEY_SCRLOCK: case KEY_MENU:
            remote_q_ = false;
            remote_ans_ = 0;
            entry_ = false;
            set_status("Cancelled", false);                           // the same word as <- : the person sees the pending request was answered no
            return false;
        default:
            *out = R_NONE;
            return true;
        }
    }
    if (k == KEY_RETURN && entry_hook && !entry_secret() && !confirm_node_ && !confirm_task_ && !flow_q_ && entry_text_mode_ && entry_le_.buf[0]) {
        entry_hook(entry_le_.buf);                                    // T192.1 D19d: the text the person committed goes into the session's entry history
    }
    if (flow_q_) {
        const MenuFlow *f = flow_q_;
        switch (k) {
        case KEY_RETURN:
        case KEY_ESCAPE: {
            flow_q_ = 0;
            entry_ = false;
            OpIn in[1] = { in_int("value", k == KEY_RETURN ? 1 : 0) };
            OpResult r;
            int rc = m_call(c_, f->answer, in, 1, &r);
            set_status(r.msg, rc != 0);
            *out = R_REDRAW;
            return true;
        }
        case KEY_F1: case KEY_F2: case KEY_F3: case KEY_F4: case KEY_F5: case KEY_F6: case KEY_F7: case KEY_F8:
        case KEY_BREAK: case KEY_F10: case KEY_SCRLOCK: case KEY_MENU: {
            flow_q_ = 0;                                          // unanswered: asked again at the next open
            entry_ = false;
            OpResult r;
            m_call(c_, f->leave, 0, 0, &r);
            return false;
        }
        default:
            *out = R_NONE;
            return true;
        }
    }
    if (confirm_task_) {
        const Task *t = confirm_task_;
        switch (k) {
        case KEY_RETURN:
            confirm_task_ = 0;
            entry_ = false;
            *out = start_job(*t, "");
            return true;
        case KEY_ESCAPE:
            confirm_task_ = 0;
            entry_ = false;
            set_status("Cancelled", false);
            *out = R_REDRAW;
            return true;
        case KEY_F1: case KEY_F2: case KEY_F3: case KEY_F4: case KEY_F5: case KEY_F6: case KEY_F7: case KEY_F8:
        case KEY_BREAK: case KEY_F10: case KEY_SCRLOCK: case KEY_MENU:
            confirm_task_ = 0;
            entry_ = false;
            return false;
        default:
            *out = R_NONE;
            return true;
        }
    }
    if (confirm_node_) {
        const MenuNode *n = confirm_node_;
        switch (k) {
        case KEY_RETURN: {
            confirm_node_ = 0;
            entry_ = false;
            if (confirm_wait_) {                                     // T305 (third review): an operation that waits: the line now, the operation at the next quiet pass (pump)
                wait_node_ = *n;
                wait_on_ = true;
                set_status(confirm_wait_, false);
                confirm_wait_ = 0;
                *out = R_REDRAW;
                return true;
            }
            OpResult r;
            int rc = m_run_bound(c_, n->op, n->bind, n->nbind, 0, &r);
            if (rc) {
                set_status(r.msg[0] ? r.msg : "failed", true);
                *out = R_REDRAW;
            } else {
                set_status(r.msg[0] ? r.msg : "done", false);
                *out = n->closes_menu ? R_CLOSE : R_REDRAW;
            }
            return true;
        }
        case KEY_ESCAPE:
            confirm_node_ = 0;
            entry_ = false;
            set_status("Cancelled", false);
            *out = R_REDRAW;
            return true;
        case KEY_F1: case KEY_F2: case KEY_F3: case KEY_F4: case KEY_F5: case KEY_F6: case KEY_F7: case KEY_F8:
        case KEY_BREAK: case KEY_F10: case KEY_SCRLOCK: case KEY_MENU:
            confirm_node_ = 0;
            entry_ = false;
            return false;
        default:
            *out = R_NONE;
            return true;
        }
    }
    if (entry_rename_ && k == KEY_RETURN) {
        entry_rename_ = false;
        entry_ = false;
        char text[LE_MAX + 1];
        snprintf(text, sizeof(text), "%s", entry_le_.buf);
        int l = (int)strlen(text);
        while (l > 0 && text[l - 1] == ' ') {
            text[--l] = 0;
        }
        fm_.do_rename(rename_path_, text);                           // a new file name, or (no path) a new folder; the Library lists the folder again
        *out = R_REDRAW;
        return true;
    }
    if (entry_rename_ && k == KEY_ESCAPE) {
        entry_rename_ = false;
    }
    if (pick_new_ && k == KEY_RETURN) {
        char text[LE_MAX + 1];
        snprintf(text, sizeof(text), "%s", entry_le_.buf);
        pick_new_done(text);
        *out = R_REDRAW;
        return true;
    }
    if (pick_new_ && k == KEY_ESCAPE) {                              // back to the picker, where it was
        pick_new_ = false;
        entry_ = false;
        pick_status();
        *out = R_REDRAW;
        return true;
    }
    if (entry_mset_ && k == KEY_RETURN) {
        entry_mset_ = false;
        entry_ = false;
        char text[LE_MAX + 1];
        snprintf(text, sizeof(text), "%s", entry_le_.buf);
        int l = (int)strlen(text);
        while (l > 0 && text[l - 1] == ' ') {
            text[--l] = 0;
        }
        OpIn in[1] = { in_str("name", text) };
        OpResult r;
        int rc = m_call(c_, menu_fixed(EK_SAVE_SET, 0)->op, in, 1, &r);
        set_status(r.msg, rc != 0);
        *out = R_REDRAW;
        return true;
    }
    if (entry_mset_ && k == KEY_ESCAPE) {
        entry_mset_ = false;
    }
    if (sf_edit_ >= 0 && k == KEY_RETURN) {                           // T262 P5: a text of the search form is taken; the form is up again
        char *dst = sf_edit_ == 1 ? sf_query_ : sf_field_[sf_edit_ - 2];
        snprintf(dst, sizeof(sf_query_), "%s", entry_le_.buf);
        int l = (int)strlen(dst);
        while (l > 0 && dst[l - 1] == ' ') {
            dst[--l] = 0;
        }
        sf_edit_ = -1;
        entry_ = false;
        set_status("RETURN changes the row, \"Search\" runs it, <- cancels", false);
        *out = R_REDRAW;
        return true;
    }
    if (sf_edit_ >= 0 && k == KEY_ESCAPE) {
        sf_edit_ = -1;
    }
    if (search_edit_ && k == KEY_RETURN) {
        search_edit_ = false;
        entry_ = false;
        snprintf(fm_.search_q, sizeof(fm_.search_q), "%s", entry_le_.buf);
        snprintf(sf_query_, sizeof(sf_query_), "%s", entry_le_.buf);     // the form's Name contains is this text
        fm_.run_search();
        *out = R_REDRAW;
        return true;
    }
    if (search_edit_ && k == KEY_ESCAPE) {
        search_edit_ = false;
    }
    if (prompt_ && k == KEY_RETURN) {                                  // T228 R21: the answer of an operation's text prompt
        char text[LE_MAX + 1];
        snprintf(text, sizeof(text), "%s", entry_le_.buf);
        prompt_ = false;
        entry_ = false;
        *out = prompt_done(text);
        return true;
    }
    if (prompt_ && k == KEY_ESCAPE) {
        prompt_ = false;
    }
    if (ask_node_ && k == KEY_RETURN) {
        const MenuNode *n = ask_node_;
        ask_node_ = 0;
        prompt_ = false;
        entry_ = false;
        char text[LE_MAX + 1];
        snprintf(text, sizeof(text), "%s", entry_le_.buf);
        int l = (int)strlen(text);
        while (l > 0 && text[l - 1] == ' ') {
            text[--l] = 0;
        }
        if (ui_attr(n->attr, "job")) {                                // T228 R21: a named file written in steps with the progress display (Save frame)
            memset(&node_task_, 0, sizeof(node_task_));
            node_task_.label = "Saving the state";
            node_busy_[0] = 0;
            node_task_.op = n->op;
            node_task_.bind = n->bind;
            node_task_.nbind = n->nbind;
            *out = start_job(node_task_, text, true);
            return true;
        }
        OpResult r;
        int rc = m_run_bound(c_, n->op, n->bind, n->nbind, 0, &r, 0, text);
        set_status(r.msg[0] ? r.msg : (rc ? "failed" : "done"), rc != 0);
        *out = rc ? R_REDRAW : (n->closes_menu ? R_CLOSE : R_REDRAW);
        return true;
    }
    if (ask_node_ && k == KEY_ESCAPE) {
        ask_node_ = 0;
        prompt_ = false;
    }
    switch (k) {
    case KEY_ESCAPE:
        entry_ = false;
        entry_set_ = -1;
        set_status("Cancelled", false);
        *out = R_REDRAW;
        return true;
    case KEY_RETURN: {
        entry_ = false;
        char text[LE_MAX + 1];
        snprintf(text, sizeof(text), "%s", entry_le_.buf);
        if (entry_set_ >= 0) {                                       // a text setting: the same operation a REST client calls
            OpResult r;
            int rc = settings_set(c_, c_->desc->settings[entry_set_].key, text[0] ? text : " ", &r);
            entry_set_ = -1;
            set_status(r.msg, rc != 0);
            return *out = R_REDRAW, true;
        }
        int l = (int)strlen(text);
        while (l > 0 && text[l - 1] == ' ') {                       // no spaces at the end of a name
            text[--l] = 0;
        }
        const char *t = text;
        while (*t == ' ') {
            t++;
        }
        *out = run_task(*entry_task_, t);
        return true;
    }
    case KEY_F1: case KEY_F2: case KEY_F3: case KEY_F4: case KEY_F5: case KEY_F6: case KEY_F7: case KEY_F8:
    case KEY_BREAK: case KEY_F10: case KEY_SCRLOCK: case KEY_MENU:
        entry_ = false;
        entry_set_ = -1;
        entry_mset_ = false;
        prompt_ = false;
        sf_edit_ = -1;
        if (pick_form_) {
            pick_form_ = false;
            pick_ = false;
        }
        if (pick_new_) {
            pick_new_ = pick_ = false;
            pick_release();
        }
        return false;
    default: {
        // T180 D8: the one line editor (app/edit) takes every other key of a text: characters go in at the cursor, DEL (INST/DEL) takes the one before
        // it, CRSR left / right, HOME and END (CLR = SHIFT+HOME) move it. RETURN and <- / ESC were taken above: no editing key takes or cancels.
        // The search, a setting's text, an operation's own question that asked for it (ops_ask_text `any`) and a node's `ask_any` take any printable character, the others (a file or folder name, a task's name, a node's `ask`, an operation's question without `any`) not the ones FAT or a path cannot hold.
        const bool any = search_edit_ || sf_edit_ >= 0 || (entry_set_ >= 0 && !entry_rename_ && !entry_mset_) || (prompt_ && prompt_any_) || (ask_node_ && ask_any_);
        entry_le_.reject = any ? 0 : "/\\:*?\"<>|";
        const int cur0 = entry_le_.cur, len0 = entry_le_.len;
        le_key(&entry_le_, k);
        *out = (entry_le_.cur != cur0 || entry_le_.len != len0) ? R_REDRAW : R_NONE;
        return true;
    }
    }
}

MenuCtl::Result MenuCtl::run_task(const Task &t, const char *text)
{
    OpResult r;
    if (t.ask && t.pick_dir) {
        return start_job(t, text);
    }
    if (t.job) {                                                    // base 3.3: a stepped operation, called again while it answers `more`, with the progress line and a cancel (start_job, tick)
        if (t.ask) {
            note_folder();
        }
        return start_job(t, text ? text : "", true);                // the operation places the name itself (bare), as the node attribute `job` does
    }
    if (t.ask) {
        note_folder();
    }
    int rc = m_run_bound(c_, t.op, t.bind, t.nbind, 0, &r, 0, text);
    if (rc) {
        set_status(r.msg[0] ? r.msg : "failed", true);
        return R_REDRAW;
    }
    if (take_screen()) {                                            // T228 R1: the task opens a screen (Timewarp..., Monitor...): the screen is the answer
        return R_REDRAW;
    }
    if (wizard()) {                                                 // the task opened a wizard: its screen is the answer, the status line starts empty
        set_status("", false);
        return R_REDRAW;
    }
    char s[OP_MSG_MAX];
    if (t.ask && r.msg[0]) {
        snprintf(s, sizeof(s), "%s", r.msg);
    } else {
        snprintf(s, sizeof(s), "%s: done", t.label);
    }
    set_status(s, false);
    return t.closes_menu ? R_CLOSE : R_REDRAW;
}


// An action that asks for an address shows the prompt first; one that does not runs at once.
int MenuCtl::repeat_count(const FileAction &a, const char *file)
{
    OpResult r;
    if (m_run_bound(c_, a.repeat_op, a.bind, a.nbind, file, &r, 0) || r.ndata < 2) {
        return 0;
    }
    return r.data[0] | (r.data[1] << 8);
}

MenuCtl::Result MenuCtl::start_action(const FileAction &a, const char *file)
{
    if (a.ask) {
        begin_entry(a, file);
        return R_REDRAW;
    }
    return run_action(a, file);
}

MenuCtl::Result MenuCtl::run_action(const FileAction &a, const char *file, int32_t ask)
{
    pend_begin();
    const Result r = run_action_inner(a, file, ask);
    if (!(busy_ && job_kind_ == JOB_ACTION)) {                      // T312: a job's pend_end comes when the job ends (load_end, tick)
        pend_end(a, file, ask);
    }
    return r;
}

void MenuCtl::pend_begin()
{
    pend_on_ = false;
    c_->fs->file_loading(true);                                           // no answer of an earlier open stands
}

void MenuCtl::pend_end(const FileAction &a, const char *file, int32_t ask)
{
    pend_arm(a, file, ask, c_->fs->file_loading(true));
}

// The action waits for its file (fetching: the file is still being fetched) and runs again from pend_tick
void MenuCtl::pend_arm(const FileAction &a, const char *file, int32_t ask, bool fetching)
{
    if (fetching && strlen(file) < sizeof(pend_file_) && strlen(fm_.path) < sizeof(pend_dir_)) {
        pend_act_ = a;
        if (a.label && a.label != pend_label_) {                         // the label may be a repeated entry's (chooser_lbl_), which the next sheet refills
            snprintf(pend_label_, sizeof(pend_label_), "%s", a.label);
        }
        pend_act_.label = a.label ? pend_label_ : 0;
        pend_on_ = true;
        snprintf(pend_file_, sizeof(pend_file_), "%s", file);
        snprintf(pend_dir_, sizeof(pend_dir_), "%s", fm_.path);
        pend_ask_ = ask;
        pend_t_ = c_->io->now_ms();
        set_status(c_->fs->open_note(), false);
    }
}

bool MenuCtl::pend_tick(uint32_t now)
{
    if (!pend_on_) {
        return false;
    }
    if (!is_browser() || strcmp(fm_.path, pend_dir_)) {                   // the person left the folder: nothing is waited for any more
        pend_on_ = false;
        set_status("", false);
        return true;
    }
    if (now - pend_t_ < 300) {
        return false;
    }
    const FileAction a = pend_act_;
    char f[FS_PATH_MAX];
    snprintf(f, sizeof(f), "%s", pend_file_);
    if (run_action(a, f, pend_ask_) == R_CLOSE) {               // still fetching: pending again (the status row says so); else it has run, and a Run closes the menu as a key's would
        leave();                                                // apply() does the same for a key's R_CLOSE: the place the menu reopens at is saved (leave() does nothing in an application's session)
        (app_mode_ ? close_req_ : pump_close_) = true;
    }
    return true;
}

// The folder of the last file the menu mounted or ran: where a Create task's folder browser starts when the menu has no folder of its own
void MenuCtl::note_last_dir(const char *file)
{
    const char *src = fm_.image_ft >= 0 ? fm_.path : file;          // inside a disk image: the image's own folder
    const char *sl = strrchr(src, '/');
    if (sl && sl != src && (size_t)(sl - src) < sizeof(fm_.last_dir)) {
        memcpy(fm_.last_dir, src, (size_t)(sl - src));
        fm_.last_dir[sl - src] = 0;
    }
}

MenuCtl::Result MenuCtl::run_action_inner(const FileAction &a, const char *file, int32_t ask)
{
    if (a.op && !strncmp(a.op, "ui.", 3)) {
        chooser_ = false;
        return ui_action(a.op, file);
    }
    if (const MenuVList *vl = menu_vlist(a.op)) {                       // the file is a list for the browser (a tape image's entries)
        chooser_ = false;
        if (!fm_.open_vlist(vl, file)) {
            return R_REDRAW;
        }
        return R_REDRAW;
    }
    if (fm_.vmode == 4) {
        ask = fm_.vl_index;                                               // the entry the sheet was opened on goes to the bound index
    }
    if (!strcmp(a.op, "menu.browse")) {
        chooser_ = false;
        fm_.browse_image(file);
        return R_REDRAW;
    }
    OpResult r;
    if (a.index) {
        ask = a.index;                                                    // T228 R21: the number of the repeated entry goes to the bound asked value
    }
    if (a.job) {                                                          // T312 S1, S2: a stepped load: the menu's job calls the operation (tick, load_end)
        chooser_ = false;
        return start_load(JOB_ACTION, &a, a.label, a.op, file, ask);
    }
    int rc = m_run_bound(c_, a.op, a.bind, a.nbind, file, &r, ask);
    if (rc) {
        set_status(r.msg[0] ? r.msg : "failed", true);
        return R_REDRAW;
    }
    if (take_prompt()) {                                          // a zip of several cartridges asks which one; the menu stays up until the choice loads
        chooser_ = false;
        pl_close_ = menu_action_closes(c_, a);
        return R_REDRAW;
    }
    if (a.show && r.ndata > 0) {                                          // T228 R21: the text the operation returned (SID "Show Info")
        chooser_ = false;
        fm_.start_view_text(a.label, r.data, (uint32_t)r.ndata);
        return R_REDRAW;
    }
    const char *slash = strrchr(file, '/');
    note_last_dir(file);
    char s[200], lb[120];
    media_action_label(c_, a.label, lb, sizeof(lb));                      // T292 D3: "Mount Disk to Drive 9"
    snprintf(s, sizeof(s), "%s: %s", lb, slash ? slash + 1 : file);
    set_status(s, false);
    chooser_ = false;
    return menu_action_closes(c_, a) ? R_CLOSE : R_REDRAW;
}

// The text of the state that locks a setting's row (Setting::lock_state), null while it has none.
const char *MenuCtl::setting_lock(const Setting &s) const
{
    if (!s.lock_state) {
        return 0;
    }
    const char *t = ops_state(c_, s.lock_state);
    return t && t[0] ? t : 0;
}

MenuCtl::Result MenuCtl::change_setting(int dir)
{
    const MenuEntry &e = tree_.e[cur().first + sel_[area_][tab_]];
    if (e.kind != EK_SETTING) {
        return R_NONE;
    }
    if (picture_row(e)) {                                            // T187 D5: stepping would apply a mode; the page is the way
        return R_NONE;
    }
    const Setting &s = c_->desc->settings[e.index];
    if (const char *lk = setting_lock(s)) {                          // T228 R21: FW refuses the edit of an overridden item; the stored value stays
        set_status(lk, true);
        return R_REDRAW;
    }
    int v = (c_->settings->value(e.index) + dir + s.nvalues) % s.nvalues;
    char first[96];
    first[0] = 0;
    if (hkx_learn_item(c_, e.index)) {                                // T207 D2: stepping skips a key another hotkey uses; when only the current one is left, it stays
        char why[96];
        why[0] = 0;
        int hops = 0;
        while (hops < s.nvalues && hkx_value_refused(c_, e.index, v, why, sizeof(why))) {
            if (!first[0]) {
                snprintf(first, sizeof(first), "%s", why);
            }
            v = (v + dir + s.nvalues) % s.nvalues;
            hops++;
        }
        if (hops >= s.nvalues) {
            set_status(first, true);
            return R_REDRAW;
        }
    }
    // the same operation a REST or WS client calls (T104.1 D3)
    OpResult r;
    int rc = settings_set(c_, s.key, s.values[v], &r);
    if (!rc && first[0]) {                                           // the key(s) stepped over are named
        char l2[128];
        snprintf(l2, sizeof(l2), "%s: %s (%s)", s.label, s.values[v], first);
        set_status(l2, false);
    } else {
        set_status(r.msg, rc != 0);
    }
    return R_REDRAW;
}

bool MenuCtl::pump(bool quiet)
{
    int nk = quiet ? 0 : 1;
    bool changed = false;
    if (nk == 0 && tour_due_ && find_can_open()) {                   // T299 D12: the first start's tour, on the first quiet pass of the open menu (after a module's question)
        tour_due_ = false;
        const bool played = tour_start();
        if (c_->settings && !c_->settings->safe() && !c_->settings->fallback() && coretour_first_start(c_)) {
            c_->settings->save();                                   // the first start is spent, played or not: the next start is not a first start (D12); a file that is there now is not written over
        }
        if (played) {
            nk++;
            changed = true;
        }
    }
    if (goto_redraw_) {                                              // T262 D4: a goto_screen of a library moved the open menu (the loop took the request at its pass): the screen is drawn now, not with the next key
        goto_redraw_ = false;
        changed = true;
    }
    if (nk == 0 && wait_on_) {                                       // T305 (third review): the confirmed operation that waits; the pass of its RETURN drew the line, this one runs it
        wait_on_ = false;
        OpResult r;
        int rc = m_run_bound(c_, wait_node_.op, wait_node_.bind, wait_node_.nbind, 0, &r);
        set_status(r.msg[0] ? r.msg : (rc ? "failed" : "done"), rc != 0);
        if (!rc && wait_node_.closes_menu) {                         // as a key's R_CLOSE (pend_tick does the same)
            leave();
            (app_mode_ ? close_req_ : pump_close_) = true;
        }
        nk++;
        changed = true;
    }
    if (nk == 0 && wizard() && map_tick()) {                         // a wizard's next press (the pad mapping)
        nk++;
        changed = true;
    }
    if (nk == 0 && busy_) {                                          // a file being written (T122): one chunk per pass, so the percentage on screen moves and the core lock is taken one chunk at a time
        uint32_t ts = c_->io->now_ms();
        bool ch = tick();
        printf("[core] create step: %d percent, %u ms\n", progress(), (unsigned)(c_->io->now_ms() - ts));
        if (ch) {
            nk++;
            changed = true;
        }
    }
    if (nk == 0 && learn_poll()) {                                   // T207: the key the person pressed for a hotkey row or a pad-key row
        nk++;
        changed = true;
    }
    uint32_t now = c_->io->now_ms();
    if (nk == 0 && pick_ && pick_dyn_ && now - pl_last_ >= 500) {      // T228 R21: a list that fills while it is up (the access points of a scan)
        pl_last_ = now;
        if (pick_list_refresh()) {
            nk++;
            changed = true;
        }
    }
    char gn[40];
    if (!nk && !app_mode_ && layout_is("terminal") && layout_param("grid", gn, sizeof(gn)) && menu_grid_tick(gn)) {      // a text screen of a library: the monitor's stops, finished run-tos and live log
        nk++;
        changed = true;
    }
    if (toast_expire()) {                                            // T160: the volume line ran out; the screen takes it away
        nk++;
        changed = true;
    }
    if (!nk && c_->desc->live_ms && now - last_live_ >= c_->desc->live_ms) {      // T175: state rows that show a register (the pins of the ports)
        last_live_ = now;
        nk++;
        changed = true;
    }
    if (!nk && pend_tick(now)) {
        nk++;
        changed = true;
    }
    if (!nk && now - last_relist_ >= (fm_.loading ? 300u : 2000u)) {   // media that mounted after the menu opened; a folder a job still fetches (D41) is read again at once when the job ends
        last_relist_ = now;
        if (relist()) {
            nk++;
            changed = true;
        }
    }
    if (now - last_show_ >= 2000) {                                  // what the machine holds changed outside the menu: a show_state or a hide flipped (a key press that ran no operation does not look)
        last_show_ = now;
        if (sync_show()) {
            changed = true;
        }
    }
    return changed;
}

// T160 (board 2026-10-31): a short line over whatever page is open. The screen shows it from toast_text() until toast_expire() takes it away.
void MenuCtl::toast(const char *s)
{
    snprintf(toast_, sizeof(toast_), "%s", s);
    toast_until_ = c_->io->now_ms() + TOAST_MS;
    toast_rev_++;
}

bool MenuCtl::toast_expire()
{
    if (toast_[0] && (int32_t)(c_->io->now_ms() - toast_until_) >= 0) {
        toast_[0] = 0;
        toast_rev_++;
        return true;
    }
    return false;
}

// T228 R21 (FW user_file_interaction.cc:45-55, 87-93; tree_browser.cc:515): what changes a place is offered only where the place is writable. Move, Cut, Rename and
// Delete follow the entry (a read-only attribute also takes them away, FileInfo::is_writable, file_system.cc:5-17); New folder and Paste follow the folder.
static bool sheet_offers(CoreCtx *c, const FileAction &a, const char *path, bool entry_ro)
{
    if (!a.op) {
        return true;
    }
    bool entry_op = !strcmp(a.op, "ui.move") || !strcmp(a.op, "ui.clip1") || !strcmp(a.op, "ui.rename") || !strcmp(a.op, "ui.delete");
    bool folder_op = !strcmp(a.op, "ui.mkdir") || !strcmp(a.op, "ui.paste");
    if (!entry_op && !folder_op) {
        return true;
    }
    return c->fs->writable(path) && !(entry_op && entry_ro);
}

MenuCtl::Result MenuCtl::activate(bool primary, bool all)
{
    if (is_browser()) {
        if (chooser_) {
            return start_action(chooser_acts_[chooser_sel_], chooser_file_);
        }
        if (search_tab() && !fm_.vmode) {                              // nothing found yet: RETURN asks for the query (T262 D4: the form is '/', also when a library is a source)
            begin_search_edit();
            return R_REDRAW;
        }
        if (fm_.sel >= fm_.nlist) {
            return R_NONE;
        }
        const FsEntry &f = fm_.list[fm_.sel];
        char full[FS_PATH_MAX];
        fm_.full_path(fm_.sel, full, sizeof(full));
        bool up = !strcmp(f.name, "..");
        bool plain = cur().id && !strcmp(cur().id, "browse");               // the Library's own tab: not the online listing, not a search
        if (f.dir && primary && fm_.image_ft < 0 && f.name[0] != '[' && up && plain) {      // RIGHT on a folder enters it (GitHub #90, T219); RIGHT on ".." is the sheet of the folder the browser is in (GitHub #42: a folder without a subfolder had none)
            int n = 0, nuni, nitems;
            const FileAction *uni = FileMgr::universal(&nuni);
            const FileAction *items = FileMgr::folder_items(&nitems);
            bool inside = strrchr(fm_.path, '/') != fm_.path && !fm_.vmode;     // a folder below a medium's top: what is done to a folder applies to it (the top of a medium and "/" are no folder to rename or delete)
            if (inside) {
                for (int k = 2; k < nuni; k++) {
                    if (sheet_offers(c_, uni[k], fm_.path, false)) {
                        chooser_buf_[n++] = uni[k];
                    }
                }
            }
            for (int k = 0; k < nitems; k++) {
                if (k == 1 && !c_->lib.nclip) {
                    continue;
                }
                if (!sheet_offers(c_, items[k], fm_.path, false)) {
                    continue;
                }
                chooser_buf_[n++] = items[k];
            }
            chooser_ = true;
            chooser_acts_ = chooser_buf_;
            chooser_n_ = n;
            chooser_ft_ = 0;
            chooser_sel_ = 0;
            folder_sheet_ = true;
            snprintf(chooser_file_, sizeof(chooser_file_), "%s", fm_.path);
            return R_REDRAW;
        }
        if (f.dir) {
            if (fm_.vmode && f.name[0] != '.' ) {                      // a folder in a list: the Library goes there
                if (strlen(full) >= sizeof(fm_.path)) {
                    set_status("The path is too long", true);
                    return R_REDRAW;
                }
                snprintf(fm_.path, sizeof(fm_.path), "%s", full);
                fm_.vmode = 0;
                fm_.sel = 0;
                fm_.load_dir();
                return R_REDRAW;
            }
            fm_.enter_dir(f.name);
            return R_REDRAW;
        }
        if (fm_.vmode == 4 && fm_.vlist) {                                     // an entry of a list the browser shows for a file (a tape image): its actions
            fm_.vl_index = fm_.sel;
            chooser_ = true;
            folder_sheet_ = false;
            chooser_acts_ = fm_.vlist->acts;
            chooser_n_ = fm_.vlist->nacts;
            chooser_sel_ = 0;
            if (primary) {
                return run_action(fm_.vlist->acts[0], fm_.vl_path);
            }
            snprintf(chooser_file_, sizeof(chooser_file_), "%s", fm_.vl_path);
            return R_REDRAW;
        }
        const FileType *ft = 0;
        const FileAction *acts = 0;
        int nacts = 0;
        if (fm_.image_ft >= 0) {                                      // a file inside a disk image: the image's actions
            ft = &c_->desc->filetypes[fm_.image_ft];
            acts = ft->inner;
            nacts = ft->ninner;
        } else if (fm_.visible_ext(f.name, &ft)) {
            acts = ft->actions;
            nacts = ft->nactions;
            // T104.1 D4 size_in: an action a library contributed for files of certain sizes is offered for those files only
            bool sized = false;
            for (int k = 0; k < nacts; k++) {
                sized |= acts[k].nsize_in > 0 || acts[k].show_state;
            }
            if (sized) {
                int w = 0;
                for (int k = 0; k < nacts && w < FILT_MAX; k++) {
                    if (acts[k].show_state && !cond_holds(acts[k].show_state, node_state_text, c_)) {     // T228 R21: offered only while its state holds
                        continue;
                    }
                    bool ok = acts[k].nsize_in == 0;
                    for (int z = 0; z < acts[k].nsize_in; z++) {
                        ok |= (uint64_t)f.size == acts[k].size_in[z];
                    }
                    if (ok) {
                        filt_[w++] = acts[k];
                    }
                }
                acts = filt_;
                nacts = w;
            }
        } else {
            ft = 0;
        }
        if (mount_slot_ >= 0 && fm_.image_ft < 0 && c_->desc->media[mount_slot_].mount) {      // T212 D5: the drive's own mount action, whichever way the file was chosen
            const MediaSlot &ms = c_->desc->media[mount_slot_];
            const char *want = ms.replace && ops_state(c_, ms.state) ? ms.replace : ms.mount;      // T92 D-17b: a filled slot may swap by another action
            for (int k = 0; k < nacts; k++) {
                if (!strcmp(acts[k].label, want)) {
                    end_mount();
                    return start_action(acts[k], full);
                }
            }
        }
        if (fm_.image_ft >= 0) {
            if (nacts == 1 || primary) {
                return start_action(acts[0], full);
            }
        } else if (!all && nacts >= 1 && primary) {
            return start_action(acts[0], full);
        } else if (!all && nacts == 0 && primary) {
            static const FileAction view_act = { "View", "ui.view", 0, 0, false, 0, 0, 0, 0, 'T' };
            pend_begin();
            const Result r = ui_action("ui.view", full);           // a file no action knows: RIGHT shows it
            pend_end(view_act, full, 0);
            return r;
        }
        int n = 0;
        for (int k = 0; k < nacts && n < 30; k++) {
            if (!acts[k].repeat_op) {
                chooser_buf_[n++] = acts[k];
                continue;
            }
            int cnt = repeat_count(acts[k], full);                        // T228 R21: one entry per song ("Play Song %d")
            const char *pc = strstr(acts[k].label, "%d");
            for (int j = 1; j <= cnt && n < CHOOSER_MAX - 8; j++, n++) {
                chooser_buf_[n] = acts[k];
                chooser_buf_[n].repeat_op = 0;
                chooser_buf_[n].index = (int16_t)j;
                chooser_buf_[n].key = 0;
                if (!pc) {                                                  // no "%d": the action is offered once, as it is, while the counting operation says yes (a file check)
                    continue;
                }
                nf_copy(chooser_lbl_[n], sizeof(chooser_lbl_[n]), acts[k].label, (size_t)(pc - acts[k].label));   // the label up to its "%d"
                size_t used = strlen(chooser_lbl_[n]);
                snprintf(chooser_lbl_[n] + used, sizeof(chooser_lbl_[n]) - used, "%d%s", j, pc + 2);
                chooser_buf_[n].label = chooser_lbl_[n];
            }
        }
        if (fm_.image_ft < 0) {
            int nuni;
            const FileAction *uni = FileMgr::universal(&nuni);
            for (int k = 0; k < nuni; k++) {
                if (sheet_offers(c_, uni[k], full, (f.attr & FS_ATTR_RDONLY) != 0)) {
                    chooser_buf_[n++] = uni[k];
                }
            }
            if (c_->file_app_action && n < 30) {                       // T228 R21: an application's action for this file, looked up now (FW: after Rename and Delete)
                if (const FileAction *pa = c_->file_app_action(c_, f.name, f.size, f.dir)) {
                    chooser_buf_[n++] = *pa;
                }
            }
        }
        chooser_ = true;
        folder_sheet_ = false;
        chooser_acts_ = chooser_buf_;
        chooser_n_ = n;
        chooser_ft_ = ft ? (int)(ft - c_->desc->filetypes) : 0;
        chooser_sel_ = 0;
        snprintf(chooser_file_, sizeof(chooser_file_), "%s", full);
        return R_REDRAW;
    }
    const MenuEntry &e0 = tree_.e[cur().first + sel_[area_][tab_]];
    if (cur().drive_page) {                                           // T212 D5: a row of the drive list: back to Home first, then it does its work
        MenuEntry copy = e0;
        go(area_, cur().parent);
        if (copy.kind == EK_TASK) {
            const Task &t = c_->desc->tasks[copy.index];
            if (t.ask && t.pick_dir) {
                begin_pick(t);
                return R_REDRAW;
            }
            if (t.ask) {
                begin_text(t);
                return R_REDRAW;
            }
            return run_task(t, 0);
        }
        return drive_row(copy);
    }
    const MenuEntry &e = e0;
    char msg[OP_MSG_MAX];
    msg[0] = 0;
    switch (e.kind) {
    case EK_TASK: {
        const Task &t = c_->desc->tasks[e.index];
        if (t.ask && t.pick_dir) {
            begin_pick(t);
            return R_REDRAW;
        }
        if (t.ask) {
            begin_text(t);
            return R_REDRAW;
        }
        return run_task(t, 0);
    }
    case EK_MEDIA:
        return open_drive(e.index);
    case EK_DRIVE_MOUNT:
    case EK_DRIVE_EJECT:
        return drive_row(e);
    case EK_SETTING:
        if (picture_row(e)) {
            begin_pick_modes();
            return R_REDRAW;
        }
        if (hkx_learn_item(c_, e.index)) {                              // T207 D1: RETURN on a hotkey row asks for the key; LEFT / RIGHT still step
            begin_learn(e.index);
            return R_REDRAW;
        }
        if (c_->desc->settings[e.index].kind == 3 || c_->desc->settings[e.index].kind == 4) {
            begin_pick_file(e.index);
            return R_REDRAW;
        }
        if (rom_choice_is(c_->desc->settings[e.index])) {              // T311 D2: RETURN on a ROM role's row lists the files of the core's roms folder that fit it, Auto first
            const Setting &rs = c_->desc->settings[e.index];
            begin_pick_list(rs.label ? rs.label : rs.key, "", "", 0, e.index);
            return R_REDRAW;
        }
        if (c_->desc->settings[e.index].kind == 1 && c_->desc->settings[e.index].nvalues > 2) {       // a text with a pick list: values[2] names the state that holds the rows
            const Setting &ps = c_->desc->settings[e.index];
            begin_pick_list(ps.label ? ps.label : ps.key, ps.values[2], "", 0, e.index);
            return R_REDRAW;
        }
        if (c_->desc->settings[e.index].kind) {
            begin_text_setting(e.index);
            return R_REDRAW;
        }
        return change_setting(1);
    case EK_SAVE_SET:
        begin_set_save();
        return R_REDRAW;
    case EK_LOAD_SET:
        begin_set_load();
        return R_REDRAW;
    case EK_OPENS:                                                  // T187 D2: the page this row opens is the hidden tab of this area that names this tab as its parent
        for (int b = 0, skip = e.index < 0 ? -e.index - 1 : 0; b < tree_.a[area_].ntabs; b++) {      // a negative index: the k-th page of this tab (T228 D18)
            if (tree_.a[area_].tabs[b].page && tree_.a[area_].tabs[b].parent == tab_ && skip-- <= 0) {
                go(area_, b);
                return R_REDRAW;
            }
        }
        return R_NONE;
    case EK_NODE:
        return run_node(tree_.nodes[e.index], e.label);
    case EK_TOUR:                                                   // T299 D12: the core's tour again
        tour_start();
        return R_REDRAW;
    case EK_KEYS_HELP:                                              // T228 D12: the viewer on the keys text; the screens this core has decide which parts it names
        {
            char tw[96], mon[96];
            const bool has_tw = screen_way("timeline", tw, sizeof(tw)), has_mon = screen_way("terminal", mon, sizeof(mon));
            diag_help_areas(has_tw ? tw : 0, has_mon ? mon : 0);
        }
        fm_.start_view_mem(e.label, 5, false);
        return R_REDRAW;
    case EK_HEADING:
    case EK_BROWSER:
    case EK_INFO:
        return R_NONE;
    default:
        return run_fixed(e);
    }
    return R_NONE;
}

static const char *node_state_text(void *user, const char *name);

// T212 D3: the machine line of Home, from the values of the settings the core names (CoreDesc::machine_info). T228 DC5: a setting that is listed only while a
// feature is on (show_state) is named only while it is on - the line says what the machine has, not what a switched-off part is set to.
void MenuCtl::machine_line(char *out, int n) const
{
    out[0] = 0;
    const CoreDesc *d = c_->desc;
    if (!d->machine_info) {
        return;
    }
    int w = 0;
    for (const char *p = d->machine_info; *p;) {
        const char *e = strchr(p, ',');
        int l = e ? (int)(e - p) : (int)strlen(p);
        for (int i = 0; i < d->nsettings; i++) {
            const Setting &s = d->settings[i];
            const char *name = s.label ? s.label : s.key;
            if (s.kind || (int)strlen(name) != l || strncasecmp(name, p, l)) {
                continue;
            }
            if (s.show_state && !cond_holds(s.show_state, node_state_text, c_)) {
                break;
            }
            const char *v = s.values[c_->settings->value(i)];
            if (!strcasecmp(v, "None")) {
                break;
            }
            bool ram = strstr(name, "RAM") || strstr(name, "Memory");
            w += snprintf(out + w, n - w, "%s%s%s%s", w ? " - " : "", ram ? name : "", ram ? " " : "", v);
            break;
        }
        if (!e || w >= n - 1) {
            break;
        }
        p = e + 1;
    }
}

// ---- T212 D5: the drive list ----------------------------------------------------------------------------------------------------------------------
// RETURN on a drive row of Home opens a short page of what belongs to that drive: an empty one is filled from the Library or with a blank medium, a mounted
// one is ejected, saved, reset. The rows are the page's reserved entries (menutree.cc), made again each time from the slot's state and its lists.
MenuCtl::Result MenuCtl::open_drive(int slot)
{
    const CoreDesc *d = c_->desc;
    const MediaSlot &m = d->media[slot];
    int pg = -1;
    for (int b = 0; b < tree_.a[area_].ntabs; b++) {
        if (tree_.a[area_].tabs[b].drive_page) {
            pg = b;
        }
    }
    if (pg < 0 || !menu_slot_is_drive(m)) {
        return R_NONE;
    }
    MenuTab &tb = tree_.a[area_].tabs[pg];
    const bool mounted = slot_text(c_, m) != 0;
    int n = 0;
    auto put = [&](EntryKind k, const char *label, int index) {
        if (n < DRIVE_PAGE_ROWS) {
            tree_.e[tb.first + n].kind = k;
            tree_.e[tb.first + n].label = label;
            tree_.e[tb.first + n].index = index;
            n++;
        }
    };
    if (mounted && m.eject_op) {
        put(EK_DRIVE_EJECT, "Eject", slot);
    }
    if (m.mount) {
        put(EK_DRIVE_MOUNT, mounted ? "Replace from Library..." : "Mount from Library...", slot);
    }
    const char *list = mounted ? m.mounted_tasks : m.empty_tasks;
    for (int i = 0; i < d->ntasks; i++) {
        if (groups_have(list, d->tasks[i].label)) {
            put(EK_TASK, d->tasks[i].label, i);
        }
    }
    if (n == 0) {
        return R_NONE;
    }
    tb.count = n;
    drive_slot_ = slot;
    fill_drive_title();
    tb.name = drive_title_;
    sel_[area_][pg] = 0;
    first_[area_][pg] = 0;
    go(area_, pg);
    return R_REDRAW;
}

MenuCtl::Result MenuCtl::drive_row(const MenuEntry &e)
{
    const MediaSlot &m = c_->desc->media[e.index];
    if (e.kind == EK_DRIVE_EJECT) {
        if (m.eject_op && ops_state(c_, m.state)) {
            OpResult r;
            int rc = m_run_bound(c_, m.eject_op, m.eject_bind, m.neject_bind, 0, &r);
            char s[120], nm[40];
            media_label(c_, m, nm, sizeof(nm));
            snprintf(s, sizeof(s), rc ? "%s: cannot eject. %s" : "%s ejected", nm, r.msg);
            set_status(s, rc != 0);
            if (!rc) {
                toast(s);
                if (m.eject_closes) {
                    return R_CLOSE;
                }
            }
        }
        return R_REDRAW;
    }
    // EK_DRIVE_MOUNT: the Library, listing the types of this slot; RETURN on a file runs the slot's mount action
    for (int a = 0; a < tree_.nareas; a++) {
        for (int b = 0; b < tree_.a[a].ntabs; b++) {
            const MenuTab &tb = tree_.a[a].tabs[b];
            if (tb.count == 1 && tree_.e[tb.first].kind == EK_BROWSER) {
                mount_slot_ = e.index;
                fm_.ext_filter = m.exts;
                go(a, b);
                char s[120], nm[40];
                media_label(c_, m, nm, sizeof(nm));
                const bool filled = ops_state(c_, m.state) != 0;
                const FileAction *act = desc_slot_action(c_->desc, m, m.replace && filled ? m.replace : m.mount);      // the action RETURN will run (see activate)
                snprintf(s, sizeof(s), "Choose a file for %s - RETURN %s%s", nm, m.replace && filled ? "swaps the medium" : "mounts it",
                         act && desc_action_boots(*act) ? " and resets" : "");
                set_status(s, false);
                return R_REDRAW;
            }
        }
    }
    set_status("There is no Library on this core", true);
    return R_REDRAW;
}

void MenuCtl::end_mount()
{
    mount_slot_ = -1;
    fm_.ext_filter = 0;
}

// A fixed entry (menutree.cc FixedDef): the operation it names, the way its answer is told; "Return to host menu" first has the media written back and then asks the host.
MenuCtl::Result MenuCtl::run_fixed(const MenuEntry &e)
{
    const FixedDef *fd = menu_fixed(e.kind, e.index);
    if (!fd) {
        return R_NONE;
    }
    char msg[OP_MSG_MAX];
    OpResult r;
    msg[0] = 0;
    if (fd->pre_op) {
        if (m_call(c_, fd->pre_op, 0, 0, &r)) {
            set_status(r.msg, true);
            return R_REDRAW;
        }
    }
    if (!fd->op) {                                                   // the way back to the host: the host's own call
        if (!h_->return_to_host(msg, sizeof(msg))) {
            set_status(msg, true);
        }
        return R_REDRAW;
    }
    if (fd->confirm) {                                               // the firmware asks before it clears (configio.cc): the question, then this entry's operation
        static MenuNode fixed_q;
        memset(&fixed_q, 0, sizeof(fixed_q));
        fixed_q.kind = LN_OP;
        fixed_q.op = fd->op;
        fixed_q.closes_menu = fd->closes;
        begin_confirm(&fixed_q, fd->confirm);
        confirm_wait_ = fd->wait;
        return R_REDRAW;
    }
    int rc = m_call(c_, fd->op, 0, 0, &r);
    if (fd->ok_text || fd->closes) {
        if (rc) {
            set_status(r.msg[0] ? r.msg : fd->fail_text ? fd->fail_text : "failed", true);
            return R_REDRAW;
        }
        set_status(fd->ok_text ? fd->ok_text : "", false);
        return fd->closes ? R_CLOSE : R_REDRAW;
    }
    set_status(r.msg, rc != 0);
    return R_REDRAW;
}

// What a node does when it is activated: by RETURN on its row, or by its hotkey (ui `key`) from any screen.
MenuCtl::Result MenuCtl::run_node(const MenuNode &n, const char *label)
{
        char arg[96];
        if (n.kind == LN_OP && ui_attr(n.attr, "off", arg, sizeof(arg))) {        // greyed with its reason: RETURN says why
            set_status(arg, false);
            return R_REDRAW;
        }
        if (n.kind == LN_OP && ui_attr(n.attr, "goto", arg, sizeof(arg))) {
            if (n.op && n.op[0] && node_ready(n)) {                                 // a node that has an operation runs it on the way (a bookmark of the monitor)
                OpResult gr;
                m_run_bound(c_, n.op, n.bind, n.nbind, 0, &gr);
                fm_.apply_pending();
            }
            return goto_spec(arg) ? R_REDRAW : R_NONE;
        }
        if (n.kind == LN_OP && ui_attr(n.attr, "view", arg, sizeof(arg))) {         // the viewer on something the application keeps in memory
            static const char *const kinds[] = { "log", "edid", 0, "info", "scan", "help" };
            for (int k = 0; k < 6; k++) {
                if (kinds[k] && !strcmp(arg, kinds[k])) {
                    fm_.start_view_mem(label, k, k == 1);
                    return R_REDRAW;
                }
            }
        }
        if (n.kind == LN_LIST) {                                                    // T262 P1: the rows of the node's state, opened as a list
            if (!node_ready(n)) {
                return R_NONE;
            }
            char mo[40];
            if (!ui_attr(n.attr, "more", mo, sizeof(mo))) {
                mo[0] = 0;
            }
            begin_list_view(label, n.state ? n.state : "", n.op ? n.op : "", mo);
            return R_REDRAW;
        }
        if (n.kind != LN_OP || !node_ready(n)) {
            return R_NONE;
        }
        char q[120];
        char pk[48];
        const bool pick_state = ui_attr(n.attr, "pick", pk, sizeof(pk)) && pk[0] == '@';          // T262 P2: `pick = "@state"` is a list of choices; any other `pick` is the folder pick of a job
        if (pick_state) {
            begin_pick_node(n, label, pk + 1);
            return R_REDRAW;
        }
        if (ui_attr(n.attr, "rename")) {
            fm_.lib_sync();
            if (!c_->lib.cur[0]) {
                set_status("Nothing under the cursor: open the Browse tab and pick a file", true);
                return R_REDRAW;
            }
            begin_rename(c_->lib.cur);
            return R_REDRAW;
        }
        if ((ui_attr(n.attr, "job") && !ui_attr(n.attr, "ask")) || ui_attr(n.attr, "pick")) {          // job + ask: the name first (below), the job starts with it
            fm_.lib_sync();
            memset(&node_task_, 0, sizeof(node_task_));
            node_task_.label = label;
            node_task_.op = n.op;
            node_task_.bind = n.bind;
            node_task_.nbind = n.nbind;
            if (!ui_attr(n.attr, "busy", node_busy_, sizeof(node_busy_))) {         // T262 P4: what the job is called while it runs
                node_busy_[0] = 0;
            }
            char pl[40];
            if (ui_attr(n.attr, "pick", pl, sizeof(pl))) {
                static char pick_text[40];
                snprintf(pick_text, sizeof(pick_text), "%s", pl);
                node_task_.pick_dir = true;
                node_task_.pick_label = pick_text;
                begin_pick(node_task_);
                return R_REDRAW;
            }
            if (ui_attr(n.attr, "confirm", q, sizeof(q))) {
                begin_confirm_job(&node_task_, q);
                return R_REDRAW;
            }
            return start_job(node_task_, "");
        }
        if (ui_attr(n.attr, "ask", q, sizeof(q))) {
            begin_ask(&n, q);
            return R_REDRAW;
        }
        if (ui_attr(n.attr, "confirm", q, sizeof(q))) {
            begin_confirm(&n, q);
            return R_REDRAW;
        }
        OpResult r;
        int rc = m_run_bound(c_, n.op, n.bind, n.nbind, 0, &r);
        if (rc) {
            set_status(r.msg[0] ? r.msg : "failed", true);
            return R_REDRAW;
        }
        if (take_prompt()) {                                                    // T228 R21: the operation asks the person something
            return R_REDRAW;
        }
        if (take_screen()) {                                                    // T228 R1: a row that opens a screen (menu.screen)
            return R_REDRAW;
        }
        char s[OP_MSG_MAX];
        snprintf(s, sizeof(s), "%s", r.msg[0] ? r.msg : label);
        set_status(s, false);
        fm_.apply_pending();
        return n.closes_menu ? R_CLOSE : R_REDRAW;
}

// A node's own letter (ui `key`): E eject, X remove the cartridge, P pause, R reset ... Each core's TOML says which; nothing here knows a letter. A node that cannot work now says why.
MenuCtl::Result MenuCtl::hotkey(int k)
{
    char u = (char)toupper(k);
    // A letter declared on an element of this page (`bkey` of a button, `key` of a row) wins; a hotkey of the core (`key` anywhere) acts only where the page claims no such letter.
    for (int pass = 0; pass < 2; pass++) {
        int from = pass == 0 ? cur().first : 0, to = pass == 0 ? cur().first + cur().count : tree_.n;
        for (int i = from; i < to && i < tree_.n; i++) {
            const MenuEntry &e = tree_.e[i];
            if (e.kind != EK_NODE) {
                continue;
            }
            const MenuNode &n = tree_.nodes[e.index];
            char kb[8];
            bool own = pass == 0 && ui_attr(n.attr, "bkey", kb, sizeof(kb)) && kb[0] == u;
            if (!own) {
                own = ui_attr(n.attr, "key", kb, sizeof(kb)) && kb[0] == u && !(kb[0] == 'F' && kb[1] >= '1' && kb[1] <= '8');
            }
            if (!own) {
                continue;
            }
            char why[120];
            if (ui_attr(n.attr, "off", why, sizeof(why))) {
                set_status(why, false);
                return R_REDRAW;
            }
            if (n.kind == LN_OP && !node_ready(n)) {
                set_status(ui_attr(n.attr, "why", why, sizeof(why)) ? why : "Not available now", false);
                return R_REDRAW;
            }
            return run_node(n, e.label);
        }
    }
    return R_NONE;
}

// T209 D4: the same words in the host and the core application: "+/- PAGE" names the keys of a list that is longer than its window. Not in a text entry or a job, and only where the paging stage holds the keys (T296: not in an application's screen).
void MenuCtl::footer_legend(char *out, int n)
{
    if (tour_) {                                                    // T299 S19: a coach step names exactly the keys that work in it
        TourView v;
        tour_view(&v);
        snprintf(out, n, "%s", v.keys);
        return;
    }
    footer_legend_keys(out, n);
    if (paged_ && !entry_ && !busy_ && !wizard() && !fm_.view && stage_on(KS_PAGING)) {
        int p = (int)strlen(out);
        snprintf(out + p, n - p, "  +/- PAGE");
    }
}

// T262 P6: how the foot legend writes the key of a key-table row (the codes of tools/descrec.py KEY_NAMES and KEY_CTRL); false for a code with no name.
static bool legend_key_name(int code, char *out, int n)
{
    static const struct { int code; const char *name; } names[] = {
        { 0x85, "F1" }, { 0x89, "F2" }, { 0x86, "F3" }, { 0x8A, "F4" }, { 0x87, "F5" }, { 0x8B, "F6" }, { 0x88, "F7" }, { 0x8C, "F8" }, { 0x8E, "F10" },
        { 0x0D, "RETURN" }, { 0x1B, "<-" }, { 0x08, "DEL" }, { 0x20, "SPACE" }, { 0x13, "HOME" }, { 0x09, "TAB" }, { 0x11, "R/S" },
        { 0x01, "CTRL+A" }, { 0x02, "CTRL+B" }, { 0x03, "CTRL+C" }, { 0x04, "CTRL+D" }, { 0x05, "CTRL+E" }, { 0x0A, "CTRL+J" }, { 0x0B, "CTRL+K" }, { 0x0C, "CTRL+L" },
        { 0x0E, "CTRL+N" }, { 0x0F, "CTRL+O" }, { 0x10, "CTRL+P" }, { 0xBA, "CTRL+R" }, { 0x16, "CTRL+V" }, { 0x1A, "CTRL+Z" },
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (names[i].code == code) {
            snprintf(out, n, "%s", names[i].name);
            return true;
        }
    }
    if (code > 0x20 && code <= 0x7E) {
        snprintf(out, n, "%c", (code >= 'a' && code <= 'z') ? code - 32 : code);
        return true;
    }
    return false;
}

// The line at the foot: in the Library the keys of the row under the cursor, elsewhere the keys of the screen and the letters of the core.
void MenuCtl::footer_legend_keys(char *out, int n)
{
    if (confirm_node_ || confirm_task_ || flow_q_ || remote_q_) {
        snprintf(out, n, "RETURN  YES   <-  NO");
        return;
    }
    if (fm_.view) {                                                    // gate fix 8: the text and hex views have their own keys; the screen carries this one legend (view_status names the position only)
        snprintf(out, n, "UP/DOWN  PAGE   HOME/END  TOP OR END   <-  BACK");
        return;
    }
    if (learn_ >= 0) {
        snprintf(out, n, "PRESS A KEY   <- OR RUN/STOP  CANCEL");
        return;
    }
    if (entry_) {                                                      // a text has the keys: no hotkey of the menu runs here
        snprintf(out, n, "TYPE   DEL  DELETE   RETURN  OK   <-  CANCEL");
        return;
    }
    if (pick_ && pick_modes_ && picture_confirm_pending()) {           // T187 D9: the question is up: its keys, not the page's
        snprintf(out, n, "%s", picmodes_confirm_keys());
        return;
    }
    if (pick_ && pick_modes_) {
        snprintf(out, n, "UP/DOWN  BROWSE   RETURN  USE THIS MODE   <-  BACK");
        return;
    }
    if (pick_ && pick_form_) {
        snprintf(out, n, "UP/DOWN  ROW   RETURN  CHANGE   <-  BACK");
        return;
    }
    if (pick_ && pick_dyn_) {
        snprintf(out, n, pl_mode_ == PL_LIST ? "UP/DOWN  ROW   RETURN  OPEN   <-  BACK" : "UP/DOWN  CHOOSE   RETURN  TAKE   <-  CANCEL");
        return;
    }
    if (pick_ && pick_sets_) {
        snprintf(out, n, "UP/DOWN  CHOOSE   RETURN  LOAD AND RESET   <-  CANCEL");
        return;
    }
    if (pick_) {
        snprintf(out, n, "UP/DOWN  CHOOSE   RETURN  OPEN OR TAKE   <-  UP OR CANCEL");
        return;
    }
    if (busy_) {
        snprintf(out, n, "<-  CANCEL");
        return;
    }
    if (app_mode_) {                                                  // an application's screens: its tabs, the keys it binds, and whether RUN/STOP closes
        int nmax = 0, nvis = 0;
        for (int b = 0; b < tree_.a[area_].ntabs; b++) {
            if (!tab_is_hidden(area_, b)) {
                nvis++;
                if (tree_.a[area_].tabs[b].n > nmax) {
                    nmax = tree_.a[area_].tabs[b].n;
                }
            }
        }
        int p = 0;
        if (layout_is("terminal")) {
            p = snprintf(out, n, "EVERY KEY IS THE MONITOR'S");
        } else {
            p = snprintf(out, n, nvis > 1 ? "1-%d TAB  RETURN  SELECT  <- BACK" : "RETURN  SELECT  <- BACK", nmax);
        }
        for (int i = 0; i < cur().count && p < n - 20; i++) {          // the function keys of the open tab: "F3 DUMP"
            const MenuEntry &e = tree_.e[cur().first + i];
            char kb[8], lab[24];
            if (e.kind != EK_NODE || !ui_attr(tree_.nodes[e.index].attr, "key", kb, sizeof(kb)) || kb[0] != 'F') {
                continue;
            }
            if (!ui_attr(tree_.nodes[e.index].attr, "legend", lab, sizeof(lab))) {
                snprintf(lab, sizeof(lab), "%s", e.label);
                for (char *q = lab; *q; q++) {
                    if (*q == ' ') {
                        *q = 0;
                        break;
                    }
                }
            }
            for (char *q = lab; *q; q++) {
                if (*q >= 'a' && *q <= 'z') {
                    *q = (char)(*q - 32);
                }
            }
            p += snprintf(out + p, n - p, "  %s %s", kb, lab);
        }
        char why[100];
        snprintf(out + p, n - p, "  %s", locked(why, sizeof(why)) ? "R/S LOCKED" : "R/S CLOSE");
        return;
    }
    if (is_browser() && screen() && !busy_ && !fm_.view) {
        if (chooser_) {
            snprintf(out, n, "LETTER  RUN THE ITEM   RETURN  RUN   <-  CLOSE THE SHEET");
        } else if (search_tab() && !fm_.vmode) {
            snprintf(out, n, search_source_count() ? "RETURN  TYPE A NAME   /  SOURCES   1-3  TAB   <- UP" : "RETURN  TYPE A NAME   1-3  TAB   <- UP");
        } else if (fm_.seek_on) {
            snprintf(out, n, "TYPE THE NAME   ? ANY CHARACTER   RETURN OR <-  END");
        } else if (media_level()) {                                    // as the host's File Browser at "/": the keys that do something
            snprintf(out, n, "UP/DOWN  SELECT   RETURN  OPEN IT   / SEEK");
        } else if (fm_.sel < fm_.nlist && fm_.list[fm_.sel].dir) {
            if (!strcmp(fm_.list[fm_.sel].name, "..") && cur().id && !strcmp(cur().id, "browse")) {
                snprintf(out, n, "RETURN  UP   RIGHT  FOLDER ACTIONS   SPACE  MARK   <- UP   / SEEK");
            } else {
                snprintf(out, n, "RETURN  OPEN   RIGHT  OPEN   SPACE  MARK   <- UP   / SEEK");
            }
        } else if (mount_slot_ >= 0 && fm_.sel < fm_.nlist) {
            char nm[40];
            media_label(c_, c_->desc->media[mount_slot_], nm, sizeof(nm));
            snprintf(out, n, "RETURN  MOUNT IN %s   <- UP   / SEEK   F1  HOME", nm);
            for (char *p = out; *p; p++) {
                if (*p >= 'a' && *p <= 'z') {
                    *p = (char)(*p - 32);
                }
            }
        } else if (fm_.sel < fm_.nlist) {
            BrowseRow r;
            browse_row(fm_.sel, &r);
            snprintf(out, n, "RETURN  ACTIONS   RIGHT  %s   SPACE  MARK   <- UP   / SEEK", r.primary[0] ? r.primary : "VIEW");
            for (char *p = out; *p; p++) {
                if (*p >= 'a' && *p <= 'z') {
                    *p = (char)(*p - 32);
                }
            }
        } else {
            snprintf(out, n, "<- UP   / SEEK   F3  AREA");
        }
        return;
    }
    if (cur().drive_page) {                                           // T212 D5: the drive list
        snprintf(out, n, "UP/DOWN  CHOOSE   RETURN  DO IT   <-  BACK");
        return;
    }
    if (cur().page) {                                                 // T187 D2: a page a row opened; gate 1: its way back is worded as every list's
        const int sel = cur().count > 0 ? sel_[area_][tab_] : -1;
        const bool learn_row = sel >= 0 && tree_.e[cur().first + sel].kind == EK_SETTING && hkx_learn_item(c_, tree_.e[cur().first + sel].index);
        snprintf(out, n, "%s", learn_row ? "UP/DOWN  CHOOSE   RETURN  LEARN KEY   LEFT/RIGHT  CHANGE   <-  BACK" : "UP/DOWN  CHOOSE   LEFT/RIGHT  CHANGE   <-  BACK");
        return;
    }
    // T212 D16: every list area's foot reads like the drive list's; what the rail (F1-F8) and the tab strip (the numbers) show is not repeated here.
    // T232: a pad-key row on a tab learns by RETURN, as a hotkey row on a page does (the page's foot above)
    const int tsel = cur().count > 0 ? sel_[area_][tab_] : -1;
    const bool tab_learn = tsel >= 0 && tree_.e[cur().first + tsel].kind == EK_SETTING && hkx_learn_item(c_, tree_.e[cur().first + tsel].index);
    int p = snprintf(out, n, "%s", tab_learn ? "UP/DOWN  CHOOSE   RETURN  LEARN KEY   LEFT/RIGHT  CHANGE   <-  BACK" : "UP/DOWN  CHOOSE   RETURN  DO IT   <-  BACK");
    // the letters of this page's buttons first, then the core's own that this page does not claim, as far as the line holds (about 92 characters)
    for (int i = cur().first; i < cur().first + cur().count && i < tree_.n && p < n - 12; i++) {
        const MenuEntry &e = tree_.e[i];
        char kb[8];
        if (e.kind == EK_NODE && ui_attr(tree_.nodes[e.index].attr, "bkey", kb, sizeof(kb)) && tree_.nodes[e.index].kind == LN_OP) {
            char lab[20];
            int j = 0;
            for (const char *q = e.label; *q && j < 15; q++) {                // the button's own words: what the letter does on this page
                lab[j++] = (*q >= 'a' && *q <= 'z') ? (char)(*q - 32) : *q;
            }
            lab[j] = 0;
            p += snprintf(out + p, n - p, "  %c %s", kb[0], lab);
        }
    }
    for (int i = 0; i < tree_.n && p < n - 12 && p < 84; i++) {      // the letters of this core
        const MenuEntry &e = tree_.e[i];
        char kb[8];
        if (e.kind == EK_NODE && ui_attr(tree_.nodes[e.index].attr, "key", kb, sizeof(kb))) {
            bool claimed = false;
            for (int j2 = cur().first; j2 < cur().first + cur().count && j2 < tree_.n; j2++) {
                char bk[8];
                if (tree_.e[j2].kind == EK_NODE && ui_attr(tree_.nodes[tree_.e[j2].index].attr, "bkey", bk, sizeof(bk)) && bk[0] == kb[0]) {
                    claimed = true;
                }
            }
            if (claimed) {
                continue;
            }
            char lab[12];
            int j = 0;
            const char *w = e.label;
            if (!strncasecmp(w, "Open ", 5)) {
                w += 5;
            }
            for (const char *q = w; *q && *q != ' ' && j < 9; q++) {
                lab[j++] = (*q >= 'a' && *q <= 'z') ? (char)(*q - 32) : *q;
            }
            lab[j] = 0;
            p += snprintf(out + p, n - p, "  %c %s", kb[0], lab);
        }
    }
    for (int i = 0; c_->merge && i < c_->merge->nkeys_all() && p < n - 12; i++) {      // T262 P6: a row of the core's key table (and of the libraries') that names itself ("legend"), for the tab that is shown
        const CoreKey &r = c_->merge->key_at(i);
        char kn[12];
        if (!r.legend || r.row.lo < 0 || r.row.lo != r.row.hi || (r.layout ? !layout_is(r.layout) : strcmp(tab_id(), r.node)) || (r.row.when && !when_holds(c_, r.row.when)) ||
            !legend_key_name(r.row.lo, kn, sizeof(kn))) {
            continue;
        }
        char lab[24];
        int j = 0;
        for (const char *q = r.legend; *q && j < (int)sizeof(lab) - 1; q++) {
            lab[j++] = (*q >= 'a' && *q <= 'z') ? (char)(*q - 32) : *q;
        }
        lab[j] = 0;
        p += snprintf(out + p, n - p, "  %s %s", kn, lab);
    }
}

// ---- the screens of an application (T104.3 D0, apphost.cc) ---------------------------------------------------------------------------------
// The tab's layout parameter named `key` as a state value's text ("lock", "follow": the value is a state, with or without the @), else "".
bool MenuCtl::tab_spec(const char *key, char *out, int n) const
{
    char spec[96];
    out[0] = 0;
    if (!layout_param(key, spec, sizeof(spec))) {
        return false;
    }
    char at[100];
    snprintf(at, sizeof(at), "%s%s", spec[0] == '@' ? "" : "@", spec);
    spec_text(at, out, n);
    return out[0] != 0;
}

// Does the application let the screens close now? Else the reason (the tab's `lock` state holds it).
bool MenuCtl::locked(char *why, int n) const
{
    return app_mode_ && tab_spec("lock", why, n);
}

bool MenuCtl::tab_is_hidden(int area, int tab) const
{
    if (area < 0 || area >= tree_.nareas || tab < 0 || tab >= tree_.a[area].ntabs) {
        return false;
    }
    if (tree_.a[area].tabs[tab].page) {                                 // T187 D2: a page a row opens
        return true;
    }
    const char *l = tree_.a[area].tabs[tab].layout;
    const char *w = l ? strchr(l, ';') : 0;
    return (w && ui_attr(w + 1, "hidden")) || tab_off(area, tab);
}

// T262 P3: a tab with the layout parameter `show = @state` is on the strip only while that state has a value. Its number stays its own (a digit never means another tab); while it is off the
// digit does nothing and the strip leaves it out.
bool MenuCtl::tab_off(int area, int tab) const
{
    if (area < 0 || area >= tree_.nareas || tab < 0 || tab >= tree_.a[area].ntabs) {
        return false;
    }
    const char *l = tree_.a[area].tabs[tab].layout;
    const char *w = l ? strchr(l, ';') : 0;
    char spec[64], v[8];
    if (!w || !ui_attr(w + 1, "show", spec, sizeof(spec))) {
        return false;
    }
    spec_text(spec, v, sizeof(v));
    return !v[0];
}

// The first tab of the area that is not hidden (T262 P3); 0 when there is none.
int MenuCtl::first_shown_tab(int area) const
{
    for (int b = 0; area >= 0 && area < tree_.nareas && b < tree_.a[area].ntabs; b++) {
        if (!tab_is_hidden(area, b)) {
            return b;
        }
    }
    return 0;
}

bool MenuCtl::goto_tab_id(const char *id)
{
    for (int b = 0; b < tree_.a[area_].ntabs; b++) {
        if (tree_.a[area_].tabs[b].id && !strcmp(tree_.a[area_].tabs[b].id, id)) {
            if (b != tab_) {
                go(area_, b);
            }
            return true;
        }
    }
    return false;
}

// The first tab's `follow`: a state value whose text is the id of the tab the application wants shown ("progress", "result#2" - what follows # only makes
// the value new). A value that changed moves the screens there.
bool MenuCtl::follow_tick()
{
    if (!app_mode_ || tree_.nareas < 1 || tree_.a[0].ntabs < 1) {
        return false;
    }
    const char *l = tree_.a[0].tabs[0].layout;
    const char *w = l ? strchr(l, ';') : 0;
    char spec[96], v[40];
    if (!w || !ui_attr(w + 1, "follow", spec, sizeof(spec))) {
        return false;
    }
    char at[100];
    snprintf(at, sizeof(at), "%s%s", spec[0] == '@' ? "" : "@", spec);
    spec_text(at, v, sizeof(v));
    if (!v[0] || !strcmp(v, follow_last_)) {
        return false;
    }
    snprintf(follow_last_, sizeof(follow_last_), "%s", v);
    char *hash = strchr(v, '#');
    if (hash) {
        *hash = 0;
    }
    if (!strcmp(v, "close")) {                                         // the application asks for its screens to be closed (the monitor's `x`)
        close_req_ = true;
        return true;
    }
    return goto_tab_id(v);
}

// The operation the open tab names as `enter`: the application is told its screen is shown (it initialises the tool behind it, once).
void MenuCtl::app_start()
{
    char eop[48];
    if (text_screen() && layout_param("grid", eop, sizeof(eop))) {   // T324 D8: the application's grid starts what it needs
        menu_grid_enter(eop);
    }
    if (app_mode_ && layout_param("enter", eop, sizeof(eop))) {
        OpResult r;
        m_call(c_, eop, 0, 0, &r);
    }
}

// The node of the open tab whose ui `key` is this function key ("F3"): runs it, or says why it cannot.
MenuCtl::Result MenuCtl::fkey_node(const char *name)
{
    for (int i = 0; i < cur().count; i++) {
        const MenuEntry &e = tree_.e[cur().first + i];
        if (e.kind != EK_NODE) {
            continue;
        }
        const MenuNode &n = tree_.nodes[e.index];
        char kb[8];
        if (!ui_attr(n.attr, "key", kb, sizeof(kb)) || strcasecmp(kb, name)) {
            continue;
        }
        char why[120];
        if (ui_attr(n.attr, "off", why, sizeof(why))) {
            set_status(why, false);
            return R_REDRAW;
        }
        if (n.kind == LN_OP && !node_ready(n)) {
            set_status(ui_attr(n.attr, "why", why, sizeof(why)) ? why : "Not available now", false);
            return R_REDRAW;
        }
        return run_node(n, e.label);
    }
    return R_NONE;
}

// ---- the screens -------------------------------------------------------------------------------------------------------------------------
bool MenuCtl::text_screen() const
{
    char gn[40];
    return app_mode_ && (!busy_ || job_files_) && !entry_ && !pick_ && !fm_.view && layout_is("terminal") && layout_param("grid", gn, sizeof(gn));
}

// A file job of the application's text screen: the screen stays and keeps its keys (KS_APP_TERM), RUN/STOP cancels through the application. The menu steps the job as before.
bool MenuCtl::job_over_text() const
{
    return busy_ && job_files_ && app_mode_ && layout_is("terminal");
}

const char *MenuCtl::ask_over_text() const
{
    char gn[40];
    return remote_q_ && app_mode_ && layout_is("terminal") && layout_param("grid", gn, sizeof(gn)) ? confirm_q_ : 0;
}

bool MenuCtl::over_text() const { return ask_over_text() || (job_over_text() && text_screen()); }

bool MenuCtl::grid_tick()
{
    char gn[40];
    return text_screen() && layout_param("grid", gn, sizeof(gn)) && menu_grid_tick(gn);
}

bool MenuCtl::screen() const
{
    if (fm_.view) {
        return true;
    }
    return cur().layout && cur().layout[0] && !busy_page() && !pick_ && !entry_;
}

const char *MenuCtl::core_title() const
{
    return c_->desc->short_title ? c_->desc->short_title : c_->desc->cor_name;
}

bool MenuCtl::layout_is(const char *name) const
{
    char n[24];
    ui_name(cur().layout, n, sizeof(n));
    return !strcmp(n, name);
}

bool MenuCtl::layout_param(const char *key, char *out, int n) const
{
    const char *w = cur().layout ? strchr(cur().layout, ';') : 0;       // the first word is the layout's name
    return w && ui_attr(w + 1, key, out, n);
}

bool MenuCtl::resolve_spec(const char *spec, int *ra, int *rt) const
{
    char area[8];
    const char *slash = strchr(spec, '/');
    size_t al = slash ? (size_t)(slash - spec) : strlen(spec);
    if (al == 0 || al >= sizeof(area)) {
        return false;
    }
    memcpy(area, spec, al);
    area[al] = 0;
    for (int a = 0; a < tree_.nareas; a++) {
        if (strcmp(tree_.a[a].key, area)) {
            continue;
        }
        int t = 0;
        for (int b = 0; slash && b < tree_.a[a].ntabs; b++) {
            if (tree_.a[a].tabs[b].id && !strcmp(tree_.a[a].tabs[b].id, slash + 1)) {
                t = b;
            }
        }
        *ra = a;
        *rt = t;
        return true;
    }
    return false;                                                         // an area this core does not have
}

bool MenuCtl::goto_spec(const char *spec)
{
    int a, t;
    if (!resolve_spec(spec, &a, &t)) {
        return false;
    }
    find_close();                                                         // T192.4: the place the caller names is shown, not the search over it
    go(a, t);
    if (is_browser()) {
        fm_.apply_pending();                                              // T256 D13: the Library opens where an operation asked (lib.show) when a goto brings the menu to it
    }
    return true;
}

// T256 D13 (review): a goto from a library with the menu closed only files the open intent; open() runs later and starts at Home. So the place waits here and
// open() takes it, as it takes the screen of take_screen(). False: the menu has no such place.
bool MenuCtl::goto_when_open(const char *spec)
{
    if (c_->menu_open) {
        const bool went = goto_spec(spec);
        goto_redraw_ = goto_redraw_ || went;
        return went;
    }
    int a, t;
    if (!resolve_spec(spec, &a, &t) || strlen(spec) >= sizeof(pend_goto_)) {
        return false;
    }
    strcpy(pend_goto_, spec);
    return true;
}

void MenuCtl::say_when_open(const char *s, bool bad)
{
    if (c_->menu_open) {
        set_status(s, bad);
        return;
    }
    snprintf(pend_say_, sizeof(pend_say_), "%s", s);
    pend_say_bad_ = bad;
}

// T228 R1 (the keys help, D12): how the screen of `layout` is opened - "F1 Home > Timewarp..., CTRL + T": the area, the row whose task shows it (menu.screen)
// and the keys of that task's hotkey; a screen that is a tab of its own: its area and tab. False: this core has no such screen.
bool MenuCtl::screen_way(const char *layout, char *out, int n) const
{
    out[0] = 0;
    for (int a = 0; a < tree_.nareas; a++) {
        for (int b = 0; b < tree_.a[a].ntabs; b++) {
            const MenuTab &tb = tree_.a[a].tabs[b];
            char ln[24];
            ui_name(tb.layout, ln, sizeof(ln));
            if (strcmp(ln, layout)) {
                continue;
            }
            char spec[48];
            snprintf(spec, sizeof(spec), "%s/%s", tree_.a[a].key, tb.id ? tb.id : "");
            const CoreDesc *d = c_->desc;
            for (int i = 0; i < d->ntasks; i++) {
                const Task &t = d->tasks[i];
                if (!t.op || strcmp(t.op, "menu.screen") || t.nbind < 1 || !t.bind[0].s || strcmp(t.bind[0].s, spec)) {
                    continue;
                }
                char keys[40];
                hkx_task_keys_text(c_, i, keys, sizeof(keys));
                snprintf(out, n, "%s %s > %s%s%s", tree_.a[a].key, tree_.a[a].name ? tree_.a[a].name : "", t.label, keys[0] ? ", " : "", keys);
                return true;
            }
            snprintf(out, n, "%s %s", tree_.a[a].key, tb.page ? "" : tb.name);
            return true;
        }
    }
    return false;
}

// T228 R1: an operation asked for a screen (menu.screen: a row of Home, or a hotkey while the core ran and the menu opened for it). The request is taken
// once; a screen this core does not have leaves the menu where it is.
bool MenuCtl::take_screen()
{
    if (!c_->want_screen[0]) {
        return false;
    }
    char spec[sizeof(c_->want_screen)];
    snprintf(spec, sizeof(spec), "%s", c_->want_screen);
    c_->want_screen[0] = 0;
    const bool went = goto_spec(spec);
    const bool browsing = went && is_browser() && !search_tab();      // only the browser's folder read takes want_dir and want_name
    if (c_->lib.want_sheet) {                                        // T262 D4 finding 12: browse_sheet: RETURN on the file the cursor was put on opens its action sheet
        c_->lib.want_sheet = false;
        if (browsing && fm_.placed && fm_.sel < fm_.nlist && !fm_.list[fm_.sel].dir) {
            activate(false, false);
        }
    }
    if (!browsing) {                                                 // browse_at that went nowhere (no such screen, or a later goto_screen replaced it): the next Browse entry must not apply it
        c_->lib.want_dir[0] = 0;
        c_->lib.want_name[0] = 0;
    }
    return went;
}

// T305 S3: the key of a system action (hotkeys.cc hk_sys_ask) asked the question of its fixed row: the menu goes to the row (F8 System > Actions) and runs it as
// RETURN on it does - the row's question comes up and nothing runs before RETURN. The request is taken once; a core whose menu has no such row stays where it is.
bool MenuCtl::take_ask()
{
    const int kind = c_->want_ask;
    c_->want_ask = 0;
    if (!kind) {
        return false;
    }
    for (int a = 0; a < tree_.nareas; a++) {
        for (int b = 0; b < tree_.a[a].ntabs; b++) {
            const MenuTab &tb = tree_.a[a].tabs[b];
            for (int i = 0; i < tb.count; i++) {
                const MenuEntry &e = tree_.e[tb.first + i];
                if ((int)e.kind != kind) {
                    continue;
                }
                find_close();
                go(a, b);
                if (area_ != a || tab_ != b) {
                    return false;                                            // the tab is not a place to be now (tab_off)
                }
                sel_[area_][tab_] = i;
                settle();
                run_fixed(e);
                return true;
            }
        }
    }
    return false;
}

// The text a node's `sub` or `chip` key names: "@state.name" (a state value), "@info.Line" (an application information line), "link.Line" (ONLINE when
// the line holds something that is not NET_NONE_TEXT, else OFFLINE) or plain text. "|text" at the end is what stands when the value is empty.
void MenuCtl::spec_text(const char *spec, char *out, int n) const
{
    out[0] = 0;
    if (!spec || !spec[0]) {
        return;
    }
    if (!strcmp(spec, "@session")) {                                       // what the machine is doing: running, or waiting for a program
        snprintf(out, n, "%s", session_word(false));
        return;
    }
    char head[192], fallback[48];
    fallback[0] = 0;
    const char *bar = strchr(spec, '|');
    size_t hl = bar ? (size_t)(bar - spec) : strlen(spec);
    if (hl >= sizeof(head)) {
        hl = sizeof(head) - 1;
    }
    memcpy(head, spec, hl);
    head[hl] = 0;
    if (bar) {
        snprintf(fallback, sizeof(fallback), "%s", bar + 1);
    }
    auto info = [&](const char *line, char *dst, int dn) {
        dst[0] = 0;
        for (int i = 0; menu_info_labels[i]; i++) {
            if (!strcasecmp(menu_info_labels[i], line)) {
                h_->info(i, dst, dn);
            }
        }
    };
    if (head[0] == '@' && !strncmp(head, "@set.", 5)) {                    // a setting's value in words ("@set.CPU Speed"); a text setting gives its text
        int ix = c_->settings ? c_->settings->find(head + 5) : -1;
        if (ix >= 0) {
            snprintf(out, n, "%s", c_->desc->settings[ix].kind ? c_->settings->text(ix) : c_->settings->label(ix));
        }
    } else if (head[0] == '@' && !strncmp(head, "@info.", 6)) {
        info(head + 6, out, n);
    } else if (head[0] == '@') {
        const char *w = ops_state(c_, head + 1);
        snprintf(out, n, "%s", w ? w : "");
    } else if (!strncmp(head, "link.", 5)) {
        char v[64];
        info(head + 5, v, sizeof(v));
        snprintf(out, n, "%s", menu_link_online(v) ? "online" : "offline");
    } else {
        snprintf(out, n, "%s", head);
    }
    if (!out[0] && fallback[0]) {
        snprintf(out, n, "%s", fallback);
    }
}

const char *MenuCtl::hint() const
{
    static char why[120];
    if (!screen() || is_browser() || cur().count == 0) {
        return 0;
    }
    const MenuEntry &e = tree_.e[cur().first + sel_[area_][tab_]];
    if (e.kind != EK_NODE) {
        return 0;
    }
    const MenuNode &n = tree_.nodes[e.index];
    if (ui_attr(n.attr, "off", why, sizeof(why))) {
        return why;
    }
    if (n.kind == LN_OP && !node_ready(n)) {
        return ui_attr(n.attr, "why", why, sizeof(why)) ? why : "Not available now";
    }
    return 0;
}

const char *MenuCtl::dialog(char *text, int n) const
{
    text[0] = 0;
    if (fm_.view) {
        snprintf(text, n, "%s", fm_.view_path);
        return "viewer";
    }
    if (busy_ && !remote_q_) {
        snprintf(text, n, "%s", status_);
        return "busy";
    }
    if (pick_) {
        PickRow pr;
        pr.label[0] = 0;
        if (pick_dyn_) {
            pl_row_at(pick_sel_, &pr);
        }
        snprintf(text, n, "%s", pick_modes_ ? pm_.row[pick_sel_].name : pick_sets_ ? sets_[pick_sel_] : pick_dyn_ ? pr.label : pick_form_ ? "Search" : pick_path_);
        return "pick";
    }
    if (entry_) {
        if (learn_ >= 0) {
            snprintf(text, n, "%s", c_->desc->settings[learn_].label);
            return "learn";
        }
        if (confirm_node_ || confirm_task_ || remote_q_ || flow_q_) {
            snprintf(text, n, "%s", confirm_q_);
            return "confirm";
        }
        if (ask_node_) {
            snprintf(text, n, "%s: %s", ask_q_, entry_le_.buf);
            return "ask";
        }
        if (prompt_) {
            snprintf(text, n, "%s: %s", prompt_q_, prompt_secret_ ? "" : entry_le_.buf);      // a secret is not told over the state query
            return "ask";
        }
        if (entry_text_mode_) {
            snprintf(text, n, "%s", entry_secret() ? "" : entry_le_.buf);
            return "text";
        }
        snprintf(text, n, "%s", entry_digits_);
        return "address";
    }
    if (chooser_) {
        snprintf(text, n, "%s", chooser_file_);
        return "sheet";
    }
    return "none";
}

static bool is_switch(const Setting &s)
{
    static const char *const on[] = { "enabled", "on", "yes", "true" };
    static const char *const off[] = { "disabled", "off", "no", "false" };
    if (s.nvalues != 2) {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        if (!strcasecmp(s.values[0], off[i]) && !strcasecmp(s.values[1], on[i])) {
            return true;
        }
    }
    return false;
}

static int tone_of(const char *name)
{
    static const char *const t[] = { "muted", "cyan", "violet", "amber", "coral" };
    for (int i = 0; i < 5; i++) {
        if (name && !strcmp(name, t[i])) {
            return i;
        }
    }
    return -1;
}


// T170 D9, D11 (SDK): every state named `hw.*` that has a value is a piece of hardware the machine runs beside the core ("1571"), in registration order.
int MenuCtl::hw_tags(char (*out)[12], int max) const
{
    const OpRegistry *r = ops_of(c_);
    int k = 0;
    for (int i = 0; i < r->nstates() && k < max; i++) {
        const StateDef *d = r->state_at(i);
        if (strncmp(d->name, "hw.", 3)) {
            continue;
        }
        const char *w = ops_state(c_, d->name);
        if (w && *w) {
            snprintf(out[k++], sizeof(out[0]), "%s", w);
        }
    }
    return k;
}

void MenuCtl::item(int i, Item *it)
{
    memset(it, 0, sizeof(*it));
    it->tone = -1;
    it->enabled = true;
    char left[120], right[120], sub[120];
    bool active = true;
    row(i, left, sizeof(left), right, sizeof(right), &active, sub, sizeof(sub));
    snprintf(it->title, sizeof(it->title), "%s", left);
    if (is_browser() || cur().count == 0 || i < 0 || i >= cur().count) {
        snprintf(it->sub, sizeof(it->sub), "%s", sub);
        snprintf(it->value, sizeof(it->value), "%s", right);
        return;
    }
    const MenuEntry &e = tree_.e[cur().first + i];
    switch (e.kind) {
    case EK_MEDIA: {
        it->kind = IK_MEDIA;
        const char *w = slot_text(c_, c_->desc->media[e.index]);
        snprintf(it->value, sizeof(it->value), "%s", w ? w : (c_->desc->media[e.index].eject_op ? "No image" : "Nothing loaded"));        // T209 S2: the mounted file is the row's value
        snprintf(it->chip, sizeof(it->chip), "%s", !w ? "empty" : (c_->desc->media[e.index].eject_op ? "mounted" : "loaded"));            // the word only colours the row's dot (tone_of)
        it->enabled = active;
        break;
    }
    case EK_SETTING: {
        const Setting &s = c_->desc->settings[e.index];
        it->kind = IK_SETTING;
        snprintf(it->sub, sizeof(it->sub), "%s", sub);
        snprintf(it->value, sizeof(it->value), "%s", right);
        it->reset = row_reset(i);
        it->dirty = c_->settings && c_->settings->item_held(e.index);
        it->toggle = !s.kind && is_switch(s) && !setting_lock(s);
        it->on = it->toggle && c_->settings->value(e.index) == 1;
        snprintf(it->group, sizeof(it->group), "%s", s.group ? s.group : "");
        it->hidden = s.show_state && !cond_holds(s.show_state, node_state_text, c_);       // a row of a feature that is off is not listed
        if (rom_choice_is(s) && rx_note(c_->desc, s)[0]) {
            it->tone = 3;                                                  // T311 D3: amber, the chosen file was not used
        }
        break;
    }
    case EK_TASK: {
        const Task &t = c_->desc->tasks[e.index];
        it->kind = IK_TASK;
        snprintf(it->sub, sizeof(it->sub), "%s", t.ask ? t.ask : "");
        snprintf(it->chip, sizeof(it->chip), "%s", t.ask ? (t.pick_dir ? "folder" : "name") : "");
        it->tone = 0;
        it->hidden = task_off(c_, e.index);
        break;
    }
    case EK_HEADING:                                                  // T187 S1: a heading names a block; it takes no focus
        it->kind = IK_HEADING;
        it->enabled = false;
        break;
    case EK_INFO:
        it->kind = IK_INFO;
        char warn[120];
        if (e.index == 4 && rx_warning(c_->desc, warn, sizeof(warn))) {
            it->tone = 3;                                              // T311 D3: amber
        }
        snprintf(it->value, sizeof(it->value), "%s", right);
        it->enabled = false;
        break;
    case EK_NODE: {
        const MenuNode &n = tree_.nodes[e.index];
        char buf[160];
        it->kind = n.kind == LN_STATE ? IK_ROW : n.kind == LN_GROUP ? IK_HEADING : IK_BUTTON;
        snprintf(it->slot, sizeof(it->slot), "%s", n.group ? n.group : "");
        it->primary = ui_attr(n.attr, "primary");
        it->link = ui_attr(n.attr, "link");
        if (ui_attr(n.attr, "tone", buf, sizeof(buf))) {
            it->tone = tone_of(buf);
        }
        if (ui_attr(n.attr, "label", buf, sizeof(buf))) {                 // the label is a state's text ("Pause" / "Resume")
            char t[80];
            spec_text(buf, t, sizeof(t));
            if (t[0]) {
                snprintf(it->title, sizeof(it->title), "%s", t);
            }
        }
        if (ui_attr(n.attr, "bkey", buf, sizeof(buf)) && buf[0] && n.kind == LN_OP) {                   // the button's letter: a keycap before the label, like the tab numbers
            it->bkey = buf[0];
        }
        if (ui_attr(n.attr, "key", buf, sizeof(buf)) && buf[0] && !ui_attr(n.attr, "nokey") && !(buf[0] == 'F' && buf[1] >= '1' && buf[1] <= '8')) {          // the node's letter, boxed at the row's right edge (the one way a hotkey is shown)
            snprintf(it->chip, sizeof(it->chip), "[%c]", buf[0]);
        }
        if (ui_attr(n.attr, "hide", buf, sizeof(buf))) {                  // not shown while the state has a value
            char t[16];
            spec_text(buf, t, sizeof(t));
            it->hidden = t[0] != 0;
        }
        if (n.kind == LN_STATE) {                                         // a state line: a label and its value; with a `sub` or `chip` it is a display row
            it->kind = (ui_attr(n.attr, "chip") || ui_attr(n.attr, "off")) ? IK_ROW : IK_VALUE;
            it->enabled = false;
            if (n.state) {
                const char *w = ops_state(c_, n.state);
                snprintf(it->value, sizeof(it->value), "%s", w ? w : "Not set");
            }
        }
        if (ui_attr(n.attr, "sub", buf, sizeof(buf))) {
            spec_text(buf, it->sub, sizeof(it->sub));
            if (it->kind == IK_VALUE) {
                snprintf(it->value, sizeof(it->value), "%s", it->sub);
                it->sub[0] = 0;
            }
        }
        if (ui_attr(n.attr, "chip", buf, sizeof(buf))) {
            spec_text(buf, it->chip, sizeof(it->chip));
        }
        if (ui_attr(n.attr, "none", buf, sizeof(buf))) {                   // a medium slot that is empty: "none", greyed
            char t[8];
            spec_text(buf, t, sizeof(t));
            if (!t[0]) {
                it->dim = true;
                char em[40];
                snprintf(it->value, sizeof(it->value), "%s", ui_attr(n.attr, "empty", em, sizeof(em)) ? em : "none");
                it->chip[0] = 0;                                              // nothing to eject or remove: no hotkey shown
            }
        }
        if (ui_attr(n.attr, "off", buf, sizeof(buf))) {                   // greyed, with its reason
            it->dim = true;
            if (n.kind == LN_OP) {
                it->enabled = false;
            }
            snprintf(it->sub, sizeof(it->sub), "%s", buf);
        } else if (n.kind == LN_OP && !node_ready(n)) {
            it->dim = true;
            it->enabled = false;
            if (!ui_attr(n.attr, "why", it->sub, sizeof(it->sub))) {
                snprintf(it->sub, sizeof(it->sub), "Not available now");
            }
        }
        if (n.kind == LN_LIST) {                                           // T262 P1: a button that opens the node's rows; its chip is how many there are
            const int cnt = picklist_count_rows(n.state ? ops_state(c_, n.state) : 0);
            char em[40];
            if (cnt) {
                snprintf(it->chip, sizeof(it->chip), "%d", cnt);
            } else {
                snprintf(it->chip, sizeof(it->chip), "%s", ui_attr(n.attr, "empty", em, sizeof(em)) ? em : "none yet");
            }
            if (!node_ready(n)) {
                it->dim = true;
                it->enabled = false;
                if (!ui_attr(n.attr, "why", it->sub, sizeof(it->sub))) {
                    snprintf(it->sub, sizeof(it->sub), "Not available now");
                }
            }
        }
        if (n.kind == LN_GROUP) {
            it->enabled = false;
        }
        break;
    }
    default:
        it->kind = IK_FIXED;
        break;
    }
    if (busy_ && job_screen_ && cur().first + i == job_entry_) {      // T262 D4: the screen stays while the node's job runs; its row says what the job is doing (and the percentage once it reports one)
        char l2[120], r2[40];
        l2[0] = r2[0] = 0;
        job_text(l2, sizeof(l2), r2, sizeof(r2), 0, 0);
        snprintf(it->title, sizeof(it->title), "%s%s%s", l2, r2[0] ? "  " : "", r2);
        it->enabled = true;
        it->dim = false;
    }
    item_ident(e, it);
}

// What an item is, not where it stands (T192.1-S4): the id of the intents is made from this text.
void MenuCtl::item_ident(const MenuEntry &e, Item *it) const
{
    char *o = it->ident;
    int cap = (int)sizeof(it->ident);
    switch (e.kind) {
    case EK_SETTING: snprintf(o, cap, "set:%s", c_->desc->settings[e.index].key); break;
    case EK_TASK: snprintf(o, cap, "task:%s", c_->desc->tasks[e.index].label); break;
    case EK_MEDIA: snprintf(o, cap, "media:%s", c_->desc->media[e.index].state ? c_->desc->media[e.index].state : it->title); break;
    case EK_INFO: snprintf(o, cap, "info:%s", it->title); break;
    case EK_NODE: {
        const MenuNode &n = tree_.nodes[e.index];
        int p = snprintf(o, cap, "node:%s", n.op ? n.op : n.state ? n.state : "");
        for (int b = 0; b < n.nbind && p < cap - 1; b++) {                // a button per slot: mount D1 / mount D2 share the operation, not the argument
            p += snprintf(o + p, cap - p, ":%s", n.bind[b].kind == BIND_STR ? (n.bind[b].s ? n.bind[b].s : "") : n.bind[b].kind == BIND_INT ? "n" : "");
            if (n.bind[b].kind == BIND_INT && p < cap - 1) p += snprintf(o + p, cap - p, "%d", (int)n.bind[b].i);
        }
        if (!n.op && !n.state && p < cap - 1) snprintf(o + p, cap - p, ":%s", it->title);
        break;
    }
    default: snprintf(o, cap, "fixed:%d:%s", (int)e.kind, it->title); break;
    }
}

// ---- T192.1 MVP: the entry points the intents use ---------------------------------------------------------------------------------------------
void (*MenuCtl::entry_hook)(const char *text) = 0;

// The cursor of the open list to row i, by the steps the cursor keys take (move() skips the rows that take no focus). False when it does not land on i.
bool MenuCtl::select_index(int i)
{
    int n = rows();
    if (i < 0 || i >= n || (entry_ && !pick_)) {
        return false;
    }
    if (pick_) {                                                     // T377: a picker has its own cursor, and move() is the list's under it
        if (i != selected()) {
            if (entry_) {
                return false;
            }
            pick_sel_ = i;
        }
        return true;
    }
    int guard = n + 2;
    while (selected() != i && guard-- > 0) {
        int was = selected();
        move(i > was ? 1 : -1);
        if (selected() == was) {
            break;
        }
    }
    return selected() == i;
}

void MenuCtl::remote_ask(const char *question, bool all)
{
    remote_all_ = all;
    entry_ = true;
    entry_text_mode_ = true;
    entry_task_ = 0;
    entry_set_ = -1;
    ask_node_ = 0;
    prompt_ = false;
    confirm_node_ = 0;
    confirm_task_ = 0;
    remote_q_ = true;
    remote_ans_ = -1;
    remote_guard_.open(c_->io->now_ms());
    snprintf(confirm_q_, sizeof(confirm_q_), "%s", question);
    set_status("RETURN confirms, <- cancels", false);
}

bool MenuCtl::remote_local_key(int k)
{
    if (!remote_q_) {
        return true;
    }
    if (k == KEY_RETURN || (remote_all_ && (k == 'a' || k == 'A'))) {
        return remote_guard_.counts(c_->io->now_ms());
    }
    switch (k) {                                                      // the keys that answer no (text_key)
    case KEY_ESCAPE: case KEY_F1: case KEY_F2: case KEY_F3: case KEY_F4: case KEY_F5: case KEY_F6: case KEY_F7: case KEY_F8:
    case KEY_BREAK: case KEY_F10: case KEY_SCRLOCK: case KEY_MENU:
        break;
    default:
        remote_guard_.open(c_->io->now_ms());                         // no answer: the person is typing
    }
    return true;
}

int MenuCtl::take_remote_answer()
{
    int a = remote_ans_;
    remote_ans_ = -1;
    return a;
}

void MenuCtl::remote_close()
{
    if (remote_q_) {
        remote_q_ = false;
        entry_ = false;
    }
}

int MenuCtl::asks(char *text, int n)
{
    if (busy_ || remote_q_ || find_.open || fm_.view || wizard()) {
        return 0;
    }
    if (pick_) {
        snprintf(text, n, "%s", pl_title_);
        return pick_dyn_ && pl_mode_ != PL_LIST && !pick_new_ && !(pick_form_ && sf_edit_ >= 0) ? 3 : 0;
    }
    if (!entry_ || !entry_text_mode_ || learn_ >= 0 || search_edit_ || confirm_node_ || confirm_task_ || flow_q_) {
        return 0;
    }
    char right[100];
    bool act;
    row(0, text, n, right, sizeof(right), &act);
    return entry_secret() ? 2 : 1;
}

bool MenuCtl::replace_text(const char *text)
{
    if (!entry_ || !entry_text_mode_ || confirm_node_ || confirm_task_ || flow_q_ || remote_q_) {
        return false;
    }
    entry_load(text, LE_MAX);
    return true;
}







static const char *node_state_text(void *user, const char *name)
{
    return ops_state((CoreCtx *)user, name);
}

// A node works while its condition holds (contrib.h cond_holds); a row whose condition fails is shown and cannot be activated.
bool MenuCtl::node_ready(const MenuNode &n) const
{
    return cond_holds(n.when_state, node_state_text, c_);
}

// ---- the key table's executor (menuintent.h, menukeytab.cc) ---------------------------------------------------------------------------------------------
// Is the state a table row waits for there: a state name that has text, or "!name" while it has none.
static bool when_holds(void *user, const char *name)
{
    CoreCtx *c = (CoreCtx *)user;
    bool neg = name[0] == '!';
    const char *w = ops_state(c, neg ? name + 1 : name);
    return neg ? !(w && *w) : (w && *w);
}

// The stages of the old key(): each is live while the controller's state says so, tested in this order.
bool MenuCtl::stage_on(int stage) const
{
    switch (stage) {
    case KS_WIZARD: return wizard() != 0;
    case KS_ALIAS: return !(layout_is("terminal") && (!busy_ || job_over_text()) && !entry_ && !pick_);
    case KS_VIEWER: return fm_.view;
    case KS_SEARCH_IDLE: return is_browser() && search_tab() && !entry_ && !busy_ && !pick_ && !chooser_ && (!fm_.vmode || fm_.nlist == 0);
    case KS_SHEET: return chooser_ && !entry_ && !pick_ && !busy_;
    case KS_APP: return app_mode_ && (!busy_ || job_over_text()) && !entry_ && !pick_ && !chooser_;
    case KS_APP_TERM: return layout_is("terminal") && app_mode_ && (!busy_ || job_over_text()) && !entry_ && !pick_;
    case KS_CORE: return c_->merge && c_->merge->nkeys_all() > 0 && !app_mode_ && !busy_ && !entry_ && !pick_;      // the rows of the core's record say which tab they are for (core_row_next)
    case KS_FIND: return find_.open;
    case KS_TOUR: return tour_ != 0;
    case KS_BUSY: return busy_ && !remote_q_ && !job_over_text();
    case KS_PICK: return pick_ && !(pick_form_ && sf_edit_ >= 0) && !pick_new_;          // the form's own text being typed is the entry's, and so is the name of a new folder
    case KS_ENTRY: return entry_;
    case KS_PAGING: return !app_mode_ && (is_browser() && !chooser_ ? !fm_.seek_on : paged_);       // T296: a list longer than its window (the screen says so: note_paged) pages with + and -; the volume there is SHIFT only
    case KS_VOLUME: return !app_mode_;
    default: return true;
    }
}

// The first row of the core's key table (the record's section 18) from `from` on that is for the tab shown, holds this key and whose state holds; -1 when none. A row says where it is
// for: `layout` the layout of the tab (layout_is), `node` the id of the tab.
int MenuCtl::core_row_next(int k, int from) const
{
    const MenuMerge *mm = c_->merge;
    for (int i = mm ? from : 0; mm && i < mm->nkeys_all(); i++) {
        const CoreKey &r = mm->key_at(i);
        if (!(r.row.lo < 0 || (k >= r.row.lo && k <= r.row.hi)) || (r.layout ? !layout_is(r.layout) : strcmp(tab_id(), r.node))) {
            continue;
        }
        if (r.row.when && !when_holds(c_, r.row.when)) {
            continue;
        }
        return i;
    }
    return -1;
}

// A row of the key table by its number in the intent: the rows of menukeytab.cc, then the core's own (descrec.h section 18).
const KeyRow *MenuCtl::row_at(int idx) const
{
    int n;
    const KeyRow *rows = menu_keymap(&n);
    if (idx >= 0 && idx < n) {
        return &rows[idx];
    }
    return idx >= n && c_->merge && idx - n < c_->merge->nkeys_all() ? &c_->merge->key_at(idx - n).row : 0;
}

// The first row, in the first live stage from `stage`, that holds this key (row `from` onwards in that stage). A live stage that swallows and holds no row for the key is an
// intent of its own (MI_SWALLOW with no row). The rows of KS_CORE are numbered after those of menukeytab.cc.
bool MenuCtl::resolve_from(int k, int stage, int from, MenuIntent *out, bool shift) const
{
    int n;
    const KeyRow *rows = menu_keymap(&n);
    for (int s = stage; s < KS_COUNT; s++) {
        if (!stage_on(s) || (s == KS_PAGING && shift && listwin_key(k))) {      // T296 D2: SHIFT with + or - is not a page
            continue;
        }
        int cur = s == stage ? from : 0;
        const KeyRow *r;
        int idx;
        if (s == KS_VOLUME) {
            const int vk = menu_volume_key(k, shift);
            r = vk >= 0 ? menu_keymap_next(s, vk, &cur, when_holds, c_) : 0;
            idx = r ? (int)(r - rows) : -1;
        } else if (s == KS_CORE) {
            int ci = core_row_next(k, cur > n ? cur - n : 0);
            r = ci >= 0 ? &c_->merge->key_at(ci).row : 0;
            idx = n + ci;
        } else {
            r = menu_keymap_next(s, k, &cur, when_holds, c_);
            idx = r ? (int)(r - rows) : -1;
        }
        if (r) {
            out->id = r->intent;
            out->arg = r->arg;
            out->key = k;
            out->stage = (int8_t)s;
            out->row = (int16_t)idx;
            out->shift = shift;
            return true;
        }
        if (menu_stage_swallows(s)) {
            out->id = MI_SWALLOW;
            out->arg = 0;
            out->key = k;
            out->stage = (int8_t)s;
            out->row = -1;
            out->shift = shift;
            return true;
        }
    }
    return false;
}

// Key -> intent, nothing executed: what a producer sends. A key nobody holds is MI_NONE.
MenuIntent MenuCtl::resolve(int k, bool shift) const
{
    MenuIntent in;
    in.id = MI_NONE;
    in.arg = 0;
    in.key = k;
    in.stage = KS_COUNT;
    in.row = -1;
    in.shift = shift;
    resolve_from(k, 0, 0, &in, shift);
    return in;
}

// The intent runs; a row that declines hands the key to the next row, then to the next stage.
MenuCtl::Result MenuCtl::apply(const MenuIntent &in)
{
    Result r = apply_run(in);
    if (r == R_CLOSE) {
        leave();
    }
    // A setting or an operation the key ran may have switched a feature on or off (show_state): the tree is looked at again. A key that only moved the
    // cursor, the page or the tab asks no state of the registry (every show_state and every hide of the whole tree would be asked with each cursor key) -
    // unless the tab or page it went to ran an operation (go(): the application's enter, a screen's start, a page's open), which may have flipped one.
    // What changes outside the menu is seen by the pump's tick (every 2 s) and by open().
    switch (ran_) {
    case MI_NONE: case MI_SWALLOW: case MI_AS: case MI_MOVE: case MI_PAGE: case MI_AREA: case MI_TAB:   // MI_AS: the key it names went through apply() itself
        if (!go_ran_) {
            break;
        }
        // fall through
    default:
        if (!find_.open) {                                              // T192.4: under the open overlay the tree stays as the index was made; the pump's tick looks (and the index follows)
            sync_show();
        }
        go_ran_ = false;
    }
    return r;
}

// T324 D8: RUN/STOP belongs to an application's text screen while one is up.
bool MenuCtl::text_screen_key(int k) const
{
    return k == KEY_BREAK && text_screen();
}

MenuCtl::Result MenuCtl::apply_run(const MenuIntent &in)
{
    MenuIntent cur = in;
    ran_ = MI_NONE;
    go_ran_ = false;
    for (int guard = 0; guard < 64; guard++) {
        if (cur.id == MI_NONE) {
            return R_NONE;
        }
        MenuIntent next;
        if (cur.id == MI_DECLINE && cur.stage == KS_APP_TERM && text_screen_key(cur.key)) {
            cur.id = MI_APP_TERMKEY;                                 // T324 D8: RUN/STOP is the application's on its text screen
        }
        if (cur.id == MI_DECLINE) {                                  // the stage does not hold this key (the monitor's closing keys, the sheet's tab digits): the next stage has it
            if (!resolve_from(cur.key, cur.stage + 1, 0, &next, cur.shift)) {
                return R_NONE;
            }
            cur = next;
            continue;
        }
        bool took = true;
        Result r = run_intent(cur, &took);
        if (took) {
            ran_ = cur.id;
            return r;
        }
        if (cur.row < 0 || !resolve_from(cur.key, cur.stage, cur.row + 1, &next, cur.shift)) {   // an intent that declined: the next row of its stage, then the stages after it
            return R_NONE;
        }
        cur = next;
    }
    return R_NONE;
}

MenuCtl::Result MenuCtl::key(int k)
{
    return apply(resolve_local(k));
}

// The board's own keyboard (key() and the application's key path, uiapp_local_key): the SHIFT is sampled here, where the key is read, and travels in the intent.
MenuIntent MenuCtl::resolve_local(int k)
{
    const bool shift = sample_shift();
    return resolve(k, shift);
}

// SHIFT of the USB keyboard for this key: held now, or held at the press that is not older than the repeat window (a short tap is gone from the report before the menu task reads the key).
bool MenuCtl::sample_shift()
{
    bool ps;
    const uint32_t seq = rawkeys_usb_press(&ps);
    const uint32_t now = c_->io ? c_->io->now_ms() : 0;
    if (seq != press_seq_) {
        press_seq_ = seq;
        press_shift_ = ps;
        press_ms_ = now;
    }
    const bool shift = (rawkeys_usb_mods() & 0x22) != 0 || (press_shift_ && now - press_ms_ < 400);
    press_shift_ = false;                                           // the latch serves the first key after the press only
    return shift;
}

// An intent by its name in the table ("return", "back", "area" 5, "tab" 2, "move" -1): the key the table gives it, resolved where the screen stands now - so "return" while a question is
// up answers the question, as the key does. A name the table does not know is MI_NONE.
MenuIntent MenuCtl::named(const char *name, int arg) const
{
    int id = menu_intent_by_name(name);
    int k = -1;
    if (id == MI_TAB) {
        k = arg >= 1 && arg <= 8 ? '0' + arg : -1;                    // the tab's key is its digit
    } else if (id > 0) {
        k = menu_keymap_key_of(id, arg);
    }
    if (k < 0) {
        MenuIntent none;
        none.id = MI_NONE;
        none.arg = 0;
        none.key = 0;
        none.stage = KS_COUNT;
        none.row = -1;
        none.shift = false;
        return none;
    }
    return resolve(k);
}

MenuCtl::Result MenuCtl::apply_named(const char *name, int arg, bool *known)
{
    MenuIntent in = named(name, arg);
    *known = in.id != MI_NONE;
    return apply(in);
}

// An operation named by a table row, with the arguments its flags ask for. Not taken: the row said an "unsupported" answer leaves the key to the next row.
MenuCtl::Result MenuCtl::run_row_op(const KeyRow &row, int k, bool *took)
{
    OpIn in[1];
    int nin = 0;
    if (row.flags & KF_ARG) {
        in[nin++] = in_int("value", row.arg);
    } else if (row.flags & KF_KEYARG) {
        in[nin++] = in_int("key", k);
    }
    OpResult r;
    int rc = (row.flags & KF_DIRECT) ? m_call_direct(c_, row.op, nin ? in : 0, nin, &r) : m_call(c_, row.op, nin ? in : 0, nin, &r);
    if ((row.flags & KF_UNSUPPORTED_DECLINES) && (rc == OPE_UNSUPPORTED || rc == OPE_NOT_FOUND)) {
        *took = false;
        return R_NONE;
    }
    if (row.flags & KF_DIRECTIVE) {                          // the operation tells the controller what comes next: "close" or "goto SPEC"
        if (!strcmp(r.msg, "close")) {
            return R_CLOSE;
        }
        if (!strncmp(r.msg, "goto ", 5)) {
            goto_spec(r.msg + 5);
        }
        if (rc != 0 && r.msg[0]) {                           // a directive that failed has no directive: its text is the reason, the status line shows it (FW trx_timewarp_ui.cc: C= O says why)
            set_status(r.msg, true);
        }
        return R_REDRAW;
    }
    if (row.flags & (KF_STATUS | KF_STATUS_OK)) {
        set_status(r.msg, (row.flags & KF_STATUS) && rc != 0);
    }
    if ((row.flags & KF_TOAST) && rc == 0) {
        toast(r.msg);
    }
    return (row.flags & KF_CLOSE) ? R_CLOSE : R_REDRAW;
}

MenuCtl::Result MenuCtl::run_intent(const MenuIntent &in, bool *took)
{
    const KeyRow *row = row_at(in.row);
    const int k = in.key;
    *took = true;
    switch (in.id) {
    case MI_DECLINE:
        *took = false;
        return R_NONE;
    case MI_SWALLOW:
        return R_NONE;
    case MI_FIND_OPEN:
        if (!find_can_open()) {
            *took = false;
            return R_NONE;
        }
        find_open_now();
        return find_.open ? R_REDRAW : R_NONE;
    case MI_TOUR_NEXT:
    case MI_TOUR_BACK:
    case MI_TOUR_END:
    case MI_TOUR_KEY:
        return tour_key(in);
    case MI_FIND_KEY:
        switch (find_key(&find_, k)) {
        case FA_CLOSE:
            find_close();
            return R_REDRAW;
        case FA_GO:
            return find_activate();
        case FA_REDRAW:
            find_rev_++;
            return R_REDRAW;
        default:
            return R_NONE;
        }
    case MI_AS: {                                            // another key, from the next stage on
        MenuIntent next;
        if (!resolve_from(in.arg, in.stage + 1, 0, &next, in.shift)) {
            return R_NONE;
        }
        return apply(next);
    }
    case MI_AREA: {
        fm_.view = false;
        int a = menu_area_of_key(&tree_, k);
        if (a < 0) {
            return R_NONE;                                   // an area this core does not have: the key does nothing
        }
        go(a, a == area_ ? tab_ : last_tab_[a]);
        return R_REDRAW;
    }
    case MI_TAB: {
        // No view here takes typed text, so a number is always the tab strip's. The one place the prototype reserves digits for input - a search or path field - does not exist yet,
        // and when it does it has to swallow them before this (NAVIGATION.md, "Universal keys").
        int t = menu_tab_of_number(&tree_, area_, k - '0');
        if (t < 0 || tab_off(area_, t)) {
            return R_NONE;
        }
        go(area_, t);
        return R_REDRAW;
    }
    case MI_MOVE:
        move(in.arg);
        return R_REDRAW;
    case MI_PAGE:
        page(in.arg);
        return R_REDRAW;
    case MI_LEFT:
        if (confirm_node_ || flow_q_) { return R_NONE; }
        if (chooser_) { chooser_ = false; return R_REDRAW; }
        if (on_setting()) return change_setting(-1);
        if (is_browser() && !chooser_) { fm_.parent_dir(); return R_REDRAW; }
        if (screen() && !is_browser()) { return key(in.arg); }              // on a button the cursor-left is "back one level", the buttons are reached with RIGHT and DOWN
        return R_NONE;
    case MI_RIGHT:
        if (on_setting()) return change_setting(1);
        if (!is_browser() && !screen() && cur().count > 0 && tree_.e[cur().first + sel_[area_][tab_]].kind == EK_OPENS) { return activate(); }
        if (is_browser() && !chooser_) { return activate(true); }          // the file's first action, without the list
        if (screen() && !is_browser()) { move(1); return R_REDRAW; }
        return R_NONE;
    case MI_DEL:                                                  // DEL: only in a text; in the seek it takes the last letter back
        if (fm_.seek_on) {
            int l = (int)strlen(fm_.seek);
            if (l) {
                fm_.seek[l - 1] = 0;
            }
            return R_REDRAW;
        }
        return R_NONE;
    case MI_SPACE:
        if (is_browser() && !chooser_) {                            // SPACE marks the file (Gideon's multi-select) and goes on to the next
            if (fm_.sel < fm_.nlist && strcmp(fm_.list[fm_.sel].name, "..") && fm_.list[fm_.sel].name[0] != '[') {
                fm_.marked[fm_.sel] = !fm_.marked[fm_.sel];
                if (fm_.sel + 1 < fm_.nlist) {
                    fm_.sel++;
                }
                fm_.lib_sync();
            }
            return R_REDRAW;
        }
        return activate();
    case MI_RETURN:
        if (fm_.seek_on) { fm_.seek_on = false; set_status("", false); }
        return activate();
    case MI_MARK_ALL:
        if (is_browser()) {
            for (int i = 0; i < fm_.nlist; i++) {
                fm_.marked[i] = strcmp(fm_.list[i].name, "..") && fm_.list[i].name[0] != '[';
            }
            fm_.lib_sync();
            return R_REDRAW;
        }
        return R_NONE;
    case MI_COPY:
    case MI_PASTE:
        if (is_browser() && !chooser_) {
            fm_.lib_sync();
            if (in.id == MI_COPY) {
                fm_.clip(false, 0, false);
                return R_REDRAW;
            }
            return start_job(*FileMgr::task_paste(), "");
        }
        return R_NONE;
    case MI_MARK_NONE:
        if (is_browser()) {
            memset(fm_.marked, 0, sizeof(fm_.marked));
            fm_.lib_sync();
            return R_REDRAW;
        }
        return R_NONE;
    case MI_BACK:
        if (chooser_) { chooser_ = false; return R_REDRAW; }
        if (fm_.seek_on) { fm_.seek_on = false; set_status("", false); return R_REDRAW; }
        {
            // one level up: a folder, a list, the first tab, Home; on Home the menu closes
            if (is_browser() && (screen() || (!busy_ && !pick_ && !entry_))) {     // a browser tab with no layout (a generic core's) goes up a folder like the Library does
                if (fm_.vmode) {
                    fm_.vmode = 0;
                    fm_.load_dir();
                    return R_REDRAW;
                }
                if (fm_.image_ft >= 0 || strcmp(fm_.path, "/")) {                // a folder, and the top of a medium too: up to the media level; at "/" the key leaves the Library
                    fm_.parent_dir();
                    return R_REDRAW;
                }
            }
            if (cur().page && cur().parent >= 0) {                          // T187 D2: a page goes back to the tab whose row opened it; that tab shows the row it had
                go(area_, cur().parent);
                return R_REDRAW;
            }
            if (tab_ != 0) {
                go(area_, 0);
                return R_REDRAW;
            }
            if (area_ != 0) {
                go(0, 0);
                return R_REDRAW;
            }
        }
        if (!closable()) {
            set_status(c_->desc->needs_program, false);
            return R_REDRAW;
        }
        return R_CLOSE;
    case MI_CLOSE:
        if (in.arg == 1 && app_mode_) {                              // the menu button has put the question away; the application stays (T324)
            return R_REDRAW;
        }
        if (!closable()) {
            set_status(c_->desc->needs_program, false);
            return R_REDRAW;
        }
        return R_CLOSE;
    case MI_LEAVE:
        return R_CLOSE;
    case MI_SLASH:
        if (search_tab() && !chooser_) {
            begin_search();
            return R_REDRAW;
        }
        if (is_browser() && !chooser_ && fm_.image_ft < 0) {                  // quick seek: / then the name (? is any character), DEL or RETURN ends it
            fm_.seek_on = true;
            fm_.seek[0] = 0;
            set_status("Seek: type the name, RETURN or <- ends", false);
            return R_REDRAW;
        }
        *took = false;                                       // the next row (MI_CHAR) may take the '/'
        return R_NONE;
    case MI_CHAR:
        if (fm_.seek_on && is_browser() && !chooser_ && k > 0x20 && k < 0x7F) {
            fm_.seek_at = c_->io->now_ms();
            fm_.seek_key(k);
            return R_REDRAW;
        }
        if (k > 0x20 && k < 0x7F && !chooser_) {
            Result hr = hotkey(k);
            if (hr == R_NONE && is_browser() && fm_.image_ft < 0 && !search_tab()) {   // FW's quick search: a letter nothing else holds starts the seek with it
                fm_.seek_key(k);                                       // the letters of one seek follow each other within 1.5 s, as FW's
                return R_REDRAW;
            }
            return hr;
        }
        return R_NONE;
    case MI_SHEET_LETTER: {                                  // a letter of the sheet runs its item
        char u = (char)toupper(k);
        for (int i = 0; i < chooser_n_; i++) {
            if (chooser_acts_[i].key == u) {
                chooser_sel_ = i;
                return start_action(chooser_acts_[i], chooser_file_);
            }
        }
        *took = false;
        return R_NONE;
    }
    case MI_SEARCH_OPEN:
        begin_search_edit();                                         // the idle Search tab: RETURN asks for a name, with a source or without (T262 D4; the form is '/')
        return R_REDRAW;
    case MI_OP:
        return row ? run_row_op(*row, k, took) : R_NONE;
    case MI_CTRL: {                                                  // T228 R21: C= Z / B / K as in every menu of the firmware (machine_hotkeys.h): the row of the menu does what its RETURN does
        for (int i = 0; i < tree_.n; i++) {
            const MenuEntry &e = tree_.e[i];
            if (in.arg == 'Z' && e.kind == EK_RESTART_CORE) {
                return run_fixed(e);
            }
            if (e.kind != EK_NODE) {
                continue;
            }
            const MenuNode &n = tree_.nodes[e.index];
            char kb[8];
            if (!ui_attr(n.attr, "ctrl", kb, sizeof(kb)) || kb[0] != in.arg) {
                continue;
            }
            char why[120];
            if (n.kind == LN_OP && !node_ready(n)) {
                set_status(ui_attr(n.attr, "why", why, sizeof(why)) ? why : "Not available now", false);
                return R_REDRAW;
            }
            return run_node(n, e.label);
        }
        *took = false;
        return R_NONE;
    }
    case MI_VIEW_SCROLL:
        fm_.view_scroll(in.arg);
        return R_REDRAW;
    case MI_VIEW_CLOSE:
        fm_.view = false;
        set_status("", false);
        return R_REDRAW;
    case MI_VIEW_LEAVE:
        fm_.view = false;
        return key(k);
    case MI_WIZ_CANCEL:
    case MI_WIZ_BACK:
    case MI_WIZ_NEXT:
        wizard_key(in.id);
        return R_REDRAW;
    case MI_APP_CLOSE: {
        char why[100];
        if (text_screen_key(k)) {                       // T324 D8: RUN/STOP is the application's there; C= + left arrow, F10 and Scroll Lock close
            *took = false;
            return R_NONE;
        }
        if (locked(why, sizeof(why))) {                              // a step that cannot stop: R/S LOCKED, and the reason stays on the screen
            set_status(why, true);
            return R_REDRAW;
        }
        return R_CLOSE;
    }
    case MI_APP_GRID: {
        char kop[48];
        if (layout_is("terminal") || !layout_is("grid") || !layout_param("keys", kop, sizeof(kop))) {
            *took = false;
            return R_NONE;
        }
        OpIn oi[1] = { in_int("key", k) };                           // a memory view: the cursor keys scroll it (and change the bank), whatever is selected
        OpResult kr;
        m_call(c_, kop, oi, 1, &kr);
        return R_REDRAW;
    }
    case MI_APP_BACK: {                                              // one step out: the tab the screen names (`back`), else the first tab, else the caller
        if (layout_is("terminal")) {
            *took = false;
            return R_NONE;
        }
        char to[40];
        if (layout_param("back", to, sizeof(to)) && goto_tab_id(to)) {
            return R_REDRAW;
        }
        if (tab_ != 0) {
            go(area_, 0);
            return R_REDRAW;
        }
        char why[100];
        if (locked(why, sizeof(why))) {
            set_status(why, true);
            return R_REDRAW;
        }
        return R_CLOSE;
    }
    case MI_APP_FKEY: {                                              // a function key runs the node of the tab that names it (`key = "F3"`)
        if (layout_is("terminal")) {
            *took = false;
            return R_NONE;
        }
        char name[4] = { 'F', (char)('0' + in.arg), 0, 0 };
        Result r = fkey_node(name);
        if (r == R_NONE) {
            *took = false;
        }
        return r;
    }
    case MI_APP_TERMKEY: {                                           // an application's terminal: every key is the application's (T104.3 D5)
        char kop[48];
        if (!layout_param("keys", kop, sizeof(kop))) {
            *took = false;
            return R_NONE;
        }
        OpIn oi[1] = { in_int("key", k) };
        OpResult kr;
        m_call(c_, kop, oi, 1, &kr);
        return R_REDRAW;
    }
    case MI_BUSY_CANCEL:
        c_->job_cancel = true;
        set_status("Cancelling ...", false);
        return R_REDRAW;
    case MI_RAW: {
        Result rr = R_NONE;
        bool t = in.stage == KS_PICK ? pick_key(k, &rr) : entry_key(k, &rr);
        *took = t;
        return rr;
    }
    default:
        *took = false;
        return R_NONE;
    }
}

// ====================================================================================================================================================
// The Library (T104.2 UI): marks, the clipboard's folder, search, quick seek, the viewer
// ====================================================================================================================================================
static const char *base_name_of(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

bool MenuCtl::search_tab() const { return cur().id && !strcmp(cur().id, "search"); }
bool MenuCtl::manage_tab() const { return cur().id && !strcmp(cur().id, "manage"); }




void MenuCtl::begin_search_edit()
{
    entry_ = true;
    entry_text_mode_ = true;
    entry_task_ = 0;
    entry_set_ = -1;
    ask_node_ = 0;
    prompt_ = false;
    confirm_node_ = 0;
    confirm_task_ = 0;
    entry_rename_ = false;
    search_edit_ = true;
    entry_load(fm_.search_q[0] ? fm_.search_q : sf_query_, 38);          // the name the form holds is the name of this search too
    set_status("Type a part of the name; RETURN searches", false);
}



// ---- T262 P5: the one search form of F3 -------------------------------------------------------------------------------------------------------------
typedef char sf_fields_check[(MenuCtl::SF_FIELDS == CONTRIB_SEARCH_FIELDS) ? 1 : -1];
static const OpBind sf_query_bind[] = { B_TEXT("query") };

int MenuCtl::search_sources(int *idx, int max) const
{
    int n = 0;
    for (int i = 0; c_->merge && i < c_->merge->nsrcs && n < max; i++) {
        if (node_ready(c_->merge->srcs[i].n)) {
            idx[n++] = i;
        }
    }
    return n;
}

void MenuCtl::search_source_name(char *out, int n) const
{
    snprintf(out, (size_t)n, "This device");
    if (sf_src_ >= 0 && c_->merge && sf_src_ < c_->merge->nsrcs) {
        ui_attr(c_->merge->srcs[sf_src_].n.attr, "search", out, n);
    }
}

int MenuCtl::search_source_count() const
{
    int idx[CONTRIB_SEARCH_MAX];
    return search_sources(idx, CONTRIB_SEARCH_MAX);
}

// The k-th label of the `fields` of source `src` into out; false when it has no such field.
static bool sf_field_label(const MenuMerge *mm, int src, int k, char *out, int n)
{
    char fl[96];
    if (!mm || src < 0 || src >= mm->nsrcs || !ui_attr(mm->srcs[src].n.attr, "fields", fl, sizeof(fl)) || !fl[0]) {
        return false;
    }
    const char *p = fl;
    for (int i = 0; i < k; i++) {
        p = strchr(p, ',');
        if (!p) {
            return false;
        }
        p++;
    }
    const char *e = strchr(p, ',');
    size_t len = e ? (size_t)(e - p) : strlen(p);                  // the board's printf has no string precision
    if (len > (size_t)n - 1) {
        len = (size_t)n - 1;
    }
    memcpy(out, p, len);
    out[len] = 0;
    return true;
}

int MenuCtl::sf_nfields() const
{
    char l[32];
    int k = 0;
    while (k < SF_FIELDS && sf_field_label(c_->merge, sf_src_, k, l, sizeof(l))) {
        k++;
    }
    return k;
}

int MenuCtl::sf_rows() const
{
    return 2 + (sf_src_ >= 0 ? sf_nfields() : 0) + (sf_kept_ ? 1 : 0) + 1;
}

void MenuCtl::sf_label(int row, char *out, int n) const
{
    if (row == 0) {
        snprintf(out, (size_t)n, "Source");
    } else if (row == 1) {
        snprintf(out, (size_t)n, "Name contains");
    } else if (row == sf_rows() - 1) {
        snprintf(out, (size_t)n, "Search");
    } else if (sf_kept_ && row == sf_rows() - 2) {
        snprintf(out, (size_t)n, "Results");
    } else if (!sf_field_label(c_->merge, sf_src_, row - 2, out, n)) {
        out[0] = 0;
    }
}

const char *MenuCtl::sf_value(int row) const
{
    return row == 1 ? sf_query_ : row >= 2 && row - 2 < SF_FIELDS && !(sf_kept_ && row == sf_rows() - 2) ? sf_field_[row - 2] : "";
}

void MenuCtl::begin_search()
{
    if (search_source_count() > 0) {
        begin_search_form();
    } else {
        begin_search_edit();
    }
}

void MenuCtl::begin_search_form()
{
    pick_ = true;
    pick_form_ = true;
    pick_dyn_ = pick_modes_ = pick_sets_ = false;
    pick_task_ = 0;
    pick_set_ = -1;
    pick_n_ = 0;
    pick_path_[0] = 0;
    pick_sel_ = 0;
    sf_edit_ = -1;
    int idx[CONTRIB_SEARCH_MAX];
    const int n = search_sources(idx, CONTRIB_SEARCH_MAX);
    bool still = sf_src_ < 0;                                       // a source that is not offered any more: This device
    for (int i = 0; i < n; i++) {
        still = still || idx[i] == sf_src_;
    }
    if (!still) {
        sf_src_ = -1;
    }
    if (!sf_query_[0] && fm_.search_q[0]) {
        snprintf(sf_query_, sizeof(sf_query_), "%s", fm_.search_q);
    }
    set_status("RETURN changes the row, \"Search\" runs it, <- cancels", false);
}

void MenuCtl::sf_open_results(int src)
{
    const MergedNode &sn = c_->merge->srcs[src];
    char mo[40];
    if (!ui_attr(sn.n.attr, "more", mo, sizeof(mo))) {
        mo[0] = 0;
    }
    begin_list_view(sn.label, sn.n.state, sn.n.op, mo);
    pl_from_search_ = true;                                         // T262 D4: <- goes back to the form, the results kept
}

void MenuCtl::sf_drop_kept()
{
    if (sf_kept_) {
        picklist_free(&pl_);
        pl_mode_ = PL_OP;
        pl_node_ = 0;
    }
    sf_kept_ = false;
    pl_from_search_ = false;
}

void MenuCtl::sf_back_to_form()
{
    const int was = pick_sel_;
    pick_dyn_ = false;
    pick_form_ = true;
    pick_ = true;
    sf_edit_ = -1;
    sf_kept_ = true;
    pl_from_search_ = false;
    sf_res_sel_ = was;
    pick_sel_ = sf_rows() - 2;                                      // the Results row
    set_status("RETURN changes the row, \"Results\" opens the last results, \"Search\" runs it, <- cancels", false);
}

MenuCtl::Result MenuCtl::sf_run()
{
    sf_drop_kept();
    if (sf_src_ < 0) {                                              // This device: the search of the Library, its hits stand in the tab
        snprintf(fm_.search_q, sizeof(fm_.search_q), "%s", sf_query_);
        pick_ = pick_form_ = false;
        fm_.run_search();
        return R_REDRAW;
    }
    const int src = sf_src_;
    if (!c_->merge || src >= c_->merge->nsrcs) {                    // a source that is not there any more
        sf_src_ = -1;
        set_status("The source is gone", true);
        return R_REDRAW;
    }
    const MergedNode &sn = c_->merge->srcs[src];
    static char find_op[40], busy[64];
    if (!ui_attr(sn.n.attr, "find", find_op, sizeof(find_op))) {
        find_op[0] = 0;
    }
    char q[200];
    int p = snprintf(q, sizeof(q), "%s", sf_query_);
    for (int k = 0; k < sf_nfields() && p < (int)sizeof(q) - 1; k++) {         // the query, then a TAB and the text of each field, in the order of `fields`
        p += snprintf(q + p, sizeof(q) - (size_t)p, "\t%s", sf_field_[k]);
    }
    pick_ = pick_form_ = false;
    if (ui_attr(sn.n.attr, "job")) {                                // a search that waits for a server: a job with the node's words, <- cancels
        char nm[40];
        if (!ui_attr(sn.n.attr, "search", nm, sizeof(nm))) {
            nm[0] = 0;
        }
        snprintf(busy, sizeof(busy), "Searching %s", nm);
        memset(&node_task_, 0, sizeof(node_task_));
        node_task_.label = busy;
        node_task_.op = find_op;
        node_task_.bind = sf_query_bind;
        node_task_.nbind = 1;
        if (!ui_attr(sn.n.attr, "busy", node_busy_, sizeof(node_busy_))) {
            node_busy_[0] = 0;
        }
        sf_after_ = src;
        return start_job(node_task_, q, true);
    }
    OpIn in[1] = { in_str("query", q) };
    OpResult r;
    int rc = m_call(c_, find_op, in, 1, &r);
    if (rc) {
        set_status(r.msg[0] ? r.msg : "The search failed", true);
        return R_REDRAW;
    }
    sf_open_results(src);
    return R_REDRAW;
}


void MenuCtl::begin_rename(const char *path)
{
    entry_ = true;
    entry_text_mode_ = true;
    entry_task_ = 0;
    entry_set_ = -1;
    ask_node_ = 0;
    prompt_ = false;
    confirm_node_ = 0;
    confirm_task_ = 0;
    search_edit_ = false;
    entry_rename_ = true;
    snprintf(rename_path_, sizeof(rename_path_), "%s", path);
    entry_load(base_name_of(path), NAME_LONG_MAX);
    set_status("Type the new name", false);
}

MenuCtl::Result MenuCtl::ui_action(const char *op, const char *file)
{
    LibSel &l = c_->lib;
    bool marked_file = false;
    for (int m = 0; m < l.nmarked; m++) {
        char p[FS_PATH_MAX];
        snprintf(p, sizeof(p), "%s%s%s", l.dir, strcmp(l.dir, "/") ? "/" : "", l.marked[m]);
        marked_file |= !strcmp(p, file);
    }
    if (!strcmp(op, "ui.view") || !strcmp(op, "ui.hex")) {
        fm_.start_view(file, !strcmp(op, "ui.hex"));
        return R_REDRAW;
    }
    if (!strcmp(op, "ui.open")) {
        if (strlen(file) >= sizeof(fm_.path)) {
            set_status("The path is too long", true);
            return R_REDRAW;
        }
        fm_.open_folder(file);
        return R_REDRAW;
    }
    if (!strcmp(op, "ui.markall") || !strcmp(op, "ui.marknone")) {
        bool all = !strcmp(op, "ui.markall");
        fm_.mark_all(all);
        set_status(all ? "Everything here is marked" : "Nothing is marked", false);
        return R_REDRAW;
    }
    if (!strcmp(op, "ui.mkdir")) {
        note_folder();
        entry_ = true;
        entry_text_mode_ = true;
        entry_task_ = 0;
        entry_set_ = -1;
        ask_node_ = 0;
        prompt_ = false;
        confirm_node_ = 0;
        confirm_task_ = 0;
        search_edit_ = false;
        entry_rename_ = true;
        rename_path_[0] = 0;                                            // no path: the text is a new folder's name
        entry_load("", NAME_LONG_MAX);
        set_status("Name of the new folder", false);
        return R_REDRAW;
    }
    if (!strcmp(op, "ui.home")) {
        fm_.set_home();
        return R_REDRAW;
    }
    if (!strcmp(op, "ui.paste")) {
        fm_.lib_sync();
        return start_job(*FileMgr::task_paste(), "");
    }
    if (!strcmp(op, "ui.clip0") || !strcmp(op, "ui.clip1")) {
        fm_.clip(op[8] == '1', file, marked_file);
        return R_REDRAW;
    }
    if (!marked_file) {                                             // the action of one file acts on that file, not on marks elsewhere
        l.nmarked = l.marked_cut = 0;
    }
    snprintf(l.cur, sizeof(l.cur), "%s", file);
    if (!strcmp(op, "ui.copy")) {
        begin_pick(*FileMgr::task_copy());
        return R_REDRAW;
    }
    if (!strcmp(op, "ui.move")) {
        begin_pick(*FileMgr::task_move());
        return R_REDRAW;
    }
    if (!strcmp(op, "ui.rename")) {
        begin_rename(file);
        return R_REDRAW;
    }
    if (!strcmp(op, "ui.delete")) {
        char q[160];
        FileMgr::delete_question(c_, q, sizeof(q));
        begin_confirm_job(FileMgr::task_delete(), q);
        return R_REDRAW;
    }
    return R_NONE;
}

// ---- the viewer ---------------------------------------------------------------------------------------------------------------------------------------





// Timewarp (F2) has the keys of TRX64-Ultimate's trx_timewarp_ui.cc: LEFT and RIGHT one frame back and forward, UP and DOWN one second, PAGE UP and PAGE DOWN (F1 and F7) ten
// seconds, HOME the oldest frame, RETURN rewinds there and runs, RUN/STOP and the left arrow cancel (the machine goes on from the newest frame). Nothing else is the screen's.

// ---- a wizard of a module (menuflows.h) -------------------------------------------------------------------------------------------------------------
// The wizard that is up, null when none: a module's state says so.
const MenuWizard *MenuCtl::wizard() const
{
    int n;
    const MenuWizard *w = menu_wizards(&n);
    for (int i = 0; i < n; i++) {
        const char *a = ops_state(c_, w[i].active);
        if (a && a[0]) {
            return &w[i];
        }
    }
    return 0;
}

// A key of the wizard's stage: the module's operation for it; what it says is the status line (a step in the middle says nothing).
void MenuCtl::wizard_key(int intent)
{
    const MenuWizard *w = wizard();
    if (!w) {
        return;
    }
    const char *op = intent == MI_WIZ_NEXT ? w->next : intent == MI_WIZ_BACK ? w->back : w->cancel;
    OpResult r;
    r.msg[0] = 0;
    int rc = m_call(c_, op, 0, 0, &r);
    if (r.msg[0]) {
        set_status(r.msg, rc != 0);
    }
}

// The run loop's look at the pad while a wizard is up: true when the screen changed.
bool MenuCtl::map_tick()
{
    const MenuWizard *w = wizard();
    if (!w) {
        return false;
    }
    OpResult r;
    r.msg[0] = 0;
    r.more = false;
    int rc = m_call(c_, w->tick, 0, 0, &r);
    if (!r.more) {
        return false;
    }
    if (r.msg[0]) {
        set_status(r.msg, rc != 0);
    }
    return true;
}


// ---- T192.4: the search overlay ----------------------------------------------------------------------------------------------------------------------------
// The overlay may open from an idle page of the menu: not in an application's screens, not while a text field, a picker, a job, a wizard, the viewer or a question holds the keys (the stages
// before KS_MAIN hold those keys; this is for the states the stages do not name).
bool MenuCtl::find_can_open() const
{
    return !find_.open && !app_mode_ && !busy_ && !entry_ && !pick_ && !chooser_ && !wizard() && !fm_.view && learn_ < 0 && flow_q_ == 0 && !prompt_ && !ask_node_ && !pend_on_;
}

// The index: every tab that is on the strip and every row of it that a person can act on, exactly as the page's own item() says it (hidden, dim and why, the label, a setting's value). A page that a
// row opens (mt.page) is listed by its rows under its own name; the row that opens it is a row of the tab it stands on. Headings, information lines, state lines, display-only media slots and the
// Library's files are not rows to find (D3, D8).
void MenuCtl::find_build()
{
    const int sa = area_, st = tab_;
    for (int a = 0; a < tree_.nareas; a++) {
        char ap[48];
        snprintf(ap, sizeof(ap), "%s %s", tree_.a[a].key ? tree_.a[a].key : "", tree_.a[a].name ? tree_.a[a].name : "");
        const char *apath = find_keep(&find_, ap);
        for (int t = 0; t < tree_.a[a].ntabs; t++) {
            const MenuTab &mt = tree_.a[a].tabs[t];
            if (mt.drive_page || tab_off(a, t) || (!mt.page && tab_is_hidden(a, t))) {
                continue;
            }
            if (!mt.page) {
                find_add(&find_, mt.name, apath, "", 0, FK_PG, a, t, -1);
            }
            if (mt.count == 1 && tree_.e[mt.first].kind == EK_BROWSER) {
                continue;
            }
            char tp[96];
            if (tree_.a[a].name && mt.name && !strcmp(mt.name, tree_.a[a].name)) {
                snprintf(tp, sizeof(tp), "%s", ap);
            } else {
                snprintf(tp, sizeof(tp), "%s > %s", ap, mt.name ? mt.name : "");
            }
            const char *rpath = find_keep(&find_, tp);
            area_ = a;
            tab_ = t;
            for (int i = 0; i < mt.count; i++) {
                const MenuEntry &e = tree_.e[mt.first + i];
                if (e.kind == EK_HEADING || e.kind == EK_INFO || e.kind == EK_BROWSER || e.kind == EK_DRIVE_MOUNT || e.kind == EK_DRIVE_EJECT || heading(i)) {
                    continue;
                }
                Item it;
                item(i, &it);
                if (it.hidden || it.kind == IK_HEADING || it.kind == IK_INFO || it.kind == IK_VALUE || it.kind == IK_ROW || !it.title[0]) {
                    continue;
                }
                const int kind = e.kind == EK_SETTING ? FK_SET : e.kind == EK_OPENS ? FK_PG : FK_ACT;
                const char *why = 0;
                if (!it.enabled || (it.dim && it.sub[0])) {               // not usable now: the page's reason. A dim row without a reason (an empty medium slot) is usable and shows its value
                    why = find_keep(&find_, it.sub[0] ? it.sub : "Not available now", 60);
                }
                char val[32];
                snprintf(val, sizeof(val), "%s", it.value);
                const int vn = (int)strlen(val);
                if (vn >= 2 && !strcmp(val + vn - 2, " >")) {             // the page's mark of a row that opens a list: no part of the value
                    val[vn - 2] = 0;
                }
                find_add(&find_, find_keep(&find_, it.title), rpath, find_keep(&find_, val, 24), why, kind, a, t, i);
            }
        }
    }
    area_ = sa;
    tab_ = st;
}

// The tree was made again under the open overlay (the pump's tick, a library loaded, a key that flipped a show_state): the index is made again from it and the query run again, so a
// result never names a row that moved or went. The selected result stays selected when it is still there (by label and path).
void MenuCtl::find_refresh()
{
    if (!find_.open) {
        return;
    }
    char sl[96], sp[96];
    const FindEntry *e = find_selected(&find_);
    sl[0] = sp[0] = 0;
    const bool had = e != 0;
    if (e) {
        snprintf(sl, sizeof(sl), "%s", e->label);
        snprintf(sp, sizeof(sp), "%s", e->path);
    }
    find_reset(&find_);
    find_build();
    find_run(&find_);
    for (int i = 0; had && i < find_.nhit; i++) {
        const FindEntry &h = find_.e[find_.hit[i]];
        if (!strcmp(h.label, sl) && !strcmp(h.path, sp)) {
            find_.sel = i;
            listwin_fix(find_.sel, find_.nhit, FIND_ROWS, &find_.first);
            break;
        }
    }
    find_rev_++;
}

void MenuCtl::find_open_now()
{
    if (!find_begin(&find_, MENU_MAX_ENTRIES + MENU_AREAS_MAX * MENU_TABS_MAX, 20480, find_rec_, &find_nrec_)) {
        set_status("Search: out of memory", true);
        return;
    }
    find_.open = true;
    find_.here_a = area_;
    find_.here_b = tab_;
    find_build();
    find_run(&find_);
    find_rev_++;
    printf("[find] %d entries of %d, pool %d of %d bytes%s\n", find_.n, find_.cap, find_.pool_n, find_.pool_cap, find_.full ? ", FULL: rows were left out" : "");
}

void MenuCtl::find_close()
{
    if (find_.open) {
        find_end(&find_);
        find_rev_++;
    }
}

// RETURN on a result: the page of the row is shown and the row selected; a setting stays there (its own keys change it), a page opens, an action runs through the row's own RETURN (activate(): its
// confirmation, its lock, its dirty rule). The search runs nothing itself (R24).
MenuCtl::Result MenuCtl::find_activate()
{
    const FindEntry *e = find_selected(&find_);
    if (!e) {
        return R_NONE;
    }
    const FindEntry hit = *e;
    find_note_recent(&find_, hit);
    find_close();
    go(hit.a, hit.b);
    if (hit.c >= 0) {
        if (!select_index(hit.c)) {                               // the index is made again with the tree, so a row that went is not named; this is the guard: never run a row that was not reached
            return R_REDRAW;
        }
        if (hit.kind != FK_SET) {
            return activate();
        }
    }
    return R_REDRAW;
}

// ---- T299 P3, D12: the core's tour (coretour.h) ------------------------------------------------------------------------------------------------
void MenuCtl::tour_first_start(bool first)
{
    tour_due_ = first && tour_have_;
}

bool MenuCtl::tour_start()
{
    if (tour_) {
        return true;
    }
    if (!find_can_open()) {
        return false;                                               // only from an idle page, as the search (§3: not in a dialog, a job, a picker, a wizard, the viewer)
    }
    TourFlow *f = (TourFlow *)malloc(sizeof(TourFlow));
    if (!f) {
        set_status("No memory to play the tour now", true);
        return false;
    }
    char why[120];
    const char *from = "";
    const int r = coretour_read(c_, f, why, sizeof(why), &from);
    if (r != TFR_FILE) {
        free(f);
        if (r != TFR_NONE) {
            char m[OP_MSG_MAX];
            snprintf(m, sizeof(m), "The tour cannot be played: %s %s", CORETOUR_FILE, why);
            set_status(m, true);
            printf("[core] tour: %s\n", m);
        }
        return false;
    }
    for (int i = 0; i < f->nwarn; i++) {                            // S13: what a step runs without
        printf("[core] %s line %d: %s; the step runs without it\n", CORETOUR_FILE, f->warn[i].line, f->warn[i].why);
    }
    printf("[core] tour: %s from the %s, %d steps\n", CORETOUR_FILE, from, f->n);
    tour_ = f;
    tour_step_ = 0;
    tour_enter();
    return true;
}

void MenuCtl::tour_end()
{
    if (!tour_) {
        return;
    }
    free(tour_);
    tour_ = 0;
    tour_hint_ = false;
    tour_rev_++;
}

void MenuCtl::tour_enter()
{
    const TourStep &s = tour_->step[tour_step_];
    if (s.go[0] && !goto_spec(s.go)) {
        printf("[core] tour: %s is not a place of this menu now; the step runs over the page that is up\n", s.go);
    }
    tour_hint_ = false;
    tour_rev_++;
}

void MenuCtl::tour_name(const MenuIntent &vin, char *specific, int n, const char **base) const
{
    specific[0] = 0;
    *base = "";
    switch (vin.id) {
    case MI_AREA:
        *base = "area";
        snprintf(specific, n, "area:%d", (int)vin.arg);             // the row's argument is the F key's number (menukeytab.cc F8KEYS)
        break;
    case MI_TAB:
        *base = "tab";
        snprintf(specific, n, "tab:%d", vin.key - '0');
        break;
    case MI_MOVE:
        *base = "move";
        break;
    case MI_PAGE:
        *base = "page";
        break;
    case MI_RIGHT:                                                  // a setting's next value or the page a row opens; never a file's first action (it would run it)
        if (on_setting() || (!is_browser() && !screen() && cur().count > 0 && tree_.e[cur().first + sel_[area_][tab_]].kind == EK_OPENS)) {
            *base = "right";
        }
        break;
    default:
        break;
    }
}

MenuCtl::Result MenuCtl::tour_key(const MenuIntent &in)
{
    if (!tour_) {
        return R_NONE;
    }
    const TourStep &s = tour_->step[tour_step_];
    const int wiz = in.id == MI_TOUR_NEXT ? TC_NEXT : in.id == MI_TOUR_BACK ? TC_BACK : in.id == MI_TOUR_END ? TC_END : TC_NONE;
    MenuIntent vin;
    vin.id = MI_NONE;
    char nm[24] = "";
    const char *base = "", *which = nm;
    if (wiz == TC_NONE) {
        if (!resolve_from(in.key, KS_TOUR + 1, 0, &vin, in.shift)) {   // the key as the page under the tour takes it
            vin.id = MI_NONE;
        }
        tour_name(vin, nm, sizeof(nm), &base);
    }
    int act = tour_coach_key(s, wiz, nm);
    if (act == TC_HINT && base[0]) {
        act = tour_coach_key(s, wiz, base);
        which = base;
    }
    switch (act) {
    case TC_NEXT:
        if (tour_step_ + 1 >= tour_->n) {
            tour_end();                                             // the last step: the tour ends; it writes nothing of its own (P12)
        } else {
            tour_step_++;
            tour_enter();
        }
        return R_REDRAW;
    case TC_BACK:
        if (tour_step_ > 0) {
            tour_step_--;
            tour_enter();                                           // the step's place again
        } else if (tour_hint_) {
            tour_hint_ = false;                                     // the first step: only the hint goes
            tour_rev_++;
        }
        return R_REDRAW;
    case TC_END:
        tour_end();
        return R_REDRAW;
    case TC_WAIT:
    case TC_PASS: {
        char before[OP_MSG_MAX];
        snprintf(before, sizeof(before), "%s", status_);
        const Result r = apply(vin);                                // the real key (D5)
        if (!tour_) {
            return r == R_NONE ? R_REDRAW : r;                      // the key closed the menu, and the tour with it: `s` is gone
        }
        const bool done = r != R_NONE && !(status_bad_ && strcmp(before, status_));   // S18: refused, or a new bad note: the step waits on
        const bool hinted = tour_hint_;
        tour_hint_ = false;
        if (act == TC_WAIT && tour_waited(s, which, done)) {
            printf("[core] tour: %s ran, the step goes on\n", which);
            if (tour_step_ + 1 >= tour_->n) {
                tour_end();
            } else {
                tour_step_++;
                tour_enter();
            }
        } else if (hinted) {
            tour_rev_++;                                            // the hint goes; the page under the panel tells ui.cc itself what moved
        }
        return R_REDRAW;
    }
    default:
        if (!tour_hint_) {
            tour_hint_ = true;                                      // S16: nothing happens; the panel says which key works
            tour_rev_++;
        }
        return R_REDRAW;
    }
}

// The words of a name of a step's wait / allow, as the foot says them
// (R6: a key never stands alone - "F3 Library", "2 Video tab": the area's and the tab's own names, the core's data)
static const char *tour_key_words(const MenuTree &tr, int area, const char *name, char *buf, int n)
{
    if (!strncmp(name, "area:", 5)) {
        char key[8];
        snprintf(key, sizeof(key), "F%s", name + 5);
        const char *nm = "open";
        for (int a = 0; a < tr.nareas; a++) {
            if (tr.a[a].key && !strcmp(tr.a[a].key, key) && tr.a[a].name && tr.a[a].name[0]) {
                nm = tr.a[a].name;
            }
        }
        snprintf(buf, n, "%s %s", key, nm);
    } else if (!strcmp(name, "area")) {
        snprintf(buf, n, "F1-F8 areas");
    } else if (!strncmp(name, "tab:", 4)) {
        const int num = atoi(name + 4);
        const char *nm = "";
        for (int b = 0; area >= 0 && area < tr.nareas && b < tr.a[area].ntabs; b++) {
            if (tr.a[area].tabs[b].n == num && !tr.a[area].tabs[b].page && tr.a[area].tabs[b].name) {
                nm = tr.a[area].tabs[b].name;
            }
        }
        snprintf(buf, n, "%s %s%stab", name + 4, nm, nm[0] ? " " : "");
    } else if (!strcmp(name, "tab")) {
        snprintf(buf, n, "1-8 tabs");
    } else if (!strcmp(name, "move")) {
        snprintf(buf, n, "UP/DOWN select");
    } else if (!strcmp(name, "page")) {
        snprintf(buf, n, "+/- page");
    } else if (!strcmp(name, "right")) {
        snprintf(buf, n, "RIGHT change");
    } else {
        buf[0] = 0;
    }
    return buf;
}

bool MenuCtl::tour_view(TourView *v) const
{
    if (!tour_) {
        return false;
    }
    const TourStep &s = tour_->step[tour_step_];
    snprintf(v->title, sizeof(v->title), "%s", s.title);
    snprintf(v->pos, sizeof(v->pos), "%d/%d", tour_step_ + 1, tour_->n);
    v->text = s.text;
    v->anchor = s.anchor;
    v->hinting = tour_hint_;
    int o = 0;
    char w[48];
    for (int i = 0; i < s.nallow && o < (int)sizeof(v->keys); i++) {   // S19: the passed keys, the waited one, then RETURN, LEFT, <- (T307 D4: the core app names ESC <-)
        if (tour_key_words(tree_, area_, s.allow[i], w, sizeof(w))[0]) {
            o += snprintf(v->keys + o, sizeof(v->keys) - o, "%s    ", w);
        }
    }
    char first[32] = "";
    for (int i = 0; i < s.nwait && o < (int)sizeof(v->keys); i++) {
        if (tour_key_words(tree_, area_, s.wait[i], w, sizeof(w))[0]) {
            o += snprintf(v->keys + o, sizeof(v->keys) - o, "%s    ", w);
            if (!first[0]) {
                const char *sp = strchr(w, ' ');
                snprintf(first, sizeof(first), "%s", w);
                if (sp) {
                    first[sp - w] = 0;                              // "RIGHT change" -> "RIGHT"
                }
            }
        }
    }
    if (o < (int)sizeof(v->keys)) {
        snprintf(v->keys + o, sizeof(v->keys) - o, "RETURN %s    LEFT back    <- ends", s.type == TT_DO ? "skip" : "next");
    }
    if (s.hint[0]) {
        snprintf(v->hint, sizeof(v->hint), "%s", s.hint);
    } else if (s.type == TT_DO && first[0]) {
        snprintf(v->hint, sizeof(v->hint), "Press %s to go on, or RETURN to skip this step.", first);
    } else {
        snprintf(v->hint, sizeof(v->hint), "RETURN goes on, LEFT goes back, <- ends the tour.");
    }
    return true;
}
