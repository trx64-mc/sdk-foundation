// T354 point 6: what the status chip and the session box say while the menu is open over a started core. With a block that holds the machine (the native table's "freeze" entry) it is FROZEN, as
// before the cut. Without one (test_nofreeze.cc: a table of no entry) nothing is held and the machine runs under the menu: RUNNING. A core that is paused or waits says so with or without a block.
#include "check.h"
#include "model_grid.h"
#include "fakes.h"
#include "test_core.h"
#include "contrib.h"
#include "menuctl.h"
#include "ops_glue.h"

const CoreDesc *const core_table[] = { &testcore::desc, 0 };

#ifdef NO_FREEZE_TABLE
extern const LibEntry g_libtab[1] = { { "none" } };     // strong here: the unit's application has no block that holds the machine
extern const LibBlock *const g_libblk[1] = { 0 };
extern const unsigned g_libblk_n = 0;
extern const unsigned g_libtab_n = 0;
extern const unsigned g_libtab_link_order[] = { 0 };
extern const unsigned g_libtab_link_n = 0;
#endif

struct Host : MenuHost {
    void info(int, char *out, int) { out[0] = 0; }
    bool return_to_host(char *msg, int n) { snprintf(msg, n, "no"); return false; }
};

int main()
{
    FakeIo io; FakeFs fs; PxRec px; Host host; CoreCtx c;
    memset(&c, 0, sizeof(c));
    CoreDesc d = testcore::desc;
    c.desc = &d; c.io = &io; c.fs = &fs;
    OpRegistry *reg = ops_of(&c);
    reg->contributor("t");
    MenuMerge *mm = new MenuMerge;
    CoreDesc merged;
    contrib_merge(&d, 0, 0, 0, 0, reg, &merged, mm);
    c.desc = &merged; c.merge = mm;
    Settings st(merged.settings, merged.nsettings, d.store, &fs, "/usb0/cores/t.cfg", 0);
    st.load();
    c.settings = &st;
    Video vid(d.video, &px, &io);
    c.video = &vid;
    MenuCtl m(&c, &host);
    c.started = true;
    c.menu_open = true;
#ifdef NO_FREEZE_TABLE
    CHECK_STR(m.session_word(true), "RUNNING");
    CHECK_STR(m.session_word(false), "Running");
#else
    CHECK_STR(m.session_word(true), "FROZEN");
    CHECK_STR(m.session_word(false), "Frozen");
#endif
    c.paused = true;
    CHECK_STR(m.session_word(true), "PAUSED");
    c.paused = false;
    c.menu_open = false;
    CHECK_STR(m.session_word(true), "RUNNING");
    delete c.ops;
    delete mm;
#ifdef NO_FREEZE_TABLE
    DONE("test_nofreeze");
#else
    DONE("test_sessionword");
#endif
}
