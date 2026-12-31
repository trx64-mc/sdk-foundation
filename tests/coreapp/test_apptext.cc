// T324 D8, S10: an application's text screen. Every key is the application's, RUN/STOP, TAB and CTRL alone included; C= and left arrow, F10 and Scroll Lock close it, the menu button does not. On every other
// screen of an application RUN/STOP closes it.
#include <string.h>
#include <vector>
#include "check.h"
#include "fakes.h"
#include "cores.h"
#include "contrib.h"
#include "menuctl.h"
#include "menuflows.h"
#include "ops_glue.h"
#include "textgrid.h"
#include "keyboard.h"

static std::vector<int> g_keys;
static int key_op(CoreCtx *, const OpArgs &a, OpOut &o) { g_keys.push_back(a.i(0)); o.msg[0] = 0; return OPE_OK; }

static void none(void) { }
static int eighty(void) { return 80; }
static int one(void) { return 1; }
static const char *empty_line(int) { return ""; }
static int normal(int) { return TG_NORMAL; }
static int zero(void) { return 0; }
static void cursor(int *x, int *y) { *x = *y = 0; }
static uint32_t sig(void) { return 1; }
static const TextGrid g_grid = { sizeof(TextGrid), none, eighty, one, empty_line, normal, zero, cursor, sig, 0, 0 };
static const void *find_export(const char *name, uint32_t, uint32_t *size)
{
    if (strcmp(name, "textgrid")) {
        return 0;
    }
    *size = sizeof(g_grid);
    return &g_grid;
}

struct Host : MenuHost {
    void info(int, char *out, int n) override { if (n) { out[0] = 0; } }
    bool return_to_host(char *msg, int n) override { snprintf(msg, n, "no"); return false; }
};

// An application's screens with one tab of the given layout, as apphost.cc builds them.
struct Screens {
    CoreDesc base, merged;
    MenuMerge mm;
    CoreCtx c;
    SkelTab tab;
    SkelArea area;
    Skeleton skel;
    Host host;
    MenuCtl *m;
    Screens(OpRegistry &ops, FakeIo &io, FakeFs &fs, const char *layout, const LibRecord *rec = 0)
    {
        memset(&base, 0, sizeof(base));
        base.cor_name = base.title = base.short_title = "app";
        tab = { "t", "Text", 1, TW_NODES, 0, layout };
        area = { "APP", "App", false, &tab, 1 };
        skel = { &area, 1 };
        const Contributor app = { "app", 0, rec };
        contrib_merge(&base, &skel, 0, &app, rec ? 1 : 0, &ops, &merged, &mm);
        memset(&c, 0, sizeof(c));
        c.io = &io;
        c.fs = &fs;
        c.ops = &ops;
        c.desc = &merged;
        c.merge = &mm;
        c.menu_open = true;
        m = new MenuCtl(&c, &host);
        m->set_app_mode(true);
        m->app_start();
    }
    ~Screens() { delete m; }
};

int main()
{
    static OpRegistry ops;
    static const ArgSpec arg[] = { ARG_INT("key", 0, 0xFFFF) };
    ops.contributor("test");
    ops.add_op("note.key", arg, 1, key_op);
    FakeIo io;
    FakeFs fs;
    menu_set_app_export_finder(find_export);
    {
        Screens s(ops, io, fs, "terminal;grid=textgrid;keys=note.key");
        CHECK(s.m->text_screen());
        const int keys[] = { 'a', KEY_RETURN, KEY_LEFT, KEY_UP, KEY_TAB, KEY_BREAK, KEY_CTRL_TAP };
        for (const int k : keys) {
            CHECK(s.m->key(k) != MenuCtl::R_CLOSE);
        }
        CHECK(g_keys == std::vector<int>(keys, keys + 7));
        CHECK_EQ((int)s.m->key(KEY_F10), (int)MenuCtl::R_CLOSE);
        CHECK_EQ((int)s.m->key(KEY_SCRLOCK), (int)MenuCtl::R_CLOSE);
        CHECK_EQ((int)s.m->key(KEY_CBM_LARROW), (int)MenuCtl::R_CLOSE);
        CHECK(s.m->key(KEY_MENU) != MenuCtl::R_CLOSE);
        CHECK_EQ((int)g_keys.size(), 7);                          // none of them reached the application
    }
    {
        Screens s(ops, io, fs, "app;title=Apps");               // an application of today
        CHECK(!s.m->text_screen());
        CHECK_EQ((int)s.m->key(KEY_BREAK), (int)MenuCtl::R_CLOSE);
        CHECK_EQ((int)s.m->key(KEY_CBM_LARROW), (int)MenuCtl::R_CLOSE);
        CHECK(s.m->key(KEY_MENU) != MenuCtl::R_CLOSE);
    }
    {
        // a question of the application's screen is open: the menu button puts it away, the application stays
        LibNodeDecl nodes[1];
        memset(nodes, 0, sizeof(nodes));
        nodes[0].anchor = "APP/t";
        nodes[0].kind = LN_OP;
        nodes[0].label = "Wipe";
        nodes[0].op = "note.wipe";
        nodes[0].attr = "confirm=Wipe it?";
        LibRecord rec;
        memset(&rec, 0, sizeof(rec));
        rec.nodes = nodes;
        rec.nnodes = 1;
        ops.add_op("note.wipe", 0, 0, key_op);
        Screens s(ops, io, fs, "app;title=Apps", &rec);
        s.m->key(KEY_RETURN);
        CHECK(s.m->entering());
        CHECK(s.m->key(KEY_MENU) != MenuCtl::R_CLOSE);
        CHECK(!s.m->entering());
        CHECK_EQ((int)s.m->key(KEY_F10), (int)MenuCtl::R_CLOSE);
    }
    DONE("test_apptext");
}
