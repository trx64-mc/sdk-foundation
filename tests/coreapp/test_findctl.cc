// T192.4: the search overlay on a real MenuCtl (the made-up core TEST of test_core.h): the index follows a tree that is made again under the open overlay, so RETURN on a result lands on the row
// it names (M1), the overlay is closed by open() and by goto_spec (M2, L5), and a recent names a row by its label and path, not by a position that moved (L7).
#include <string>
#include <vector>
#include "check.h"
#include "model_grid.h"
#include "fakes.h"
#include "test_core.h"
#include "contrib.h"
#include "menuctl.h"
#include "ops_glue.h"
#include "keyboard.h"

const CoreDesc *const core_table[] = { &testcore::desc, 0 };

struct Host : MenuHost {
    void info(int, char *out, int) { out[0] = 0; }
    bool return_to_host(char *msg, int n) { snprintf(msg, n, "no"); return false; }
};

static const char *g_gate = "on";
static const char *gate_state(CoreCtx *) { return g_gate; }
static const char *const av[] = { "Off", "On" };
static const char *const bv[] = { "Slow", "Normal", "Fast" };
// "Sound" is listed only while t.gate is on: switching it off takes the first row of the tab away, so "Speed" moves from row 1 to row 0
static Setting g_set[2];
static CoreDesc g_desc;

struct Rig {
    FakeIo io; FakeFs fs; PxRec px; Host host; CoreCtx c; Settings *st; Video *vid; MenuCtl *m; CoreDesc merged; MenuMerge *mm;
    Rig()
    {
        g_set[0] = testcore::settings[0];
        g_set[1] = testcore::settings[1];
        g_set[0].show_state = "t.gate==on";
        g_desc = testcore::desc;
        g_desc.settings = g_set;
        (void)av; (void)bv;
        memset(&c, 0, sizeof(c));
        c.desc = &g_desc; c.io = &io; c.fs = &fs;
        OpRegistry *reg = ops_of(&c);
        reg->contributor("t");
        reg->add_state("t.gate", gate_state);
        mm = new MenuMerge;
        contrib_merge(&g_desc, 0, 0, 0, 0, reg, &merged, mm);
        c.desc = &merged; c.merge = mm;
        st = new Settings(merged.settings, merged.nsettings, g_desc.store, &fs, "/usb0/cores/t.cfg", 0);
        st->load();
        c.settings = st;
        vid = new Video(g_desc.video, &px, &io);
        c.video = vid;
        m = new MenuCtl(&c, &host);
    }
    ~Rig() { delete m; delete mm; delete st; delete vid; delete c.ops; }
    std::string label(int i) { char l[96], v[96]; bool a = false; m->row(i, l, sizeof(l), v, sizeof(v), &a); return l; }
    void type(const char *t) { for (; *t; t++) { m->key(*t); } }
    void tick() { io.advance(2100 * 1000); m->pump(true); }              // the pump's look at the machine (every 2 s)
};

int main()
{
    // ---- the tree is made again under the open overlay: RETURN lands on the row of the result, not on the row that stood at that index before (M1)
    {
        g_gate = "on";
        Rig r;
        r.m->open();
        r.m->key(KEY_F5);
        CHECK_EQ(r.m->tab(), 0);
        CHECK(r.label(1) == "Speed");
        r.m->key(KEY_CBM_SPACE);
        CHECK(r.m->find_open());
        r.type("speed");
        CHECK_EQ(r.m->find_state().nhit, 1);
        g_gate = "off";                                                    // Sound goes: Speed is row 0 now
        r.m->key(KEY_DOWN);                                                // a key under the overlay does not look at the machine (the page's tree stays)
        r.tick();                                                          // the pump does, and the index follows the tree
        CHECK(r.m->find_open());
        CHECK_EQ(r.m->find_state().nhit, 1);
        CHECK_EQ(r.m->find_state().e[r.m->find_state().hit[0]].c, 0);      // the entry names row 0 now
        CHECK(r.m->key(KEY_RETURN) != MenuCtl::R_NONE);
        CHECK(!r.m->find_open());
        CHECK(r.label(r.m->selected()) == "Speed");
        // a result that went with the state is gone from the list: nothing is run
        r.m->key(KEY_CBM_SPACE);
        r.type("speed");
        g_gate = "on";
        r.m->key(KEY_ESCAPE);
        r.m->key(KEY_CBM_SPACE);
        r.type("sound");
        CHECK_EQ(r.m->find_state().nhit, 1);
        g_gate = "off";
        r.tick();
        CHECK_EQ(r.m->find_state().nhit, 0);                               // the row Sound is not in the tree: not in the index
        CHECK_EQ(r.m->key(KEY_RETURN), MenuCtl::R_NONE);
        CHECK(r.m->find_open());
    }
    // ---- a close that did not pass leave() (exit_to_machine) and goto_spec close the overlay (M2, L5)
    {
        g_gate = "on";
        Rig r;
        r.m->open();
        r.m->key(KEY_CBM_SPACE);
        CHECK(r.m->find_open());
        r.m->open();                                                       // the next open of the menu: no overlay that swallows the keys with nothing drawn
        CHECK(!r.m->find_open());
        r.m->key(KEY_CBM_SPACE);
        CHECK(r.m->find_open());
        CHECK(r.m->goto_spec("F5/settings"));
        CHECK(!r.m->find_open());
    }
    // ---- recents name a row by label and path (L7): the row that went is not listed, a row that took its index is not mistaken for it
    {
        g_gate = "on";
        Rig r;
        r.m->open();
        r.m->key(KEY_F5);
        r.m->key(KEY_CBM_SPACE);
        r.type("speed");
        r.m->key(KEY_RETURN);                                              // Speed is the newest recent
        g_gate = "off";
        r.tick();
        r.m->key(KEY_CBM_SPACE);                                           // the empty query lists the recents
        CHECK_EQ(r.m->find_state().nhit, 1);
        CHECK(!strcmp(r.m->find_state().e[r.m->find_state().hit[0]].label, "Speed"));
        CHECK_EQ(r.m->find_state().e[r.m->find_state().hit[0]].c, 0);
    }
    DONE("test_findctl");
}
