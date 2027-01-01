// T239.4.2 D9: regload.h - registry.u2a through the base's loader, and the host's definitions of RegClient's methods (one call into the app each).
#include "regload.h"
#include "txu.h"
#include <stdio.h>
#include <string.h>

namespace {

RegLoad *s_open;                 // the RegLoad whose open() runs the app now: RegHost::attach hands the table to it
RegLoad *s_live;                 // the RegLoad whose client is out: the methods below call its app

void say(char *why, int whylen, const char *text)
{
    if (why && whylen > 0) {
        snprintf(why, whylen, "%s", text);
    }
}

// One call into the app: its loader is the one the service functions reach (api->mem) for the call, and the one before again afterwards.
class Call {
public:
    Call() : t(s_live ? s_live->app() : 0), use_(s_live ? s_live->loader() : 0) { }
    const RegApp *t;

private:
    LibLoader::Use use_;
};

}  // namespace

void regload_attach(const RegApp *app)
{
    if (s_open) {
        s_open->attached(app);
    }
}

RegLoad::RegLoad(LibHost *host) : ld_(host, &reg_, U2A_BASE_MINOR), handle_(-1), app_(0), rc_(0), fail_(RLF_NONE)
{
}

RegLoad::~RegLoad()
{
    LibLoader::Use use(&ld_);
    close();
    drop();
}

uint32_t RegLoad::held() const
{
    return handle_ >= 0 ? ld_.held_bytes(handle_) : 0;
}

void RegLoad::drop()                     // under a Use of ld_
{
    if (handle_ >= 0) {
        char err[LIB_ERR_MAX];
        ld_.release(handle_, err, sizeof(err));
    }
    handle_ = -1;
    app_ = 0;
    rc_ = 0;
    if (s_live == this) {
        s_live = 0;
    }
}

RegClient *RegLoad::open(LibSource *file, RcEnv &env, char *why, int whylen)
{
    if (rc_) {
        return rc_;
    }
    char line[LIB_ERR_MAX + 48];
    LibLoader::Use use(&ld_);
    const uint32_t t0 = env.ms();
    if (handle_ < 0) {                                  // T407 E12: the application stays loaded after the first F5; only the client is made anew
        if (!file) {
            env.log("registry: " TXU_MEMBER_REGISTRY " is not there");
            say(why, whylen, REGLOAD_MISSING);
            fail_ = RLF_MISSING;
            return 0;
        }
        char err[LIB_ERR_MAX] = "";
        int h = -1;
        int r = ld_.load(file, &h, err, sizeof(err));
        if (r != LIB_OK) {
            snprintf(line, sizeof(line), "registry: " TXU_MEMBER_REGISTRY " is refused: %s", err);
            env.log(line);
            say(why, whylen, r == LIB_NO_ROOM ? REGLOAD_NO_ROOM : REGLOAD_MISMATCH);
            fail_ = r == LIB_NO_ROOM ? RLF_NO_ROOM : RLF_MISMATCH;
            return 0;
        }
        handle_ = h;
        app_ = 0;
        char reply[96] = "";
        int app_rc = -1;
        s_open = this;
        r = ld_.run(h, "open", "", reply, sizeof(reply), &app_rc, err, sizeof(err), true);   // kept: the image stays until close()
        s_open = 0;
        const char *bad = 0;
        char detail[LIB_ERR_MAX];
        if (r != LIB_OK) {
            bad = err;
        } else if (app_rc != 0) {
            bad = reply[0] ? reply : "its app_main refused";
        } else if (!app_) {
            bad = "its app_main handed no table over";
        } else if (app_->major != REGAPP_MAJOR || app_->size < sizeof(RegApp)) {
            snprintf(detail, sizeof(detail), "its table is major %u of %u bytes, this host takes major %u of %u bytes", (unsigned)app_->major, (unsigned)app_->size,
                     (unsigned)REGAPP_MAJOR, (unsigned)sizeof(RegApp));
            bad = detail;
        } else if (app_->abi != REGAPP_ABI) {
            snprintf(detail, sizeof(detail), "it was built for another host (its stamp %08x, this host's %08x)", (unsigned)app_->abi, (unsigned)REGAPP_ABI);
            bad = detail;
        } else if (app_->client_size != sizeof(RegClient)) {
            snprintf(detail, sizeof(detail), "its client is %u bytes, this host's %u", (unsigned)app_->client_size, (unsigned)sizeof(RegClient));
            bad = detail;
        }
        if (bad) {
            snprintf(line, sizeof(line), "registry: " TXU_MEMBER_REGISTRY " does not match: %s", bad);
            env.log(line);
            drop();
            say(why, whylen, REGLOAD_MISMATCH);
            fail_ = RLF_MISMATCH;
            return 0;
        }
    }
    const uint32_t t1 = env.ms();
    rc_ = app_->open(&env);
    if (!rc_) {
        env.log("registry: no heap for the client");
        drop();
        say(why, whylen, REGLOAD_NO_ROOM);
        fail_ = RLF_NO_ROOM;
        return 0;
    }
    fail_ = RLF_NONE;
    s_live = this;
    snprintf(line, sizeof(line), "registry: " TXU_MEMBER_REGISTRY " loaded, %u bytes of heap", (unsigned)held());
    env.log(line);
    snprintf(line, sizeof(line), "registry: time: application load %u ms, client %u ms", (unsigned)(t1 - t0), (unsigned)(env.ms() - t1));
    env.log(line);
    return rc_;
}

void RegLoad::close()
{
    if (!rc_) {
        return;
    }
    LibLoader::Use use(&ld_);
    app_->close(rc_);                                   // T407 E12: the client goes, the image stays
    rc_ = 0;
    if (s_live == this) {
        s_live = 0;
    }
}

// ---- RegClient on the host: the methods regclient.h does not define inline, each one call into the app (regapp.h RegApp). The object lies in the app's
// heap; without a client out (after reg_close) a call does nothing and says so.

RcResult RegClient::source_add(const char *typed) { Call c; return c.t ? c.t->source_add(this, typed) : RCR_BAD_ROW; }
RcResult RegClient::source_remove(int i) { Call c; return c.t ? c.t->source_remove(this, i) : RCR_BAD_ROW; }
RcResult RegClient::set_show_test(bool on) { Call c; return c.t ? c.t->set_show_test(this, on) : RCR_SAVE; }
RcResult RegClient::load() { Call c; return c.t ? c.t->load(this) : RCR_NO_INDEX; }
bool RegClient::index_kept() { Call c; return c.t && c.t->index_kept(this); }
RcResult RegClient::index_read(HttpsGate *g) { Call c; return c.t ? c.t->index_read(this, g) : RCR_NO_INDEX; }   // D10: on F5's reading task
RcResult RegClient::index_take() { Call c; return c.t ? c.t->index_take(this) : RCR_NO_INDEX; }
int RegClient::link_step() { Call c; return c.t ? c.t->link_step(this) : RCLK_IDLE; }          // T347 D9
void RegClient::park() { Call c; if (c.t) c.t->park(this); }                                  // T407
bool RegClient::resume() { Call c; return c.t && c.t->resume(this); }
void RegClient::refresh() { Call c; if (c.t) c.t->refresh(this); }
RcResult RegClient::home(char *medium, int cap) { Call c; return c.t ? c.t->home(this, medium, cap) : RCR_HOME_ASK; }
void RegClient::set_home(const char *medium) { Call c; if (c.t) c.t->set_home(this, medium); }
RcResult RegClient::install(int row, RcOutcome *o) { Call c; return c.t ? c.t->install(this, row, o) : RCR_BAD_ROW; }
RcResult RegClient::download(int row, RcOutcome *o) { Call c; return c.t ? c.t->download(this, row, o) : RCR_BAD_ROW; }
RcResult RegClient::remove(int row, RcOutcome *o) { Call c; return c.t ? c.t->remove(this, row, o) : RCR_BAD_ROW; }
RcResult RegClient::previous(int row, RcOutcome *o) { Call c; return c.t ? c.t->previous(this, row, o) : RCR_BAD_ROW; }
RcResult RegClient::install_host(int row, RcOutcome *o) { Call c; return c.t ? c.t->install_host(this, row, o) : RCR_BAD_ROW; }
int RegClient::update_count() const { Call c; return c.t ? c.t->update_count(this) : 0; }
RcResult RegClient::update_all(RcAllOutcome *o) { Call c; return c.t ? c.t->update_all(this, o) : RCR_BAD_ROW; }

bool RegClient::gate(HttpsGate *g)
{
    Call c;
    if (c.t) {
        return c.t->gate(this, g);
    }
    memset(g, 0, sizeof(*g));
    say(g->why, sizeof(g->why), "The registry app is not loaded");
    return false;
}

// The texts are the app's: valid until reg_close().
const char *rc_result_str(int r) { Call c; return c.t ? c.t->result_str(r) : "the registry app is not loaded"; }
bool rc_home_medium(const BootCfg &cfg, char *out, int cap) { Call c; return c.t && c.t->home_medium(&cfg, out, cap); }
bool rc_source_url(const char *typed, char *out, int cap, char *name, int ncap) { Call c; return c.t && c.t->source_url(typed, out, cap, name, ncap); }
