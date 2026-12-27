// T305 (docs/specs/T305-power-cycle-power-off-menu.md): Power cycle and Power off of every core app, on the made-up core TEST with a hotkey map.
// S1 F8 System > Actions has the two rows after the ways back; RETURN asks "<action>?", RETURN runs the operation once (media first, then the ESP32 command
// without waiting: 0x13 power cycle, 0x0F power off), ESC returns to the row. S3 both are rows of the Hotkeys page with no key in a fresh map; a learned key
// (T207, pressed) raises the same question when the menu opens. S5 ESC or any other key at the question runs nothing.
#include <string>
#include <strings.h>
#include "check.h"
#include "fakes.h"
#include "test_core.h"
#include "menuctl.h"
#include "hotkeys.h"
#include "power.h"
#include "settings.h"
#include "keyboard.h"
#include "contrib.h"
#include "ops_glue.h"
#include "rest.h"
#include "httpreq.h"
#include "uiapp.h"

enum { CTRL = 58, KF = 21, KO = 38, KR = 17, KPLUS = 40, KMINUS = 43, KP = 41 };

static int g_sent;
static uint8_t g_cmd;
static int g_timeout = -99;
static int g_asked;                          // CMD_IDENTIFY: the module is asked before a command goes out (review: a blind send says "sent" with no module)
static bool g_module = true;
static bool g_busy;                          // third review: hw_esp32_rpc's -3, no free reply slot (or send buffer)
static int fake_rpc(uint8_t cmd, const uint8_t *, int nargs, uint8_t *reply, int maxreply, int timeout_ms)
{
    if (cmd == POWER_ESP_IDENTIFY) {
        g_asked++;
        CHECK(timeout_ms > 0 && timeout_ms <= 500 && reply && maxreply >= 9);      // the answer is waited for, at most half a second (the host's wifi_detect)
        if (g_busy) {
            return -3;
        }
        if (!g_module) {
            return -1;                                             // hw_esp32_rpc: no answer in time
        }
        static const uint8_t id[] = { POWER_ESP_IDENTIFY, 0, 1, 0, 1, 0, 14, 0, 'U', '6', '4', 0 };
        memcpy(reply, id, sizeof(id));
        return (int)sizeof(id);
    }
    g_sent++;
    g_cmd = cmd;
    g_timeout = timeout_ms;
    return nargs == 0 ? 0 : -2;
}

// review: POST /v1/ops/board.power_* goes through the real REST path and the UI service's list of destructive operations (uiapp.cc), as on the board
static bool g_ui;
static MenuCtl *g_m;
static void pl_lock(void) {}
static void pl_unlock(void) {}
static bool pl_ui(void) { return g_ui; }
static void pump() { bool was = g_ui; g_ui = true; uiapp_pass(false); g_ui = was; }
static void pl_sleep(int) { pump(); }
static int pl_entropy(uint8_t *o, int n) { for (int i = 0; i < n && i < 12; i++) o[i] = (uint8_t)(i * 7 + 3); return n < 12 ? n : 12; }
static const UiAppPlatform PLAT = { pl_lock, pl_unlock, pl_ui, pl_sleep, pl_entropy };
static bool env_open(void *) { return true; }
static void env_do_open(void *) {}
static void env_key(void *, int k) { g_m->key(k); }
static void env_intent(void *, const MenuIntent *in) { g_m->apply(*in); }
static bool env_false(void *) { return false; }
static MenuCtl *env_active(void *) { return g_m; }
static std::string post_op(CoreCtx *c, const char *op, int *status)
{
    std::string raw = std::string("POST /v1/ops/") + op + " HTTP/1.1\r\nHost: board\r\nContent-Length: 2\r\nContent-Type: application/json\r\n\r\n{}";
    HttpReq *q = new HttpReq;
    http_init(q);
    q->plan = [](void *u, HttpReq *h) { return rest_body_plan((CoreCtx *)u, h); };
    q->plan_user = c;
    http_feed(q, raw.data(), (int)raw.size());
    static char out[4096];
    bool ws = false;
    int n = q->state == HS_READY ? rest_serve(c, *q, out, sizeof(out), &ws) : -1;
    http_release(q);
    delete q;
    *status = n > 12 ? atoi(out + 9) : -1;
    return n > 0 ? std::string(out, n) : std::string();
}

static const HkSpec g_spec = { { CTRL, HK_NONE, { HK_RESTORE, KPLUS, KMINUS, KR, HK_NONE, KP, HK_NONE } }, 0, 0, 0 };

struct MHost : MenuHost {
    void info(int, char *o, int) { o[0] = 0; }
    bool return_to_host(char *m, int n) { snprintf(m, n, "no"); return false; }
};

struct Rig {
    FakeIo io; FakeFs fs; CoreCtx c; Settings *st; CoreDesc d; Setting store[SETTINGS_MAX];
    Rig()
    {
        memset(&c, 0, sizeof(c));
        d = testcore::desc;
        d.hotkeys = &g_spec;
        CHECK(!hk_extend(&d, &d, store));
        c.desc = &d; c.io = &io; c.fs = &fs; c.started = true;
        st = new Settings(d.settings, d.nsettings, d.store, &fs, "/sd/cores/power.cfg", 0);
        st->load();
        c.settings = st;
        hk_apply(&c);
    }
};

int main()
{
    power_attach(fake_rpc);
    Rig g;
    MHost host;
    MenuCtl *m = new MenuCtl(&g.c, &host);
    m->open();
    auto text = [&](int i, int which) { char l[200], r[100], sb[200]; bool act; m->row(i, l, 200, r, 100, &act, sb, 200); return std::string(which == 0 ? l : which == 1 ? r : sb); };
    auto seek = [&](const char *label) { for (int n = 0; n < 30; n++) m->key(KEY_UP); for (int n = 0; n < 60 && text(m->selected(), 0) != label; n++) m->key(KEY_DOWN); CHECK_STR(text(m->selected(), 0).c_str(), label); };

    // ---- S1: the rows of F8 System > Actions, in order (T366: Restart core left it for F1): Return to host menu, Power cycle, Power off, then Network
    int fa = -1, ft = -1;
    for (int a = 0; a < m->tree().nareas; a++) {
        if (!strcmp(m->tree().a[a].key, "F8")) {
            fa = a;
            ft = 0;
        }
    }
    CHECK(fa >= 0);
    {
        const MenuTab &tb = m->tree().a[fa].tabs[ft];
        int at = -1;
        for (int i = 0; i < tb.count; i++) {
            if (m->tree().e[tb.first + i].kind == EK_POWER_CYCLE) at = i;
        }
        CHECK_EQ(at, 2);
        CHECK_EQ(m->tree().e[tb.first].kind, EK_HEADING);
        CHECK_STR(m->tree().e[tb.first].label, "Actions");
        const MenuTab &home = m->tree().a[0].tabs[0];             // T366 S1: the first two rows of F1
        CHECK_EQ(m->tree().e[home.first].kind, EK_RESET);
        CHECK_STR(m->tree().e[home.first].label, "Reset");
        CHECK_EQ(m->tree().e[home.first + 1].kind, EK_RESTART_CORE);
        CHECK_STR(m->tree().e[home.first + 1].label, "Restart Core");
        m->key(KEY_F1);                                           // RETURN on Reset: the machine is reset and the menu closes, or it would stand behind the open menu
        CHECK_EQ(m->key(KEY_RETURN), MenuCtl::R_CLOSE);
        m->key(KEY_F8);
        CHECK_EQ(m->tree().e[tb.first + at - 1].kind, EK_RETURN_HOST);
        CHECK_STR(m->tree().e[tb.first + at].label, "Power cycle");
        CHECK_EQ(m->tree().e[tb.first + at + 1].kind, EK_POWER_OFF);
        CHECK_STR(m->tree().e[tb.first + at + 1].label, "Power off");
        CHECK_EQ(m->tree().e[tb.first + at + 2].kind, EK_HEADING);
        CHECK_STR(m->tree().e[tb.first + at + 2].label, "Network");
    }
    m->key(KEY_F8);
    CHECK_EQ(m->area(), fa);
    seek("Power cycle");
    CHECK_STR(text(m->selected(), 1).c_str(), "");                               // R5: the name only, no value, no second line
    CHECK_STR(text(m->selected(), 2).c_str(), "");
    // RETURN asks; ESC returns to the row and runs nothing (S5)
    m->key(KEY_RETURN);
    CHECK(m->entering());
    CHECK_STR(text(m->selected(), 0).c_str(), "Power cycle?");
    CHECK_STR(text(m->selected(), 1).c_str(), "RETURN yes   <- no");
    m->key(KEY_ESCAPE);
    CHECK(!m->entering());
    CHECK_EQ(g_sent, 0);
    CHECK_STR(text(m->selected(), 0).c_str(), "Power cycle");
    // S5: any other key at the question runs nothing (the question stays until RETURN or ESC; an F key leaves it)
    m->key(KEY_RETURN);
    m->key('x'); m->key(KEY_DOWN); m->key(KEY_LEFT); m->key(' ');
    CHECK_EQ(g_sent, 0);
    CHECK_STR(text(m->selected(), 0).c_str(), "Power cycle?");
    m->key(KEY_F1);
    CHECK(!m->entering());
    CHECK_EQ(g_sent, 0);
    // RETURN, RETURN: the operation once, the reboot command, no answer waited for
    m->key(KEY_F8);
    seek("Power cycle");
    m->key(KEY_RETURN);
    m->key(KEY_RETURN);
    // third review: the RETURN puts the line up and runs nothing yet (the loop draws the line in this pass); a pass with a key still waits, the next quiet one runs it
    CHECK(!m->entering());
    CHECK(!m->status_bad());
    CHECK_STR(m->status(), "Checking the ESP32 control module...");
    CHECK_EQ(g_asked, 0);
    CHECK_EQ(g_sent, 0);
    m->pump(false);
    CHECK_EQ(g_asked, 0);
    m->pump(true);
    CHECK_EQ(g_sent, 1);
    CHECK_EQ(g_asked, 1);                                                         // the module answered first
    CHECK_EQ(g_cmd, POWER_ESP_REBOOT);
    CHECK_EQ(g_timeout, 0);
    CHECK(!m->status_bad() && std::string(m->status()).find("Power cycle sent") != std::string::npos);
    m->pump(true);                                                                // once
    CHECK_EQ(g_sent, 1);
    CHECK_EQ(g_asked, 1);
    // review: no module answers - nothing is sent, the status line says so
    g_module = false;
    m->key(KEY_RETURN);
    m->key(KEY_RETURN);
    m->pump(true);
    CHECK_EQ(g_asked, 2);
    CHECK_EQ(g_sent, 1);
    CHECK(m->status_bad() && std::string(m->status()).find("Power cycle not sent: the ESP32 control module did not answer") != std::string::npos);
    // third review: no free reply slot (hw_esp32_rpc -3) is said as such, not as a module that did not answer; nothing is sent
    g_busy = true;
    m->key(KEY_RETURN);
    m->key(KEY_RETURN);
    m->pump(true);
    CHECK_EQ(g_asked, 3);
    CHECK_EQ(g_sent, 1);
    CHECK(m->status_bad() && std::string(m->status()).find("Power cycle not sent: the link to the ESP32 control module is busy") != std::string::npos);
    g_busy = false;
    g_module = true;
    // Power off: the same question, the power-off command
    seek("Power off");
    m->key(KEY_RETURN);
    CHECK_STR(text(m->selected(), 0).c_str(), "Power off?");
    m->key(KEY_ESCAPE);
    CHECK_EQ(g_sent, 1);
    m->key(KEY_RETURN);
    m->key(KEY_RETURN);
    m->pump(true);
    CHECK_EQ(g_sent, 2);
    CHECK_EQ(g_cmd, POWER_ESP_OFF);
    CHECK_EQ(g_timeout, 0);
    CHECK(std::string(m->status()).find("Power off sent") != std::string::npos);
    // third review: the menu is left before the quiet pass: the confirmed operation does not run later
    const int sl = g_sent, al = g_asked;
    m->key(KEY_RETURN);
    m->key(KEY_RETURN);
    m->leave();
    m->open();
    m->pump(true);
    CHECK_EQ(g_sent, sl);
    CHECK_EQ(g_asked, al);
    m->key(KEY_F8);

    // ---- S3: a fresh map has no key for them; the Hotkeys page lists both with Off
    CHECK_EQ(hk_current().nsys, HK_NSYS);
    CHECK_EQ(hk_current().sys[HKS_POWER_CYCLE], HK_NONE);
    CHECK_EQ(hk_current().sys[HKS_POWER_OFF], HK_NONE);
    const int ic = g.st->find("Hotkey power cycle"), io = g.st->find("Hotkey power off");
    CHECK(ic >= 0 && io >= 0);
    CHECK_EQ(g.st->value(ic), 0);
    CHECK_EQ(g.st->value(io), 0);
    int pa = -1, pp = -1;
    for (int a = 0; a < m->tree().nareas && pa < 0; a++)
        for (int t = 0; t < m->tree().a[a].ntabs; t++) {
            const MenuTab &tb = m->tree().a[a].tabs[t];
            if (tb.page && tb.count > 0 && m->tree().e[tb.first].kind == EK_SETTING && !strcasecmp(g.d.settings[m->tree().e[tb.first].index].key, HK_KEY_MOD)) { pa = a; pp = tb.parent; break; }
        }
    CHECK(pa >= 0 && pp >= 0);
    static const int fkeys[8] = { KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6, KEY_F7, KEY_F8 };
    m->key(fkeys[m->tree().a[pa].key[1] - '1']); m->key('0' + m->tree().a[pa].tabs[pp].n);
    seek("Hotkeys"); m->key(KEY_RETURN);
    CHECK_STR(text(0, 0).c_str(), "Modifier");
    seek("Power cycle");
    CHECK_STR(text(m->selected(), 1).c_str(), "Off");
    seek("Power off");
    CHECK_STR(text(m->selected(), 1).c_str(), "Off");
    // learned by pressing (T207): F for Power cycle, O for Power off, kept in the .cfg
    auto press = [&](int k) { g.io.key(k, true); g.io.delay_ms(20); m->pump(true); };
    auto release = [&](int k) { g.io.key(k, false); g.io.delay_ms(20); m->pump(true); };
    seek("Power cycle"); m->key(KEY_RETURN); CHECK(m->learning()); press(KF); release(KF);
    CHECK(!m->learning());
    seek("Power off"); m->key(KEY_RETURN); CHECK(m->learning()); press(KO); release(KO);
    CHECK_EQ(hk_current().sys[HKS_POWER_CYCLE], KF);
    CHECK_EQ(hk_current().sys[HKS_POWER_OFF], KO);
    CHECK(g.fs.text("/sd/cores/power.cfg").find("Hotkey power cycle=F") != std::string::npos);
    CHECK(g.fs.text("/sd/cores/power.cfg").find("Hotkey power off=O") != std::string::npos);
    // a key another hotkey has is refused, naming it (T207 D2)
    seek("Power off"); m->key(KEY_RETURN); press(KR); release(KR);
    CHECK_EQ(hk_current().sys[HKS_POWER_OFF], KO);
    CHECK(m->status_bad() && std::string(m->status()).find("Reset") != std::string::npos);
    // the core runs, the menu is closed: CTRL + F fires the action, nothing runs, the menu is asked to open with the question
    m->leave();
    HkLoop lp;
    auto fire = [&](int k) {
        uint32_t f = 0;
        g.io.key(CTRL, true); g.io.key(k, true);
        for (int i = 0; i < 5; i++) { g.io.delay_ms(10); f |= lp.poll(&g.c); }
        g.io.key(k, false); g.io.key(CTRL, false);
        for (int i = 0; i < 3; i++) { g.io.delay_ms(10); lp.poll(&g.c); }
        return f;
    };
    uint32_t f = fire(KF);
    CHECK_EQ(f, 1u << (HK_SYS_BIT + HKS_POWER_CYCLE));
    char line[64];
    CHECK(lp.perform(&g.c, f, line, sizeof(line)));
    CHECK_EQ(g.c.want_ask, EK_POWER_CYCLE);
    CHECK_EQ(g_sent, 2);
    m->open();                                                                      // the loop opens the menu (run.cc): F8 System, the row selected, its question up
    CHECK_EQ(g.c.want_ask, 0);
    CHECK_EQ(m->area(), fa);
    CHECK(m->entering());
    CHECK_STR(text(m->selected(), 0).c_str(), "Power cycle?");
    m->key('x');                                                                    // S5
    CHECK_EQ(g_sent, 2);
    m->key(KEY_ESCAPE);
    CHECK_EQ(g_sent, 2);
    CHECK_STR(text(m->selected(), 0).c_str(), "Power cycle");
    m->leave();
    f = fire(KO);
    CHECK_EQ(f, 1u << (HK_SYS_BIT + HKS_POWER_OFF));
    CHECK(lp.perform(&g.c, f, line, sizeof(line)));
    m->open();
    CHECK_STR(text(m->selected(), 0).c_str(), "Power off?");
    m->key(KEY_RETURN);
    m->pump(true);
    CHECK_EQ(g_sent, 3);
    CHECK_EQ(g_cmd, POWER_ESP_OFF);
    // the keys are hidden from the core while the modifier is held, as every hotkey's (the host's mask registers)
    {
        uint8_t r[11];
        hk_regs(hk_current(), r);
        uint64_t mk = 0;
        for (int i = 0; i < 8; i++) mk |= (uint64_t)r[2 + i] << (8 * i);
        CHECK(((mk >> KF) & 1) && ((mk >> KO) & 1));
    }
    // ---- review: POST /v1/ops/board.power_cycle and board.power_off answer 202 "asked" and run nothing: the question stands on the screen, no answer sends nothing
    {
        g_m = m;
        m->leave();
        m->open();
        UiAppEnv env = { 0, env_open, env_do_open, env_key, env_intent, env_false, env_false, env_active };
        uiapp_reset_for_test();
        g_ui = true; uiapp_init(&g.c, &env, &PLAT); g_ui = false;
        const char *ops[] = { POWER_OP_CYCLE, POWER_OP_OFF }, *qs[] = { "Power cycle?", "Power off?" };
        for (int i = 0; i < 2; i++) {
            const int s0 = g_sent, a0 = g_asked;
            int st = 0;
            std::string rs = post_op(&g.c, ops[i], &st);
            CHECK_EQ(st, 202);
            CHECK(rs.find("\"r\":\"asked\"") != std::string::npos || (printf("reply: %s\n", rs.c_str()), false));
            pump();
            CHECK(m->entering());
            CHECK_STR(text(m->selected(), 0).c_str(), qs[i]);                         // the screen asks with the row's words
            CHECK_EQ(g_sent, s0);                                                       // nothing sent, the module not even asked
            CHECK_EQ(g_asked, a0);
            m->key(KEY_ESCAPE);                                                         // the person says no: still nothing
            pump();
            CHECK_EQ(g_sent, s0);
            CHECK_EQ(g_asked, a0);
        }
        uiapp_reset_for_test();
    }
    // ---- review: a core whose own tree has a row Power cycle in F8 System (TRX64-Ultimate's menu.toml has both) shows that row, not the base's too; the base's
    // Power off stays, the other fixed rows too. The same rule takes the base's hotkey row of Power cycle out and gives that action no key (a stored one included);
    // the Power off hotkey row stays and its key counts. A fresh core (nothing contributed) keeps both rows of each kind.
    {
        static const LibNodeDecl own[] = { { "F8/expert/actions", LN_OP, "Power cycle", "fx.power_cycle", 0, 1 } };
        static LibRecord rec;
        memset(&rec, 0, sizeof(rec));
        rec.nodes = own; rec.nnodes = 1;
        const Contributor cs[] = { { "fx", CR_LIB, &rec } };
        struct Counts { int cycle_label, cycle_fixed, off_fixed, restart, hk_cycle, hk_off; };
        auto count = [&](const CoreDesc &md, const MenuMerge *mm) {
            MenuTree *t = new MenuTree;
            menu_build(&md, t, true, mm);
            Counts n = { 0, 0, 0, 0, 0, 0 };
            for (int a = 0; a < t->nareas; a++) {
                for (int b = 0; b < t->a[a].ntabs; b++) {
                    const MenuTab &tb = t->a[a].tabs[b];
                    for (int i = 0; i < tb.count; i++) {
                        const MenuEntry &e = t->e[tb.first + i];
                        if (!strcmp(t->a[a].key, "F8") && b == 0) {
                            n.cycle_label += !strcmp(e.label, "Power cycle");
                            n.cycle_fixed += e.kind == EK_POWER_CYCLE;
                            n.off_fixed += e.kind == EK_POWER_OFF;
                            n.restart += e.kind == EK_RESTART_CORE;
                        }
                        if (e.kind == EK_SETTING) {
                            n.hk_cycle += !strcasecmp(md.settings[e.index].key, "Hotkey power cycle");
                            n.hk_off += !strcasecmp(md.settings[e.index].key, "Hotkey power off");
                        }
                    }
                }
            }
            delete t;
            return n;
        };
        CoreCtx c2;
        memset(&c2, 0, sizeof(c2));
        FakeIo io2; FakeFs fs2;
        c2.desc = &g.d; c2.io = &io2; c2.fs = &fs2;
        OpRegistry *reg = ops_of(&c2);
        reg->contributor("fx");
        reg->add_op("fx.power_cycle", 0, 0, [](CoreCtx *, const OpArgs &, OpOut &) { return (int)OPE_OK; });
        // a fresh core: both F8 rows, both hotkey rows
        MenuMerge *m0 = new MenuMerge;
        static CoreDesc fresh;
        CHECK_EQ(contrib_merge(&g.d, 0, 0, 0, 0, reg, &fresh, m0), 0);
        CHECK(menu_fixed_stands(m0, EK_POWER_CYCLE) && menu_fixed_stands(m0, EK_POWER_OFF));
        Counts n0 = count(fresh, m0);
        CHECK_EQ(n0.cycle_fixed, 1);
        CHECK_EQ(n0.off_fixed, 1);
        CHECK_EQ(n0.hk_cycle, 1);
        CHECK_EQ(n0.hk_off, 1);
        // its own Power cycle node
        MenuMerge *mm = new MenuMerge;
        static CoreDesc merged;
        CHECK_EQ(contrib_merge(&g.d, 0, 0, cs, 1, reg, &merged, mm), 0);
        CHECK(!menu_fixed_stands(mm, EK_POWER_CYCLE) && menu_fixed_stands(mm, EK_POWER_OFF));
        Counts n1 = count(merged, mm);
        CHECK_EQ(n1.cycle_label, 1);                                                  // one row of that label: the core's
        CHECK_EQ(n1.cycle_fixed, 0);
        CHECK_EQ(n1.off_fixed, 1);
        CHECK_EQ(n1.restart, 0);                 // T366: it stands in F1
        CHECK_EQ(n1.hk_cycle, 0);                                                     // no base hotkey row for it
        CHECK_EQ(n1.hk_off, 1);
        // a key stored for it (a .cfg from before) is not a key: only Power off's counts
        Settings *s2 = new Settings(merged.settings, merged.nsettings, merged.store, &fs2, "/sd/cores/own.cfg", 0);
        s2->load();
        c2.desc = &merged; c2.settings = s2; c2.merge = mm;
        const int jc = s2->find("Hotkey power cycle"), jo = s2->find("Hotkey power off");
        CHECK(jc >= 0 && jo >= 0);
        s2->set(jc, KF + 1);
        s2->set(jo, KO + 1);
        HkMap hm = hk_map_of(&c2);
        CHECK_EQ(hm.sys[HKS_POWER_CYCLE], HK_NONE);
        CHECK_EQ(hm.sys[HKS_POWER_OFF], KO);
        c2.merge = m0;                                                                // the fresh core: both keys count
        hm = hk_map_of(&c2);
        CHECK_EQ(hm.sys[HKS_POWER_CYCLE], KF);
        CHECK_EQ(hm.sys[HKS_POWER_OFF], KO);
        // third review: the core's own row went (its library refused), the stored key of Power cycle is back; it never doubles a key learned meanwhile: not a
        // fixed action's (F for Volume up, learned while Power cycle had no key), not an earlier system action's (O stored for both: Power cycle keeps it)
        const int jv = s2->find("Hotkey volume up");
        CHECK(jv >= 0);
        s2->set(jv, KF + 1);
        hm = hk_map_of(&c2);
        CHECK_EQ(hm.act[HKA_VOL_UP], KF);
        CHECK_EQ(hm.sys[HKS_POWER_CYCLE], HK_NONE);
        CHECK_EQ(hm.sys[HKS_POWER_OFF], KO);
        s2->set(jc, KO + 1);
        hm = hk_map_of(&c2);
        CHECK_EQ(hm.sys[HKS_POWER_CYCLE], KO);
        CHECK_EQ(hm.sys[HKS_POWER_OFF], HK_NONE);
        // third review: only a node of the row's kind that always shows replaces a fixed row. A Power cycle with a when_state (greyed while it does not hold), a
        // Power off with a `hide`, a state line "Restart core" and an op node "ROMs" leave the base's rows; a state line "Build" replaces that status line.
        {
            reg->add_state("fx.state", [](CoreCtx *) -> const char * { return ""; });
            static const LibNodeDecl cond[] = {
                { "F8/expert/actions", LN_OP, "Power cycle", "fx.power_cycle", 0, 1, "fx.state != x", 0, "c1" },
                { "F8/expert/actions", LN_OP, "Power off", "fx.power_cycle", 0, 2, 0, 0, "c2", 0, 0, false, "hide=fx.state" },
                { "F8/expert", LN_STATE, "Restart core", 0, "fx.state", 3, 0, 0, "c3" },
                { "F8/expert", LN_STATE, "Build", 0, "fx.state", 4, 0, 0, "c4" },
                { "F8/expert", LN_OP, "ROMs", "fx.power_cycle", 0, 5, 0, 0, "c5" },
            };
            static LibRecord crec;
            memset(&crec, 0, sizeof(crec));
            crec.nodes = cond; crec.nnodes = 5;
            const Contributor cc[] = { { "fx", CR_LIB, &crec } };
            MenuMerge *mc = new MenuMerge;
            static CoreDesc cmerged;
            CHECK_EQ(contrib_merge(&g.d, 0, 0, cc, 1, reg, &cmerged, mc), 0);
            CHECK_EQ(mc->nnodes, 5);
            CHECK(menu_fixed_stands(mc, EK_POWER_CYCLE) && menu_fixed_stands(mc, EK_POWER_OFF));
            MenuTree *t = new MenuTree;
            menu_build(&cmerged, t, true, mc);
            int fixed[EK_POWER_OFF + 1] = { 0 }, build_info = 0, roms_info = 0;
            for (int a = 0; a < t->nareas; a++) {
                if (strcmp(t->a[a].key, "F8")) continue;
                const MenuTab &tb = t->a[a].tabs[0];
                for (int i = 0; i < tb.count; i++) {
                    const MenuEntry &e = t->e[tb.first + i];
                    if (e.kind <= EK_POWER_OFF) fixed[e.kind]++;
                    build_info += e.kind == EK_INFO && !strcmp(e.label, "Build");
                    roms_info += e.kind == EK_INFO && !strcmp(e.label, "ROMs");
                }
            }
            CHECK_EQ(fixed[EK_POWER_CYCLE], 1);
            CHECK_EQ(fixed[EK_POWER_OFF], 1);
            CHECK_EQ(fixed[EK_RESTART_CORE], 0);      // T366: it stands in F1
            CHECK_EQ(build_info, 0);
            CHECK_EQ(roms_info, 1);
            Counts nc = count(cmerged, mc);
            CHECK_EQ(nc.hk_cycle, 1);
            CHECK_EQ(nc.hk_off, 1);
            delete t; delete mc;
        }
        delete s2; delete mm; delete m0; delete c2.ops;
    }
    DONE("test_power");
}
