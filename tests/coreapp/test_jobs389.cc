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
#include "uiapp.h"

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
    intent("{\"do\":\"answer\",\"choice\":\"no\"}");
    run();
    CHECK(fs.files.count("/usb1/t/a.d64"));
    CHECK(has(http(&c, "POST", "/v1/ops/files.delete", "{\"path\":\"/usb1/t/a.d64\"}"), "asked"));
    intent("{\"do\":\"answer\",\"choice\":\"yes\"}");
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
    DONE("test_jobs389");
}
