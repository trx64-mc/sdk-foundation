// T324 S14, the core's side: a library reaches the board through api->svc and gets, byte for byte, what the network gets for the same call, and the event of a change. It goes
// the whole way the board goes: LibLoader's group (libsvc.cc), rest_local_svc (rest.cc), svclocal.cc, rest_serve.
#include "test_rest_rig.h"
#include "libload.h"
#include "svclocal.h"
#include "corereport.h"

static const char g_tok[] = "trx_MadeUpKeyForTheTestsNotARealOne01234";
static int tok_load(void *, char *buf, int cap) { return snprintf(buf, cap, "%s\n", g_tok); }
struct TokDomBase : UicDomain {
    const char *app() override { return "core"; }
    const char *keys_owner() override { return "menu"; }
    void snapshot(UicW &w) override { w.ks("screen", "home"); }
    void intent(const UicIntent &, UicReply *r) override { r->r = UR_BAD; }
};
static const LibApi *g_api;
static int reg_lib(const LibApi *api, LibRecord *rec)
{
    g_api = api;
    rec->struct_size = sizeof(*rec);
    return 0;
}

struct SvcHost : LibHost {
    void *alloc(uint32_t n) override { return malloc(n); }
    void release(void *p) override { free(p); }
    uint32_t addr_of(const void *p) override { return (uint32_t)(uintptr_t)p; }
    void sync_code(void *, uint32_t) override { }
    bool has_capability(const char *) override { return false; }
    const char *core_name() override { return "Model Core"; }
    int call_register(const Entry &, const LibApi *, LibRecord *) override { return 0; }
};

static bool g_on_ui;
static bool on_ui(void *) { return g_on_ui; }
static UicService *g_svc;
static uint32_t g_ms = 10000;
static uint32_t now_ms(void *) { return g_ms; }
// the UI task's turn: also while a request of the application waits
static void turn()
{
    const bool was = g_on_ui;
    g_on_ui = true;
    g_ms += 250;
    uic_service(g_svc);
    g_on_ui = was;
}
static void wait_ms(void *, int) { turn(); }
static bool g_question;
struct SvcDom : TokDomBase {
    bool question(UicQuestion *q) override
    {
        if (!g_question) return false;
        snprintf(q->text, sizeof(q->text), "Really?");
        return true;
    }
    void answer(const char *) override { g_question = false; }
};

static int g_asked;
static bool fake_destructive(const char *op) { return !strcmp(op, "zz.fresh"); }
static bool fake_ask(const char *, const char *, const char *, int, char *reply, int cap, int *status) { g_asked++; *status = 202; snprintf(reply, cap, "{\"asked\":true}"); return true; }
static std::string got;
static int call(const char *method, const char *address, const char *body, int *status)
{
    static char out[40000];
    const int n = g_api->svc->request(method, address, body, out, sizeof(out), status);
    got = n >= 0 ? std::string(out, n) : std::string();
    return n;
}

int main()
{
    Rig r;
    static UicPort port;
    static SvcDom dom;
    static UicService svc;
    static char snap[2000];
    port.file_load = tok_load;
    port.on_ui_task = on_ui;
    port.now_ms = now_ms;
    port.sleep_ms = wait_ms;
    uic_init(&svc, &port, &dom, snap, sizeof(snap));
    g_svc = &svc;
    turn();
    rest_uic = &svc;

    SvcHost host;
    OpRegistry &reg = *ops_of(&r.c);
    LibLoader ld(&host, &reg, U2A_BASE_MINOR);
    ld.add_services();
    ld.set_ctx(&r.c);
    char err[LIB_ERR_MAX] = "";
    CHECK_EQ(ld.link("svclib", reg_lib, U2A3_BUDGET_NONE, U2A3_BUDGET_NONE, 0, 0, err, LIB_ERR_MAX), LIB_OK);
    CHECK(g_api && LIB_API_COVERS(g_api, svc) && g_api->svc);
    int st = 0;
    CHECK_EQ(call("GET", "/v1/info", 0, &st), SVCL_E_NOSERVICE);                  // nothing set yet
    ld.set_local(rest_local_svc(&r.c));

    // the same bytes as over the network, which needs the key; svc needs none
    const std::string key = std::string("X-Trx-Token: ") + g_tok + "\r\n";
    static const char *const reads[] = { "/v1/info", "/v1/ops", "/v1/ops/zz.fresh", "/v1/state", "/v1/state/zz.text", "/v1/list", "/v1/events", "/v1/ui/state", "/v1/nope" };
    for (unsigned i = 0; i < sizeof(reads) / sizeof(reads[0]); i++) {
        Resp net = http(r, "GET", reads[i], "", "", key, CORE_REPORT_MAX + 4096);
        CHECK_EQ(call("GET", reads[i], 0, &st), (int)net.body.size());
        CHECK_EQ(st, net.status);
        CHECK_STR(got.c_str(), net.body.c_str());
    }
    CHECK_EQ(http(r, "GET", "/v1/state").status, 401);                            // without the key the network gets nothing
    Resp call_net = http(r, "POST", "/v1/ops/zz.fresh", "{}", "application/json", key);
    CHECK(call("POST", "/v1/ops/zz.fresh", "{}", &st) >= 0);
    CHECK_EQ(st, call_net.status);
    CHECK_STR(got.c_str(), call_net.body.c_str());

    // a `yes` sent along does not count: the operation asks
    rest_ui_op_destructive = fake_destructive;
    rest_ui_op_ask = fake_ask;
    g_asked = 0;
    CHECK(call("POST", "/v1/ops/zz.fresh", "{\"yes\":true}", &st) >= 0 && st == 202);
    CHECK(call("POST", "/v1/ops/zz.fresh?yes=true", 0, &st) >= 0 && st == 202);
    CHECK_EQ(g_asked, 2);
    char t[96];
    snprintf(t, sizeof(t), "{\"args\":{\"y\\u0065s\" : \"true\",\"a\":\"yes\"},\"yes\":true}");
    svclocal_no_yes(t);
    CHECK_STR(t, "{\"args\":{\"y\\u0065s\" : 0     ,\"a\":\"yes\"},\"yes\":0   }");
    snprintf(t, sizeof(t), "a=1&yes=true&b=yes");
    svclocal_no_yes(t);
    CHECK_STR(t, "a=1&yes=0000&b=yes");
    rest_ui_op_destructive = 0;
    rest_ui_op_ask = 0;

    // the events of a change
    char ev[600];
    CHECK(g_api->svc->event(ev, sizeof(ev)) > 0 && strstr(ev, "\"t\":\"hello\""));
    CHECK(g_api->svc->event(ev, sizeof(ev)) > 0);                                 // the first note
    CHECK_EQ(g_api->svc->event(ev, sizeof(ev)), 0);
    g_on_ui = true;
    uic_event(&svc, "zz", "changed");
    g_on_ui = false;
    CHECK(g_api->svc->event(ev, sizeof(ev)) > 0 && strstr(ev, "changed"));

    // no key and no answer from here, whether a question is open or not; an operation is left, and the cancel of a job while nothing asks
    static const char *const PRESS[] = { "{\"do\":\"key\",\"key\":\"ret\"}", "{\"do\":\"answer\",\"choice\":\"yes\"}", "{\"do\":\"activate\",\"item\":\"x\"}",
                                         "{\"do\":\"select\",\"item\":\"x\"}", "{\"do\":\"back\"}", "{\"do\":\"text\",\"value\":\"x\",\"submit\":true}",
                                         "{\"do\":\"open\",\"target\":\"x\"}", "{\"do\":\"set\",\"item\":\"x\",\"value\":\"1\"}", "not json" };
    for (int q = 0; q < 2; q++) {
        g_question = q != 0;
        turn();
        for (unsigned i = 0; i < sizeof(PRESS) / sizeof(PRESS[0]); i++) {
            CHECK(call("POST", "/v1/ui/intent", PRESS[i], &st) > 0 && st == 403);
        }
        CHECK(call("POST", "/v1/answer", "q=1&choice=yes", &st) > 0 && st == 403);
        CHECK(call("PUT", "/v1/machine:input", "{}", &st) > 0 && st == 403);
        CHECK(call("POST", "/v1/ui/intent", "{\"do\":\"op\",\"item\":\"zz.fresh\"}", &st) > 0 && st != 403);
        CHECK(call("POST", "/v1/ui/intent", "{\"do\":\"cancel\"}", &st) > 0 && (st == 403) == (q != 0));
    }
    CHECK(g_question);

    // the menu's task would wait for itself
    g_on_ui = true;
    CHECK_EQ(call("GET", "/v1/info", 0, &st), SVCL_E_TASK);
    g_on_ui = false;
    CHECK_EQ(call("GET", "/v1/in fo", 0, &st), SVCL_E_ARG);
    char small[8];
    CHECK_EQ(g_api->svc->request("GET", "/v1/info", 0, small, sizeof(small), &st), SVCL_E_FIT);
    rest_uic = 0;

    // T415 S7: only a stick is in (the card manager hides the empty slot, so the root lists no SD) and no folder is chosen: a new file goes onto the stick
    {
        CoreCtx c;
        memset(&c, 0, sizeof(c));
        FakeFs fs;
        fs.files["/flash/trx/host.cfg"];
        fs.files["/usb0/games/a.tst"];
        c.fs = &fs;
        char out[200] = "";
        CHECK(ctx_target_path(&c, "new", ".tst", out, sizeof(out)));
        CHECK_STR(out, "/usb0/new.tst");
    }
    // ... also when a network drive and the RAM disk "Temp" were there before the stick; with neither card nor stick the network drive takes it, and Temp never does
    {
        CoreCtx c;
        memset(&c, 0, sizeof(c));
        FakeFs fs;
        fs.files["/attic/a.tst"];
        fs.files["/flash/trx/host.cfg"];
        fs.files["/temp/x"];
        c.fs = &fs;
        char out[200] = "";
        CHECK(ctx_target_path(&c, "new", ".tst", out, sizeof(out)));
        CHECK_STR(out, "/attic/new.tst");
        fs.files["/usb0/games/a.tst"];
        CHECK(ctx_target_path(&c, "new", ".tst", out, sizeof(out)));
        CHECK_STR(out, "/usb0/new.tst");
        fs.files["/sd/a.tst"];
        CHECK(ctx_target_path(&c, "new", ".tst", out, sizeof(out)));
        CHECK_STR(out, "/sd/new.tst");
        fs.files.erase("/sd/a.tst");
        fs.files.erase("/usb0/games/a.tst");
        fs.files.erase("/attic/a.tst");
        CHECK(!ctx_target_path(&c, "new", ".tst", out, sizeof(out)));
    }
    DONE("test_svc324");
}
