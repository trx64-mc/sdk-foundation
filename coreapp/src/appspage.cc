#include "appspage.h"
#include "contrib.h"
#include "ops_glue.h"
#include <stdio.h>
#include <string.h>

namespace {

// "plain": no tab strip and the host's kind of foot (ui.cc)
const SkelTab g_tab = { "apps", APPS_PAGE_TITLE, 1, TW_NODES, 0, "app;title=" APPS_PAGE_TITLE ";plain" };
const SkelArea g_area = { "APP", APPS_PAGE_TITLE, false, &g_tab, 1 };
const Skeleton g_skel = { &g_area, 1 };

struct Page {
    CoreCtx vctx;
    CoreDesc vdesc, merged;
    MenuMerge mm;
    MenuCtl *menu;
    AppPageRows rows;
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

const char *apps_page_selected(void)
{
    if (!g_page) {
        return "";
    }
    const int i = g_page->menu->selected();
    return i >= 0 && i < APPS_MAX ? g_page->rows.name[i] : "";
}

MenuCtl *apps_page_open(CoreCtx *c, const AppIndex &idx, MenuHost *mh, const char *keep)
{
    char want[U2A3_NAME_MAX];
    snprintf(want, sizeof(want), "%s", keep ? keep : "");      // `keep` may point into the page that goes now
    apps_page_close();
    Page *p = new Page;
    if (!p) {
        return 0;
    }
    memset(p, 0, sizeof(*p));
    const int n = idx.page_rows("APP/apps", &p->rows);
    if (!n) {                                                   // D16: no application asks for the page: there is no page
        delete p;
        return 0;
    }
    p->vdesc = *c->desc;
    p->vdesc.title = p->vdesc.short_title = p->vdesc.cor_name = APPS_PAGE_TITLE;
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
    rec.nodes = p->rows.node;
    rec.nnodes = n;
    Contributor ct = { "apps", CR_DESC, &rec };
    contrib_merge(&p->vdesc, &g_skel, 0, &ct, 1, ops_of(c), &p->merged, &p->mm);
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
    for (int i = 1; want[0] && i < n; i++) {
        if (!strcmp(p->rows.name[i], want)) {
            while (i--) {
                p->menu->key(KEY_DOWN);
            }
            break;
        }
    }
    g_page = p;
    return p->menu;
}
