#include "appspage.h"
#include "contrib.h"
#include "ops_glue.h"
#include <stdio.h>
#include <string.h>

namespace {

// "plain": no tab strip and the host's kind of foot (ui.cc); plain=0: nothing to select
const SkelTab g_tab = { "apps", "Apps", 1, TW_NODES, 0, "app;title=Apps;plain" };
const SkelTab g_tab_empty = { "apps", "Apps", 1, TW_NODES, 0, "app;title=Apps;plain=0" };
const SkelArea g_area = { "APP", "Apps", false, &g_tab, 1 };
const SkelArea g_area_empty = { "APP", "Apps", false, &g_tab_empty, 1 };
const Skeleton g_skel = { &g_area, 1 };
const Skeleton g_skel_empty = { &g_area_empty, 1 };

struct Page {
    CoreCtx vctx;
    CoreDesc vdesc, merged;
    MenuMerge mm;
    MenuCtl *menu;
    LibNodeDecl node[APPS_MAX];
    OpBind bind[APPS_MAX][3];
    char name[APPS_MAX][U2A3_NAME_MAX], chip[APPS_MAX][32];
};
Page *g_page;

}  // namespace

MenuCtl *apps_page(void) { return g_page ? g_page->menu : 0; }

void apps_page_close(void)
{
    if (g_page) {
        delete g_page->menu;
        delete g_page;
        g_page = 0;
    }
}

MenuCtl *apps_page_open(CoreCtx *c, const AppIndex &idx, MenuHost *mh)
{
    apps_page_close();
    Page *p = new Page;
    if (!p) {
        return 0;
    }
    memset(p, 0, sizeof(*p));
    int n = 0;
    for (int i = 0; i < idx.count() && n < APPS_MAX; i++) {
        const AppEntry *e = idx.at(i);
        if (!e->has_screens || !e->apps_page) {
            continue;
        }
        snprintf(p->name[n], sizeof(p->name[n]), "%s", e->name);
        snprintf(p->chip[n], sizeof(p->chip[n]), "chip=%u.%u", (unsigned)(e->version >> 16), (unsigned)(e->version & 0xFFFF));
        const OpBind b[3] = { B_STR("app", p->name[n]), B_STR("action", ""), B_STR("file", "") };
        memcpy(p->bind[n], b, sizeof(b));
        LibNodeDecl &d = p->node[n];
        d.anchor = "APP/apps";
        d.kind = LN_OP;
        d.label = p->name[n];
        d.id = p->name[n];
        d.op = "app.open";
        d.order = (int16_t)n;
        d.bind = p->bind[n];
        d.nbind = 3;
        d.attr = p->chip[n];
        n++;
    }
    int nn = n;
    if (!n) {                                                   // two rows: a row is one line, and 480p does not hold the sentence in one
        static const char *const none[2] = { "No application here yet.", "Start one from the File Browser: RETURN on its file." };
        for (nn = 0; nn < 2; nn++) {
            LibNodeDecl &d = p->node[nn];
            d.anchor = "APP/apps";
            d.kind = LN_GROUP;
            d.label = none[nn];
            d.order = (int16_t)nn;
        }
    }
    p->vdesc = *c->desc;
    p->vdesc.title = p->vdesc.short_title = p->vdesc.cor_name = "Apps";
    p->vdesc.ntasks = p->vdesc.nsettings = p->vdesc.nmedia = p->vdesc.nfiletypes = p->vdesc.nroms = 0;
    p->vdesc.roms = 0;
    p->vdesc.settings = 0;
    p->vdesc.tasks = 0;
    p->vdesc.media = 0;
    p->vdesc.filetypes = 0;
    p->vdesc.romset = 0;
    p->vdesc.menu_rec = 0;
    p->vdesc.menu_rec_n = 0;
    p->vdesc.needs_program = 0;
    p->vdesc.register_ops = 0;
    LibRecord rec;
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = sizeof(rec);
    rec.nodes = p->node;
    rec.nnodes = nn;
    Contributor ct = { "apps", CR_DESC, &rec };
    contrib_merge(&p->vdesc, n ? &g_skel : &g_skel_empty, 0, &ct, 1, ops_of(c), &p->merged, &p->mm);
    for (int i = 0; i < p->mm.nerr; i++) {
        printf("[apps] refused: %s\n", p->mm.err[i]);
    }
    p->vctx = *c;
    p->vctx.desc = &p->merged;
    p->vctx.merge = &p->mm;
    p->vctx.menu_open = true;
    p->menu = new MenuCtl(&p->vctx, mh);
    p->menu->set_app_mode(true);
    p->menu->app_start();
    g_page = p;
    return p->menu;
}
