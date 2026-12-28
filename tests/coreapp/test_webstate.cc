// T377: what the state of a running core's UI service carries for its web page, on the made-up core TEST: the areas and the places of Reset, Restart Core and Return to host menu also while the menu is closed,
// the choices of a setting, the search; and a tab with more rows and choices than the buffer holds is still one whole JSON object that says so.
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include "check.h"
#include "fakes.h"
#include "test_core.h"
#include "menuctl.h"
#include "settings.h"
#include "keyboard.h"
#include "ops_glue.h"
#include "rest.h"
#include "uiapp.h"
#include "webapi.h"

static MenuCtl *g_m;
static bool g_open;
static void pl_none(void) {}
static bool pl_ui(void) { return true; }
static void pl_sleep(int) {}
static int pl_entropy(uint8_t *o, int n) { memset(o, 7, n); return n; }
static const UiAppPlatform PLAT = { pl_none, pl_none, pl_ui, pl_sleep, pl_entropy };
static bool env_open(void *) { return g_open; }
static void env_do_open(void *) { g_open = true; g_m->open(); }
static void env_key(void *, int k) { g_m->key(k); }
static void env_intent(void *, const MenuIntent *in) { g_m->apply(*in); }
static bool env_false(void *) { return false; }
static MenuCtl *env_active(void *) { return g_m; }

struct MHost : MenuHost {
    void info(int, char *o, int) { o[0] = 0; }
    bool return_to_host(char *m, int n) { snprintf(m, n, "no"); return false; }
};

// One JSON value; the place behind it, 0 when it is not one.
static const char *json(const char *p)
{
    if (*p == '"') {
        for (p++; *p && *p != '"'; p++) if (*p == '\\' && p[1]) p++;
        return *p ? p + 1 : 0;
    }
    if (*p == '{' || *p == '[') {
        const char end = *p == '{' ? '}' : ']';
        const bool obj = *p++ == '{';
        if (*p == end) return p + 1;
        for (;;) {
            if (obj) {
                if (*p != '"' || !(p = json(p)) || *p++ != ':') return 0;
            }
            if (!(p = json(p))) return 0;
            if (*p == end) return p + 1;
            if (*p++ != ',') return 0;
        }
    }
    const char *q = p;
    while (isalnum((unsigned char)*p) || *p == '-' || *p == '.') p++;
    return p > q ? p : 0;
}

static std::string state()
{
    static char b[12000];
    const int n = uiapp_render(b, sizeof(b));
    CHECK(n > 0);
    const char *e = n > 0 ? json(b) : 0;
    CHECK(e && !*e);
    return n > 0 ? b : "";
}
static bool has(const std::string &s, const char *t) { return s.find(t) != std::string::npos; }
static int count(const std::string &s, const char *t)
{
    int n = 0;
    for (size_t p = 0; (p = s.find(t, p)) != std::string::npos; p++) n++;
    return n;
}

enum { MANY = 100 };
static char g_key[MANY][24];
static Setting g_set[MANY];

static void run(int nset)
{
    FakeIo io;
    FakeFs fs;
    CoreCtx c;
    memset(&c, 0, sizeof(c));
    static const char *const vals[] = { "First choice", "Second choice", "Third choice", "Fourth choice", "Fifth choice", "Sixth choice", "Seventh choice", "Eighth choice" };
    for (int i = 0; i < nset; i++) {
        snprintf(g_key[i], sizeof(g_key[i]), "Made up row %d", i);
        g_set[i] = testcore::settings[1];
        g_set[i].key = g_key[i];
        g_set[i].values = vals;
        g_set[i].nvalues = 8;
    }
    CoreDesc d = testcore::desc;
    d.settings = g_set;
    d.nsettings = nset;
    c.desc = &d; c.io = &io; c.fs = &fs; c.started = true;
    Settings *st = new Settings(d.settings, d.nsettings, d.store, &fs, "/sd/cores/web.cfg", 0);
    st->load();
    c.settings = st;
    MHost host;
    g_m = new MenuCtl(&c, &host);
    g_open = false;
    UiAppEnv env = { 0, env_open, env_do_open, env_key, env_intent, env_false, env_false, env_active };
    uiapp_reset_for_test();
    uiapp_init(&c, &env, &PLAT);

    std::string s = state();
    CHECK(has(s, "\"screen\":\"closed\"") && has(s, "\"id\":\"F1\"") && has(s, "\"id\":\"F8\""));
    CHECK(has(s, "\"title\":\"Reset\",\"place\":\"F1/") && has(s, "\"title\":\"Restart Core\",\"place\":\"F1/") && has(s, "\"place\":\"F8/"));

    env_do_open(0);
    // the tab with the settings, wherever the menu of this core puts it
    int at = -1, tab = -1;
    for (int a = 0; a < g_m->tree().nareas; a++) {
        for (int t = 0; t < g_m->tree().a[a].ntabs; t++) {
            const MenuTab &mt = g_m->tree().a[a].tabs[t];
            for (int i = 0; i < mt.count; i++) {
                if (at < 0 && g_m->tree().e[mt.first + i].kind == EK_SETTING && g_m->tree().e[mt.first + i].index == 0) { at = a; tab = t; }
            }
        }
    }
    CHECK(at >= 0);
    char place[80];
    snprintf(place, sizeof(place), "%s/%s", g_m->tree().a[at].key, g_m->tree().a[at].tabs[tab].id ? g_m->tree().a[at].tabs[tab].id : "");
    CHECK(g_m->goto_spec(place));
    s = state();
    CHECK(has(s, "\"title\":\"Made up row 0\"") && has(s, "\"live\":false"));
    if (nset < 10) {
        CHECK(has(s, "\"key\":\"Made up row 0\""));
        CHECK_EQ(count(s, "\"choices\":["), nset);
        CHECK(has(s, "\"choices\":[\"First choice\",\"Second choice\"") && !has(s, "\"more\":true"));
    } else {
        CHECK(count(s, "\"choices\":[") < nset && has(s, "],\"more\":true"));            // the rows end, the state does not
    }

    CHECK(g_m->find_can_open());
    g_m->find_open_now();
    g_m->find_text("row 0");
    s = state();
    CHECK(has(s, "\"find\":{\"text\":\"row 0\"") && has(s, "\"title\":\"Made up row 0\"") && has(s, "\"keys_owner\":\"search\""));
    uiapp_reset_for_test();
}

int main()
{
    CHECK(web_api() == 0);                        // the shared units are linked without the block web: `hello` then says nothing of a page
    run(4);
    run(MANY);
    DONE("test_webstate");
}
