// T389 S3, S4, S6 for a core: a copy started by POST /v1/ops with the menu closed runs as a job, asks over a file that is there (yes, no, all), is cancelled; a delete asks first; the questions of an
// operation (a text, a hidden text) are answered by a client.
#include <string>
#include <strings.h>
#include <unistd.h>
#include "check.h"
#include "fakes.h"
#include "test_core.h"
#include "menuctl.h"
#include "libfiles.h"
#include "settings.h"
#include "keyboard.h"
#include "ops_glue.h"
#include "rest.h"
#include "httpreq.h"
#include "rpc.h"
#include "uiapp.h"
#include "contrib.h"
#include "textgrid.h"

static bool g_ui, g_open;
static MenuCtl *g_m;
static void nothing(void) {}
static bool on_ui(void) { return g_ui; }
static void pump() { bool was = g_ui; g_ui = true; uiapp_pass(false); g_ui = was; }
static void sleep_ms(int) { pump(); }
static const UiAppPlatform PLAT = { nothing, nothing, on_ui, sleep_ms };
static bool no(void *) { return false; }
struct MHost : MenuHost {
    void info(int, char *o, int) { o[0] = 0; }
    bool return_to_host(char *m, int n) { snprintf(m, n, "no"); return false; }
};

static std::string http(CoreCtx *c, const char *method, const char *path, const std::string &body = "")
{
    std::string raw = std::string(method) + " " + path + " HTTP/1.1\r\nHost: board\r\nContent-Length: " + std::to_string(body.size()) + "\r\nContent-Type: application/json\r\n\r\n" + body;
    HttpReq *q = new HttpReq;
    http_init(q);
    q->plan = [](void *u, HttpReq *h) { return rest_body_plan((CoreCtx *)u, h); };
    q->plan_user = c;
    http_feed(q, raw.data(), (int)raw.size());
    static char out[16384];
    bool ws = false;
    int n = q->state == HS_READY ? rest_serve(c, *q, out, sizeof(out), &ws) : -1;
    http_release(q);
    delete q;
    return n > 0 ? std::string(out, n) : std::string();
}
static bool has(const std::string &s, const char *t) { bool r = s.find(t) != std::string::npos; if (!r) printf("not in: %s\n", s.c_str()); return r; }

static std::string g_answer;
// a text grid of an application, as in test_apptext
static void none(void) { }
static int cols80(void) { return 80; }
static int one(void) { return 1; }
static const char *empty_line(int) { return ""; }
static int normal(int) { return TG_NORMAL; }
static int zero(void) { return 0; }
static void cursor(int *x, int *y) { *x = *y = 0; }
static uint32_t sig1(void) { return 1; }
static const TextGrid g_grid = { sizeof(TextGrid), none, cols80, one, empty_line, normal, zero, cursor, sig1, 0, 0 };
static const void *find_export(const char *name, uint32_t, uint32_t *size)
{
    if (strcmp(name, "textgrid")) return 0;
    *size = sizeof(g_grid);
    return &g_grid;
}
static int key_op(CoreCtx *, const OpArgs &, OpOut &o) { o.msg[0] = 0; return OPE_OK; }
static int op_ask(CoreCtx *c, const OpArgs &a, OpOut &o)
{
    if (a.i(0) == 0) {
        ops_ask_text(c, "t.ask", 1, "Password", 40, true, true);
        return OPE_OK;
    }
    g_answer = a.s(1);
    snprintf(o.msg, o.msglen, "taken");
    return OPE_OK;
}
static const ArgSpec ask_args[] = { ARG_INT("phase", 0, 9), ARG_STRING("answer", 60) };

int main()
{
    FakeIo io; FakeFs fs; CoreCtx c; MHost host;
    memset(&c, 0, sizeof(c));
    c.desc = &testcore::desc; c.io = &io; c.fs = &fs; c.started = true;
    c.settings = new Settings(testcore::desc.settings, testcore::desc.nsettings, testcore::desc.store, &fs, "/sd/cores/t.cfg", 0);
    c.settings->load();
    std::string big(400000, 'x');
    fs.save("/usb0/a.d64", big.data(), (uint32_t)big.size());
    fs.save("/usb0/dir/one.prg", "1", 1);
    fs.save("/usb0/dir/two.prg", "2", 1);
    fs.mkdir("/usb1"); fs.mkdir("/usb1/t");
    ops_of(&c)->contributor("t");
    ops_of(&c)->add_op("t.ask", ask_args, 2, op_ask);
    g_m = new MenuCtl(&c, &host);
    static const UiAppEnv env = { 0, [](void *) { return g_open; }, [](void *) { g_open = true; g_m->open(); }, [](void *, int k) { g_m->key(k); }, [](void *, const MenuIntent *in) { g_m->apply(*in); },
                                  no, no, [](void *) { return g_m; } };
    uiapp_init(&c, &env, &PLAT);
    auto intent = [&](const char *js) { return http(&c, "POST", "/v1/ui/intent", js); };
    auto state = [&] { pump(); return http(&c, "GET", "/v1/ui/state"); };
    auto run = [&] { for (int i = 0; i < 60; i++) pump(); };
    auto answer = [&](const char *choice) { return intent(("{\"do\":\"answer\",\"q\":\"" + std::string(rest_uic->q_open ? rest_uic->q_id : "none") + "\",\"choice\":\"" + choice + "\"}").c_str()); };

    // S6: menu closed, the answer is a job, the progress is read, the machine is not held, a second job is busy
    std::string r = http(&c, "POST", "/v1/ops/files.copy", "{\"from\":\"/usb0/a.d64\",\"to\":\"/usb1/t\"}");
    CHECK(has(r, "\"code\":0") && has(r, "\"job\":\"j1\""));
    pump(); pump(); pump();
    r = state();
    CHECK(has(r, "\"total\":100") && has(r, "Copying a.d64"));
    CHECK(!g_open && !c.frozen && !c.paused);
    CHECK(has(http(&c, "POST", "/v1/ops/files.move", "{\"from\":\"/usb0/a.d64\",\"to\":\"/usb1/x\"}"), " 503 "));
    CHECK(has(intent("{\"do\":\"cancel\",\"job\":\"j1\"}"), "taken"));
    run();
    CHECK(!libfiles_job() && !g_m->busy() && !g_open && fs.open_files == 0);
    CHECK(!fs.files.count("/usb1/t/a.d64"));
    // to its end
    http(&c, "POST", "/v1/ops/files.copy", "{\"from\":\"/usb0/a.d64\",\"to\":\"/usb1/t/\"}");
    run();
    CHECK_EQ((int)fs.files["/usb1/t/a.d64"].size(), 400000);

    // S3: the target is there: yes, no, all; the menu opens for the question; a second answer is gone
    fs.save("/usb1/t/dir/one.prg", "old", 3);
    fs.save("/usb1/t/dir/two.prg", "old", 3);
    http(&c, "POST", "/v1/ops/files.copy", "{\"from\":\"/usb0/dir\",\"to\":\"/usb1/t\"}");
    run();
    r = state();
    CHECK(g_open && has(r, "one.prg is there already") && has(r, "\"all\""));
    CHECK(has(intent("{\"do\":\"answer\",\"q\":\"q1\",\"choice\":\"no\"}"), "taken"));
    CHECK(has(intent("{\"do\":\"answer\",\"q\":\"q1\",\"choice\":\"yes\"}"), "gone"));
    run();
    CHECK(has(state(), "two.prg is there already"));
    CHECK(has(intent("{\"do\":\"answer\",\"q\":\"q2\",\"choice\":\"all\"}"), "taken"));
    run();
    CHECK_EQ((int)fs.files["/usb1/t/dir/one.prg"].size(), 3);
    CHECK_EQ((int)fs.files["/usb1/t/dir/two.prg"].size(), 1);
    // the board answers: A is all
    http(&c, "POST", "/v1/ops/files.copy", "{\"from\":\"/usb0/dir\",\"to\":\"/usb1/t\"}");
    run();
    g_ui = true;                                         // the board's keys come in on the UI task
    uiapp_local_key('a');                                // typed ahead: it answers nothing
    uiapp_local_key(KEY_RETURN);
    g_ui = false;
    run();
    CHECK_EQ((int)fs.files["/usb1/t/dir/one.prg"].size(), 3);
    CHECK(libfiles_job() && rest_uic->q_open);
    io.t += 1100;
    g_ui = true;
    uiapp_local_key('x');                                // typing: the second starts again
    uiapp_local_key(KEY_RETURN);
    g_ui = false;
    run();
    CHECK(libfiles_job() && rest_uic->q_open);
    io.t += 1100;
    g_ui = true;
    uiapp_local_key('a');
    g_ui = false;
    run();
    CHECK_EQ((int)fs.files["/usb1/t/dir/one.prg"].size(), 1);
    CHECK(!libfiles_job());
    // onto itself: refused, the file stays
    CHECK(has(http(&c, "POST", "/v1/ops/files.copy", "{\"from\":\"/usb0/a.d64\",\"to\":\"/usb0/A.D64\"}"), "itself"));
    CHECK_EQ((int)fs.files["/usb0/a.d64"].size(), 400000);

    // S4: delete asks by its name; no leaves the file, yes takes it
    r = http(&c, "POST", "/v1/ops/files.delete", "{\"path\":\"/usb1/t/a.d64\"}");
    CHECK(has(r, " 202 ") && has(state(), "Delete a.d64?"));
    // an answer that does not name the question is refused; the question stays open and nothing is deleted
    CHECK(has(intent("{\"do\":\"answer\",\"choice\":\"yes\"}"), "names it"));
    run();
    CHECK(fs.files.count("/usb1/t/a.d64") && rest_uic->q_open);
    CHECK(has(answer("no"), "taken"));
    run();
    CHECK(fs.files.count("/usb1/t/a.d64"));
    CHECK(has(http(&c, "POST", "/v1/ops/files.delete", "{\"path\":\"/usb1/t/a.d64\"}"), "asked"));
    answer("yes");
    run();
    CHECK(!fs.files.count("/usb1/t/a.d64"));

    fflush(stdout);
    FILE *tmp = tmpfile();
    const int so = dup(1);
    dup2(fileno(tmp), 1);
    // S3: a hidden text of an operation: reported with its kind, never shown, taken from the client
    OpResult res;
    OpIn in[2] = { in_int("phase", 0), in_str("answer", "") };
    ops_call(&c, "t.ask", in, 2, &res);
    CHECK(g_m->take_prompt());
    r = state();
    CHECK(has(r, "\"kind\":\"text\"") && has(r, "\"hidden\":true") && has(r, "Password"));
    g_m->replace_text("geheim");
    CHECK(state().find("geheim") == std::string::npos);
    CHECK(has(intent("{\"do\":\"answer\",\"text\":\"s3cret/x\"}"), "taken"));
    CHECK_STR(g_answer.c_str(), "s3cret/x");
    CHECK(state().find("s3cret") == std::string::npos);
    CHECK(has(intent("{\"do\":\"history\",\"dir\":\"prev\"}"), "gone"));
    // no log line of the UI service and no event names the hidden text (stdout is the log: uiapp.cc p_log)
    fflush(stdout);
    dup2(so, 1);
    std::string log;
    {
        rewind(tmp);
        char l[2000];
        while (fgets(l, sizeof(l), tmp)) log += l;
        fclose(tmp);
    }
    printf("%s", log.c_str());
    CHECK(log.find("[ui] answer") != std::string::npos);
    CHECK(log.find("s3cret") == std::string::npos && log.find("geheim") == std::string::npos);
    std::string ev;
    for (int i = 0; i < UIC_EVENTS; i++) ev += std::string(rest_uic->ev[i].text) + "\n";
    CHECK(ev.find("ask") != std::string::npos);
    CHECK(ev.find("s3cret") == std::string::npos && ev.find("geheim") == std::string::npos);

    // a cancel while the question is up: what was there stays as it was, nothing is left behind
    fs.save("/usb1/t/dir/one.prg", "old", 3);
    http(&c, "POST", "/v1/ops/files.copy", "{\"from\":\"/usb0/dir\",\"to\":\"/usb1/t\"}");
    run();
    CHECK(has(state(), "one.prg is there already"));
    const size_t before = fs.files.size();
    CHECK(has(intent("{\"do\":\"cancel\"}"), "taken"));
    run();
    CHECK(!libfiles_job() && !g_m->busy() && !g_m->remote_asking() && fs.open_files == 0);
    CHECK_EQ((int)fs.files.size(), (int)before);
    CHECK_EQ((int)fs.files["/usb1/t/dir/one.prg"].size(), 3);
    CHECK_EQ((int)fs.files["/usb0/dir/one.prg"].size(), 1);

    // the menu is closed over a running job: the job goes on to its end
    CHECK(g_open);
    http(&c, "POST", "/v1/ops/files.copy", "{\"from\":\"/usb0/a.d64\",\"to\":\"/usb1/again.d64\"}");
    pump(); pump();
    CHECK(libfiles_job() && g_m->hotkey_leaves());
    g_m->leave();
    g_open = false;
    pump(); pump();
    CHECK(libfiles_job() != 0);
    env.open_menu(0);                                    // opened again while it runs, and closed
    pump();
    CHECK(libfiles_job() && g_m->busy());
    g_m->leave();
    g_open = false;
    run();
    CHECK(!libfiles_job() && !g_open);
    CHECK_EQ((int)fs.files["/usb1/again.d64"].size(), 400000);

    // an operation of the menu's own is not there for REST, RPC and an intent, and none of them opens a question for it
    static const char *const own[] = { "files.step", "files.delete_job", "settings.reset_defaults", "settings.clear" };
    static RpcSession rs;
    rpc_open(&rs, &c);
    for (const char *op : own) {
        CHECK(has(http(&c, "POST", (std::string("/v1/ops/") + op).c_str(), "{}"), " 404 "));
        CHECK(has(intent((std::string("{\"do\":\"op\",\"item\":\"") + op + "\"}").c_str()), "gone"));
        static char out[4096];
        const std::string m = std::string("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"") + op + "\"}";
        const int n = rpc_handle(&rs, m.data(), (int)m.size(), out, sizeof(out));
        CHECK(n > 0 && has(std::string(out, n), "-32601"));
        CHECK(!rest_uic->q_open);
    }
    rpc_close(&rs);

    // the host's own files: not written over, not moved, not deleted, also inside a folder; copied away they are
    fs.save("/usb1/trx/ui.token", "key", 3);
    fs.save("/flash/boot.cfg", "boot", 4);
    fs.save("/usb0/m/trx/ui.token", "bad", 3);
    fs.save("/usb0/m/trx/x.prg", "x", 1);
    fs.mkdir("/usb1/trx");
    auto call = [&](const char *op, const char *from, const char *to) {
        const std::string b = to ? std::string("{\"from\":\"") + from + "\",\"to\":\"" + to + "\"}" : std::string("{\"path\":\"") + from + "\"}";
        std::string a = http(&c, "POST", (std::string("/v1/ops/") + op).c_str(), b);
        return a;
    };
    CHECK(has(call("files.copy", "/usb0/a.d64", "/usb1//TRX/ui.token"), "belongs to the host"));
    CHECK(has(call("files.move", "/flash/boot.cfg", "/usb1/t/"), "belongs to the host"));
    CHECK(has(call("files.move", "/flash", "/usb1/t/"), "full path"));
    call("files.delete", "/usb1/trx/ui.token", 0);
    run();
    answer("yes");
    run();
    call("files.copy", "/usb0/m/trx", "/usb1/");
    run();
    CHECK(!libfiles_job() && !rest_uic->q_open);
    CHECK_STR(fs.text("/usb1/trx/ui.token").c_str(), "key");
    CHECK_STR(fs.text("/flash/boot.cfg").c_str(), "boot");
    CHECK_STR(fs.text("/usb1/trx/x.prg").c_str(), "x");

    // one file under two spellings: refused, and a move leaves it alone
    fs.save("/usb0/longname.d64", "long", 4);
    fs.save("/usb0/longna~1.d64", "long", 4);                    // the fake knows no short names: a file of its own stands for the medium's answer
    static const char *const same[][2] = { { "/usb0//a.d64", "/usb0/a.d64" }, { "/usb0/a.d64", "/USB0/A.D64" }, { "/usb0/a.d64/", "/usb0/a.d64" }, { "/usb0/a.d64", "/usb0/" }, { "/usb0/a.d64", "//usb0/a.d64." },
                                           { "/usb0/dir/", "/usb0/DIR" }, { "/usb0/longna~1.d64", "/usb0/longname.d64" } };
    for (auto &p : same) {
        CHECK(has(call("files.move", p[0], p[1]), "itself"));
        CHECK(has(call("files.copy", p[0], p[1]), "itself"));
    }
    CHECK(has(call("files.move", "/usb0/dir/../a.d64", "/usb0/a.d64"), " 400 "));
    CHECK_EQ((int)fs.files["/usb0/a.d64"].size(), 400000);

    // a write over a file that is there: whatever goes wrong, the old file is there
    auto left = [&] { int n = 0; for (auto &kv : fs.files) n += kv.first.find(".part") != std::string::npos || kv.first.find(".old") != std::string::npos; return n; };
    auto begin = [&](const char *op) {
        fs.save("/usb0/s.d64", big.data(), (uint32_t)big.size());
        fs.save("/usb1/o.d64", "old", 3);
        call(op, "/usb0/s.d64", "/usb1/o.d64");
        for (int i = 0; i < 10 && !rest_uic->q_open; i++) pump();
        CHECK(has(answer("yes"), "taken"));
    };
    begin("files.move");
    pump(); pump(); pump();
    CHECK(libfiles_job() && left() == 1);
    CHECK(has(intent("{\"do\":\"cancel\"}"), "taken"));
    run();
    CHECK(!libfiles_job() && left() == 0 && fs.text("/usb1/o.d64") == "old" && fs.has("/usb0/s.d64"));
    begin("files.move");
    fs.write_fail_at = fs.chunks_ok + 3;
    run();
    fs.write_fail_at = -1;
    CHECK(!libfiles_job() && left() == 0 && fs.text("/usb1/o.d64") == "old" && fs.has("/usb0/s.d64"));
    begin("files.move");
    fs.sync_fails = true;
    run();
    fs.sync_fails = false;
    CHECK(!libfiles_job() && left() == 0 && fs.text("/usb1/o.d64") == "old" && fs.has("/usb0/s.d64"));
    // the medium is full (0) or pulled (1) after every single change of the job
    for (int mode = 0; mode < 2; mode++) {
        bool through = false;
        for (int cut = 0; cut < 40 && !through; cut++) {
            begin("files.move");
            fs.budget_mode = mode;
            fs.mut_budget = cut;
            run();
            through = fs.mut_budget > 0;
            fs.mut_budget = -1;
            fs.gone = false;
            const bool old = fs.text("/usb1/o.d64") == "old" || fs.text("/usb1/o.d64.old") == "old", now = fs.files["/usb1/o.d64"].size() == big.size();
            if (!old && !now) printf("mode %d cut %d: the old file is gone\n", mode, cut);
            CHECK(!libfiles_job() && fs.open_files == 0 && (old || now));
            CHECK(fs.has("/usb0/s.d64") || now);
            for (const char *f : { "/usb1/o.d64.part", "/usb1/o.d64.old" }) fs.files.erase(f);
        }
        CHECK(through && fs.files["/usb1/o.d64"].size() == big.size() && !fs.has("/usb0/s.d64") && left() == 0);
    }
    // T386: while an application's text screen is up (T324 D8) an operation asks and a file job starts, as on any screen of the menu
    {
        static const ArgSpec key_arg[] = { ARG_INT("key", 0, 0xFFFF) };
        ops_of(&c)->add_op("t.key", key_arg, 1, key_op);
        menu_set_app_export_finder(find_export);
        static CoreDesc base = testcore::desc, merged;
        static MenuMerge mm;
        static SkelTab tab = { "t", "Text", 1, TW_NODES, 0, "terminal;grid=textgrid;keys=t.key" };
        static SkelArea area = { "APP", "App", false, &tab, 1 };
        static Skeleton skel = { &area, 1 };
        const Contributor app = { "app", 0, 0 };
        contrib_merge(&base, &skel, 0, &app, 0, ops_of(&c), &merged, &mm);
        c.desc = &merged;
        c.merge = &mm;
        g_m = new MenuCtl(&c, &host);
        g_m->set_app_mode(true);
        g_open = c.menu_open = true;
        g_m->app_start();
        pump();
        CHECK(g_m->text_screen());
        CHECK(has(state(), "\"keys_owner\":\"menu\""));
        fs.save("/usb1/t/text.d64", "x", 1);
        CHECK(has(http(&c, "POST", "/v1/ops/files.delete", "{\"path\":\"/usb1/t/text.d64\"}"), " 202 "));
        pump();
        CHECK(has(state(), "Delete text.d64?") && !g_m->text_screen());
        CHECK(has(answer("yes"), "taken"));
        run();
        CHECK(!fs.files.count("/usb1/t/text.d64") && g_m->text_screen());
        CHECK(has(http(&c, "POST", "/v1/ops/files.copy", "{\"from\":\"/usb0/a.d64\",\"to\":\"/usb1/text-copy.d64\"}"), "\"job\":"));
        run();
        CHECK(!libfiles_job() && (int)fs.files["/usb1/text-copy.d64"].size() == 400000 && g_m->text_screen());
    }

    DONE("test_jobs389");
}
