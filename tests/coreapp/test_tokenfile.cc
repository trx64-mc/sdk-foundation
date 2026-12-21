// TRX64U-MultiCore #426: the UI service looks at the token file (<core folder>/ui.token) every two seconds, on the UI task. That task also flips the frame buffers of
// a core with a picture in memory, so a look that waits for a USB stick is a picture that stands still. With UiAppPlatform::background the file is read by a task of
// its own; here a thread that runs one round per step(). S1 no read on the UI task while the service runs. S2 a file put there by someone else is taken over, S3 one
// failed read keeps the token, S4 two in a row end it. S5 a grant counts at once, also against a read under way and before a failed one, and never replaces a file the
// service has not seen yet. S6 without a task the UI task reads the file itself, as before. S7 no read is asked for while the service is quiet.
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <stdlib.h>
#include <string>
#include <thread>
#include "check.h"
#include "fakes.h"
#include "test_core.h"
#include "menuctl.h"
#include "settings.h"
#include "keyboard.h"
#include "contrib.h"
#include "uic.h"
#include "uiapp.h"

static const char *COR = "/usb0/cores/test.cor", *FILE_ = "/usb0/cores/test/ui.token";
static const char *A = "0123456789abcdef0123456789abcdef", *B = "fedcba9876543210fedcba9876543210";

// ---- the thread: sleep_ms of the token task ends when step() says so
static std::mutex g_mx;
static std::condition_variable g_cv;
static int g_go, g_round;                    // rounds asked for, rounds begun (a sleep entered: the round before it is done)
static std::thread::id g_bg;
// Each uiapp_init starts a token task, and the board's never ends, so the thread of an earlier scenario is still there. g_gen names the current
// one; a thread of an older generation parks for good in pl_sleep, so it neither counts rounds nor reads the file nor spins on the locks
// (it did: its sleep returned at once, and on a 2-vCPU runner the test hung).
static int g_gen;
static thread_local int t_gen = -1;          // -1: not a token task (the UI thread)
static std::condition_variable g_park;       // never notified
static bool on_bg() { return std::this_thread::get_id() == g_bg; }
static void step()
{
    std::unique_lock<std::mutex> l(g_mx);
    const int r = g_round;
    g_go++;
    g_cv.notify_all();
    if (!g_cv.wait_for(l, std::chrono::seconds(5), [&] { return g_round > r; })) {
        printf("FAIL no token task answers\n");                                    // and no hang: nothing after this can pass
        exit(1);
    }
}

struct LoadFs : FakeFs {
    int ui_loads = 0, bg_loads = 0;
    void (*in_load)() = 0;                   // called after a background read, before its result is used
    int load(const char *path, void *buf, uint32_t max)
    {
        const bool tok = !strcmp(path, FILE_);
        if (tok) (on_bg() ? bg_loads : ui_loads)++;
        int n = FakeFs::load(path, buf, max);
        if (tok && on_bg() && in_load) in_load();
        return n;
    }
};

static std::mutex g_sect;
static bool g_ui = true, g_tasks = true;
static MenuCtl *g_m;
static void pl_lock(void) { g_sect.lock(); }
static void pl_unlock(void) { g_sect.unlock(); }
static bool pl_ui(void) { return g_ui; }
static void pl_sleep(int)
{
    if (t_gen < 0) return;
    std::unique_lock<std::mutex> l(g_mx);
    if (t_gen == g_gen) {
        const int r = ++g_round;
        g_cv.notify_all();
        g_cv.wait(l, [&] { return g_go >= r || t_gen != g_gen; });
    }
    if (t_gen != g_gen) g_park.wait(l, [] { return false; });
}
static int pl_entropy(uint8_t *o, int n) { for (int i = 0; i < n && i < 12; i++) o[i] = (uint8_t)(i * 7 + 3); return n < 12 ? n : 12; }
static bool pl_background(const char *, void (*body)(void))
{
    if (!g_tasks) return false;
    std::unique_lock<std::mutex> l(g_mx);
    const int gen = ++g_gen;
    g_round = g_go = 0;
    g_cv.notify_all();                       // an older task waiting in pl_sleep sees its generation is gone and parks
    std::thread t([body, gen] { { std::unique_lock<std::mutex> l2(g_mx); t_gen = gen; g_bg = std::this_thread::get_id(); } body(); });
    t.detach();                              // like the board's: it never ends
    if (!g_cv.wait_for(l, std::chrono::seconds(5), [] { return g_round == 1; })) {
        printf("FAIL the token task did not start\n");
        exit(1);
    }
    return true;
}
static const UiAppPlatform PLAT = { pl_lock, pl_unlock, pl_ui, pl_sleep, pl_entropy, 0, pl_background };
static bool env_open(void *) { return true; }
static void env_do_open(void *) {}
static void env_key(void *, int k) { g_m->key(k); }
static void env_intent(void *, const MenuIntent *in) { g_m->apply(*in); }
static bool env_false(void *) { return false; }
static MenuCtl *env_active(void *) { return g_m; }

struct MHost : MenuHost {
    void info(int, char *o, int) { o[0] = 0; }
    bool return_to_host(char *m, int n) { snprintf(m, n, "no"); return false; }
};

static FakeIo g_io;
static LoadFs *g_fs;
static void look() { g_io.t += 2000; uiapp_pass(false); }     // one two-second look of the service
static void read_look() { step(); look(); }                     // the read the look before asked for, and the look that takes it
static bool ok(const char *t) { return uic_token_ok(uiapp_service(), t); }
static UicReply grant()
{
    UicIntent in;
    memset(&in, 0, sizeof(in));
    in.kind = UD_GRANT;
    UicReply r;
    memset(&r, 0, sizeof(r));
    uic_local(uiapp_service(), in, &r);
    return r;
}

static UicReply g_got;
static void grant_meanwhile() { g_fs->in_load = 0; g_fs->files.erase(FILE_); g_got = grant(); }   // the UI task's grant while a read is under way

int main()
{
    CoreCtx c;
    memset(&c, 0, sizeof(c));
    LoadFs fs;
    g_fs = &fs;
    CoreDesc d = testcore::desc;
    c.desc = &d; c.io = &g_io; c.fs = &fs; c.started = true;
    snprintf(c.cor_path, sizeof(c.cor_path), "%s", COR);
    Settings st(d.settings, d.nsettings, d.store, &fs, "/usb0/cores/test/test.cfg", 0);
    st.load();
    c.settings = &st;
    MHost host;
    g_m = new MenuCtl(&c, &host);
    g_m->open();
    UiAppEnv env = { 0, env_open, env_do_open, env_key, env_intent, env_false, env_false, env_active };
    g_io.t = 10000;

    // S1: the file is there at the start; the service has its token at the first look, and no look reads on the UI task
    fs.put_text(FILE_, A);
    uiapp_init(&c, &env, &PLAT);
    CHECK(uiapp_service() != 0);
    fs.ui_loads = 0;
    look();
    CHECK(ok(A));
    for (int i = 0; i < 10; i++) look();                                           // no read has finished since: nothing changes
    CHECK(ok(A));
    CHECK_EQ(fs.ui_loads, 0);
    step(); step(); step();
    CHECK_EQ(fs.bg_loads, 1);                                                      // one read for the looks so far, then the task is idle
    look();
    // S2: someone writes another token into the file
    fs.put_text(FILE_, B);
    read_look();
    CHECK(ok(B) && !ok(A));
    // S3: one read that fails (a busy medium) changes nothing, however often the service looks before the next read is in
    fs.fail_loads = 1;
    read_look();
    look(); look(); look();
    CHECK(ok(B));
    read_look();
    CHECK(ok(B));
    // S4: the file is gone: two reads in a row
    fs.files.erase(FILE_);
    read_look();
    CHECK(ok(B));
    read_look();
    CHECK(!ok(B));
    CHECK_EQ(fs.ui_loads, 0);
    // S5: a file the service has not seen yet stops a grant: the grant reads the file itself
    for (int i = 0; i < 5; i++) read_look();                                       // no file for a while
    fs.put_text(FILE_, A);
    CHECK_EQ(grant().r, UR_REFUSED);
    CHECK_STR(fs.text(FILE_).c_str(), A);
    CHECK_EQ(fs.ui_loads, 1);
    CHECK(ok(A));
    fs.fail_loads = 1;                                                             // one failed read after it, also with the misses from before
    read_look(); look(); look();
    CHECK(ok(A));
    // S5: a grant after a long time without a file, then one failed read: the new token stays, and a second grant leaves the file alone
    fs.files.erase(FILE_);
    for (int i = 0; i < 5; i++) read_look();
    CHECK(!ok(A));
    g_got = grant();
    CHECK_EQ(g_got.r, UR_TAKEN);
    const std::string file = fs.text(FILE_);
    fs.fail_loads = 1;
    read_look(); look(); look();
    CHECK(ok(g_got.token));
    CHECK_EQ(grant().r, UR_REFUSED);
    CHECK_STR(fs.text(FILE_).c_str(), file.c_str());
    // S4: a deleted file ends the token also while someone asks for a grant in every look: the grant is public, and it is refused until the token has ended
    fs.files.erase(FILE_);
    const std::string old = g_got.token;
    int refused = 0;
    while (ok(old.c_str()) && refused < 20) {
        step();
        if (grant().r == UR_REFUSED) refused++;
        look();
    }
    CHECK(refused <= 3);
    // S5: a read that is under way, or done and not looked at yet, when the grant comes: its result is dropped, whatever it found
    for (int i = 0; i < 4; i++) {
        fs.files.erase(FILE_);
        read_look(); read_look();
        CHECK(!ok(g_got.token));
        if (i & 1) fs.put_text(FILE_, B);
        if (i & 2) {
            step();
            fs.files.erase(FILE_);
            g_got = grant();
        } else {
            fs.in_load = grant_meanwhile;
            step();
        }
        CHECK_EQ(g_got.r, UR_TAKEN);
        look();
        CHECK(ok(g_got.token) && !ok(B));
        read_look();
        CHECK(ok(g_got.token));
    }
    // S7: a quiet service (uic_quiet: the app writes flash) asks for no read; the one the last look asked for still runs
    uic_quiet(uiapp_service(), true);
    step();
    const int before = fs.bg_loads;
    for (int i = 0; i < 5; i++) read_look();
    CHECK_EQ(fs.bg_loads, before);
    uic_quiet(uiapp_service(), false);
    look(); step();
    CHECK_EQ(fs.bg_loads, before + 1);
    // S6: the task cannot be started, or a platform has none: the UI task reads the file
    for (int i = 0; i < 2; i++) {
        UiAppPlatform p = PLAT;
        if (i) p.background = 0; else g_tasks = false;
        uiapp_reset_for_test();
        fs.put_text(FILE_, i ? B : A);
        uiapp_init(&c, &env, &p);
        fs.ui_loads = 0;
        look(); look();
        CHECK(ok(i ? B : A));
        CHECK_EQ(fs.ui_loads, 2);
    }
    DONE("test_tokenfile");
}
