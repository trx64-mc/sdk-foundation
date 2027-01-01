// The host application's flows as the core runs them (host_core_flow.h). The text of every page is the old hostui.cc's, word for word (the text is the parity
// contract); what changed is where it is built: here, as data, against an environment that does the drawing and the key reading.
#include "host_core_flow.h"
#include "host_core_flow_util.h"
#include "coremaint.h"
#include "stageguard.h"
#include "fmtconfirm.h"
#include "fwconfirm.h"
#include "mediaui.h"
#include "cor.h"
#include "semver.h"
#include "txu.h"
#include "guard.h"
#include "hostdomain.h"
#include "keyboard.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

// ---- the job base (host_core_job.h) ----------------------------------------------------------------------------------------------------------------
bool hc_is_zip_name(const char *name)
{
    size_t l = name ? strlen(name) : 0;
    return l > 4 && !strcasecmp(name + l - 4, ".zip");
}

namespace {
HcJob *g_cur_job;
}

HcJob *hc_job_current(void) { return g_cur_job; }

void HcJob::note_page(const HcPage &p)
{
    page = p;
    pages++;
}

int HcJob::poll_key()
{
    if (!in_used_ && in_.key >= 0) {
        in_used_ = true;
        return in_.key;
    }
    return env.getch(env.ctx);
}

int HcJob::poll_key_nowait()
{
    if (!in_used_ && in_.key >= 0) {
        in_used_ = true;
        return in_.key;
    }
    return env.getch_nowait(env.ctx);
}

bool HcJob::step(const HcJobIn &in)
{
    if (state == HCJ_DONE) {
        return true;
    }
    in_ = in;
    if (pc == 0) {
        in_.key = -1;                                    // the first step starts the flow: no wait is up yet, a key given with it is not an answer to anything
    }
    in_used_ = false;
    HcJob *prev = g_cur_job;
    g_cur_job = this;
    bool d = run();
    g_cur_job = prev;
    return d;
}

bool hc_job_run(HcJob *j)
{
    HcJobIn in;
    in.key = -1;
    while (!j->step(in)) {
    }
    bool ok = j->ok;
    delete j;
    return ok;
}

#define RESTART_COUNTDOWN_MS 5000
#define RESTART_ALIVE_MS 5000                          // the power cycle was sent and the board still runs this long: it did not work

namespace hcf {

void flog(const HcFlowEnv &e, const char *fmt, ...)
{
    if (!e.log) {
        return;
    }
    char b[240];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    e.log(e.ctx, b);
}

void hook(const HcFlowEnv &e, int phase, uint64_t a, uint64_t b)
{
    if (e.hook) {
        e.hook(e.ctx, phase, a, b);
    }
}

void draw(const HcFlowEnv &e, const HcPage &pg, bool force)
{
    if (HcJob *j = hc_job_current()) {
        j->note_page(pg);
    }
    e.draw(e.ctx, pg, force);
}
void idle(const HcFlowEnv &e) { e.idle(e.ctx); }
void sleep_ms(const HcFlowEnv &e, int ms) { e.sleep_ms(e.ctx, ms); }

const char *base_of(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

// "NN %": the percent sign does not go through the format (the firmware's printf has no %%, it prints both characters)
const char *fw_pct(char *out, int n, unsigned pct)
{
    snprintf(out, n, "%u", pct);
    strncat(out, " %", n - strlen(out) - 1);
    return out;
}

// A reason as a sentence: the checks name what failed in lower case, the pages write sentences.
const char *fw_sentence(char *out, int n, const char *why)
{
    snprintf(out, n, "%s", why && why[0] ? why : "No reason given");
    if (out[0] >= 'a' && out[0] <= 'z') {
        out[0] = (char)(out[0] - 'a' + 'A');
    }
    int l = (int)strlen(out);
    if (l > 0 && l + 1 < n && out[l - 1] != '.' && out[l - 1] != '?') {
        out[l] = '.';
        out[l + 1] = 0;
    }
    return out;
}

// The second line of a refusal after the check: a file that is too big for its slot is not damaged, so it does not say so.
const char *fw_why_line(const char *why)
{
    return why && strstr(why, "does not fit") ? "The file is intact, but it is too big for its place in the flash." : "The file is damaged or is not what it says.";
}

FwcKey fw_key_class(int k)
{
    if (k == 'y' || k == 'Y') return FWCK_Y;
    if (k == KEY_RETURN) return FWCK_RETURN;
    if (k == KEY_ESCAPE || k == KEY_BREAK) return FWCK_ESCAPE;
    return FWCK_OTHER;
}

// The keys that end a read or the write of the new file: ESC, RUN/STOP and the left arrow (the host's one "back")
bool abort_key(const HcFlowEnv &e)
{
    int k;
    while ((k = e.getch_nowait(e.ctx)) >= 0) {
        if (k == KEY_BREAK || k == KEY_ESCAPE || k == KEY_LEFT) {
            return true;
        }
    }
    return false;
}

// A page that says no, before anything is written: amber (red is for the pages that destroy), one reason, then what did not happen.
static const char *FW_TAIL_FLASH = "Nothing was written. The flash is as it was.";
void fw_refuse_draw(const HcFlowEnv &e, const char *title, const char *l0_in, const char *l1, const char *l2)
{
    HcPage pg;
    char l0[124];
    fw_sentence(l0, sizeof(l0), l0_in);
    hp_page(&pg, HCT_WARN, title);
    int n = 0;
    hp_line(&pg, n++, HCT_WARN, l0);
    if (l1 && l1[0]) {
        hp_line(&pg, n++, HCT_INK, l1);
    }
    if (l2 && l2[0]) {
        hp_line(&pg, n++, HCT_MUTED, l2);
    }
    hp_line(&pg, n, HCT_INK, FW_TAIL_FLASH);
    snprintf(pg.hint, sizeof(pg.hint), "any key returns to the File Browser");
    hp_ok(&pg);
    if (e.refused) {
        e.refused(e.ctx, l0);
    }
    draw(e, pg);
}

bool abort_cb(void *ctx) { return abort_key(*((ReadUi *)ctx)->env); }       // the flows hand the reading page's context to both

void read_cb(void *ctx, uint32_t done, uint32_t total)
{
    ReadUi *u = (ReadUi *)ctx;
    const HcFlowEnv &e = *u->env;
    HcPage pg;
    hp_page(&pg, HCT_HOST, u->title);
    hp_line(&pg, 0, HCT_INK, u->what);
    char a[64], b[64], t[124];
    ui_size_text(a, sizeof(a), done);
    ui_size_text(b, sizeof(b), total);
    snprintf(t, sizeof(t), "%s of %s", a, b);
    hp_line(&pg, 1, HCT_MUTED, t);
    pg.bar = total ? (int)((uint64_t)done * 100 / total) : 100;
    fw_pct(pg.pct, sizeof(pg.pct), (unsigned)pg.bar);
    snprintf(pg.hint, sizeof(pg.hint), "<- or LEFT cancels    nothing is written");
    draw(e, pg, done == 0 || done >= total);
    idle(e);
    hook(e, -6, done, total);                                 // the bench takes the picture of the check page
}

// ---- the two shared waits as steps (host_core_flow_util.h) ------------------------------------------------------------------------------------------
// Both questions. The body of the old fw_ask / up_ask loop: each pass reads a key (or the clock), idles, and ends with the answer or waits again.
bool AskSub::step(HcJob &j)
{
    const HcFlowEnv &e = *env;
    switch (pc) {
    case 0:
        fwc_open(&c, e.now(e.ctx));
        page(pg, ask, c, e.now(e.ctx));
        draw(e, pg);
        hook(e, -3, 0, 0);                                        // the first question is up
        hooked = c.state;
        for (;;) {
            {
                int k = j.poll_key_nowait();
                uint32_t t = e.now(e.ctx);
                FwcEvent ev = FWCE_NOTHING;
                if (k > 0) {
                    if (!hostapi_key_local()) {                   // an answer from outside is no held key: the second question takes it at once
                        c.t_key = c.t_arm = t - FWC_MIN_GAP_MS;
                    }
                    ev = fwc_key(&c, fw_key_class(k), t);
                } else {
                    sleep_ms(e, 20);
                    ev = fwc_tick(&c, t);
                }
                idle(e);
                if (ev == FWCE_GO) {
                    go = true;
                    pc = -1;
                    return true;
                }
                if (ev == FWCE_ABORT) {
                    go = false;
                    pc = -1;
                    return true;
                }
                if (ev == FWCE_REDRAW) {
                    page(pg, ask, c, t);
                    draw(e, pg);
                    if (c.state != hooked) {
                        hooked = c.state;
                        hook(e, -4, 0, 0);                        // the last question is up
                    }
                }
            }
            pc = 1;
            return false;
    case 1:;
        }
    }
    return true;
}

bool UnlockSub::step(HcJob &j)
{
    const HcFlowEnv &e = *env;
    int k;
    switch (pc) {
    case 0:
        while (e.getch_nowait(e.ctx) >= 0) {
        }                                                  // a key from before the page is not an answer to it
        hp_page(&pg, HCT_WARN, "Flash protected");
        if (once) {
            hp_line(&pg, 0, HCT_WARN, "Sorry, the flash is protected.");           // two lines: the whole sentence is cut at 480p (the panel holds about 50 characters)
            hp_line(&pg, 1, HCT_WARN, "Deactivate once and update?");
        } else {
            hp_line(&pg, 0, HCT_WARN, "Sorry, the flash is protected. Deactivate and reboot?");
        }
        snprintf(pg.hint, sizeof(pg.hint), "RETURN yes    <- no");
        hp_yesno(&pg, once ? "Deactivate once" : "Restart", KEY_RETURN);
        pg.hint_foot = true;
        draw(e, pg);
        pc = 1;
    case 1:
        hook(e, -1, 0, 0);
        idle(e);                                           // first: the service marks the page as waiting, so that a key of the board reaches it
        k = j.poll_key_nowait();
        if (k < 0) {
            sleep_ms(e, 20);
            return false;
        }
        if (k == KEY_ESCAPE || k == KEY_BREAK || k == KEY_LEFT) {
            pc = -1;
            return true;                                   // no: back to where the person was, nothing was read
        }
        if (k != KEY_RETURN) {
            return false;
        }
        if (once) {
            flog(e, "[host] Protect Flash is on, the chip is open: this one update is allowed");
            went = true;
            pc = -1;
            return true;                                   // yes: this update goes on, the setting stays on, nothing is restarted
        }
        hp_line(&pg, 0, HCT_INK, "Restarting the board now.");
        pg.nchoice = 0;
        pg.hint[0] = 0;
        draw(e, pg);
        why = NULL;
        if (e.power_cycle && e.power_cycle(e.ctx, &why)) {
            flog(e, "[host] power cycle sent to the control module (flash protected)");
            t1 = e.now(e.ctx);
            pc = 2;
        } else {
            why = why ? why : "no control module";
            pc = 3;
            return false;
        }
    case 2:
        if (e.now(e.ctx) - t1 < RESTART_ALIVE_MS) {
            sleep_ms(e, 20);
            return false;
        }
        why = "the board is still powered";
        pc = 3;
    case 3:
        flog(e, "[host] power cycle not done: %s", why);
        hp_page(&pg, HCT_WARN, "Flash protected");
        hp_line(&pg, 0, HCT_WARN, "The restart did not happen.");
        hp_line(&pg, 1, HCT_INK, "Switch the power off and on.");
        snprintf(pg.hint, sizeof(pg.hint), "any key returns");
        hp_ok(&pg);
        pg.hint_foot = true;
        draw(e, pg);
        pc = 4;
    case 4:
        hook(e, -1, 0, 0);
        idle(e);
        if (j.poll_key_nowait() < 0) {
            sleep_ms(e, 20);
            return false;
        }
        pc = -1;
        return true;
    }
    return true;
}

// T152 D11: a written firmware or update starts with the next power-up. The page counts down and then asks the ESP32 to power-cycle the board; a key does it at once.
bool RestartSub::step(HcJob &j)
{
    const HcFlowEnv &e = *env;
    char a[124];
    switch (pc) {
    case 0: {
        while (e.getch_nowait(e.ctx) >= 0) {
        }                                                  // a key from before the page is not an answer to it
        snprintf(pg.hint, sizeof(pg.hint), "any key restarts now");
        hp_ok(&pg, "Restart now");
        snprintf(pg.ask, sizeof(pg.ask), "The board restarts in a few seconds to start %s.", what);
        pg.hint_foot = true;                               // the footer says it, not the box again
        t0 = e.now(e.ctx);
        shown = -1;
    }
        for (;;) {
            {
                uint32_t el = e.now(e.ctx) - t0;
                int left = el >= RESTART_COUNTDOWN_MS ? 0 : (int)((RESTART_COUNTDOWN_MS - el + 999) / 1000);
                if (left == 0) {
                    break;
                }
                if (left != shown) {
                    shown = left;
                    snprintf(a, sizeof(a), "Restarting in %d s to start %s.", left, what);
                    hp_line(&pg, line, HCT_INK, a);
                    draw(e, pg);
                    hook(e, -7, (uint64_t)left, 0);            // the bench looks at the page and may press a key
                }
                if (j.poll_key_nowait() >= 0) {
                    break;
                }
                idle(e);
                sleep_ms(e, 20);
            }
            pc = 1;
            return false;
    case 1:;
        }
        why = NULL;
        hp_line(&pg, line, HCT_INK, "Restarting the board now.");
        pg.nchoice = 0;
        pg.ask[0] = 0;
        pg.hint[0] = 0;
        draw(e, pg);
        if (e.power_cycle(e.ctx, &why)) {
            flog(e, "[host] power cycle sent to the control module");
            t1 = e.now(e.ctx);
            while (e.now(e.ctx) - t1 < RESTART_ALIVE_MS) {
                sleep_ms(e, 20);
                pc = 2;
                return false;
    case 2:;
            }
            why = "the board is still powered";
        }
        flog(e, "[host] power cycle not done: %s", why);
        snprintf(a, sizeof(a), "The restart did not happen: %s.", why);
        if (strlen(a) > 56) {                              // 56 characters fit a 480p screen: the reason is in the log then
            snprintf(a, sizeof(a), "The restart did not happen.");
        }
        hp_line(&pg, line - 1, HCT_WARN, a);
        hp_line(&pg, line, HCT_INK, "Switch the power off and on to start it.");
        snprintf(pg.hint, sizeof(pg.hint), "%s", then);
        hp_ok(&pg);
        draw(e, pg);
        pc = 3;
    case 3: {
        hook(e, -1, 0, 0);
        if (j.poll_key() < 0) {
            idle(e);
            sleep_ms(e, 20);
            return false;
        }
    }
        pc = -1;
        return true;
    }
    return true;
}

}  // namespace hcf
using namespace hcf;

namespace {

int g_up_writes;

// ---- the update ----------------------------------------------------------------------------------------------------------------------------------------
TxuInfo up_info;
TxuStaged up_staged;
TxuSurvey up_survey;

bool env_dir_there(void *ctx, const char *dir)
{
    static HostDirEntry one[1];
    const HcFlowEnv &e = *(const HcFlowEnv *)ctx;
    return e.list(e.ctx, dir, one, 1, false) >= 0;
}

// The cores on the media (D1, T284): a partial core of 0.3.x is not started by any host of 0.4.x, a large core is never affected by an update.
void up_survey_cores(const HcFlowEnv &e, TxuSurvey *s)
{
    memset(s, 0, sizeof(*s));
    static HostDirEntry media[8], cores[48];
    int nm = e.list(e.ctx, "/", media, 8, false);
    for (int m = 0; m < nm; m++) {
        if (!media[m].dir || !strcasecmp(media[m].name, "flash")) {
            continue;
        }
        char dirs[2][CM_PATH];
        const int nd = cm_cores_dirs_fn(env_dir_there, (void *)&e, media[m].name, dirs);       // T358 D12: either layout
        for (int d = 0; d < nd; d++) {
            const char *dirp = dirs[d];
            int n = e.list(e.ctx, dirp, cores, 48, true);
            for (int i = 0; i < n; i++) {
                size_t l = strlen(cores[i].name);
                if (cores[i].dir || l < 4 || strcasecmp(cores[i].name + l - 4, ".cor")) {
                    continue;
                }
                char p[160];
                snprintf(p, sizeof(p), "%s/%s", dirp, cores[i].name);
                CorSource *fs = e.open(e.ctx, p);
                static CorInfo ci;
                if (fs) {
                    txu_survey_add(s, cor_probe(*fs, ci));
                    delete fs;
                }
            }
        }
    }
}

struct UpAsk {
    char title[72];
    char version[124];
    char what[124];           // "This replaces the host app in the flash."
    char cores[124];          // the effect on the cores
    uint8_t cores_col;
    char older[124];          // T221 D19: "This is older than the running version x (a downgrade)", or ""
    char cores2[124];         // a second line about the cores, or ""
    char skip[124];           // what is not written again
    char chip[32];
    char last[124];           // question 2: "The host app in the flash is erased and written."
};

void up_ask_page(HcPage &pg, const UpAsk &a, const FwConfirm &c, uint32_t now)
{
    hp_page(&pg, HCT_BAD, a.title);
    int n = 0;
    if (c.state == FWC_ASK2) {
        hp_line(&pg, n++, HCT_BAD, "Last question.");
        hp_line(&pg, n++, HCT_INK, a.last);
        hp_line(&pg, n++, HCT_WARN, "From the first erase on, no key stops the write.");
        hp_line(&pg, n++, HCT_MUTED, "The power must stay on until the result.");
        snprintf(pg.hint, sizeof(pg.hint), "Y starts the write    any other key cancels");
        hp_yesno(&pg, "Start the write", 'y');
        return;
    }
    hp_line(&pg, n++, HCT_BAD, a.what);
    hp_line(&pg, n++, HCT_INK, a.version);
    if (a.older[0]) {
        hp_line(&pg, n++, HCT_WARN, a.older);
    }
    hp_line(&pg, n++, HCT_OK, "The package is complete and intact.");
    hp_line(&pg, n++, a.cores_col, a.cores);
    if (a.cores2[0]) {
        hp_line(&pg, n++, HCT_INK, a.cores2);
    }
    if (a.skip[0]) {
        hp_line(&pg, n++, HCT_MUTED, a.skip);
    }
    char t[124];
    snprintf(t, sizeof(t), "Flash chip: %s. Nothing has been written yet.", a.chip);
    hp_line(&pg, n++, HCT_MUTED, t);
    snprintf(pg.hint, sizeof(pg.hint), "Y continues    any other key cancels");
    hp_yesno(&pg, "Continue", 'y');
}

struct UpRunUi {
    const HcFlowEnv *env;
    char title[72];
    uint32_t parts;                        // FW_PART_* being written
    uint32_t a_sec, b_sec, rb_pages;
    int phase;
    char detail[48];
    uint32_t done;
    uint32_t msg_until;
    bool msg_on;
};

void up_ask_page_cb(HcPage &pg, const void *ask, const FwConfirm &c, uint32_t now) { up_ask_page(pg, *(const UpAsk *)ask, c, now); }

const char *up_phase_name[FWP_PHASES] = { "Write the host app", "Write the host", "Read back and compare" };

void up_run_page(const UpRunUi &u, bool force)
{
    const HcFlowEnv &e = *u.env;
    HcPage pg;
    hp_page(&pg, HCT_HOST, u.title);
    uint32_t t = e.now(e.ctx);
    hp_line(&pg, 0, HCT_OK, "Check the file   done");
    for (int i = 0; i < FWP_PHASES; i++) {
        char l[124];
        int col = HCT_MUTED;
        bool wanted = i == FWP_READBACK || (i == FWP_APP ? (u.parts & FW_PART_APP) : (u.parts & FW_PART_BIT));
        if (!wanted) {
            snprintf(l, sizeof(l), "%s   not needed, unchanged", up_phase_name[i]);
        } else if (i < u.phase) {
            snprintf(l, sizeof(l), "%s   done", up_phase_name[i]);
            col = HCT_OK;
        } else if (i == u.phase) {
            snprintf(l, sizeof(l), "%s   ...", up_phase_name[i]);
            col = HCT_INK;
        } else {
            snprintf(l, sizeof(l), "%s", up_phase_name[i]);
        }
        hp_line(&pg, 1 + i, col, l);
    }
    hp_line(&pg, 5, HCT_MUTED, u.detail);                      // row 4 stays empty: what is being done does not read as a fifth step
    uint32_t units = u.a_sec + u.b_sec + u.rb_pages / 16 + 1, base = u.phase == FWP_APP ? 0 : (u.phase == FWP_BIT ? u.a_sec : u.a_sec + u.b_sec);
    uint32_t d = u.phase == FWP_READBACK ? u.done / 16 : u.done;
    pg.bar = (int)((uint64_t)(base + d) * 100 / units);
    if (pg.bar > 100) {
        pg.bar = 100;
    }
    fw_pct(pg.pct, sizeof(pg.pct), (unsigned)pg.bar);
    pg.mcol = HCT_WARN;
    if (t < u.msg_until) {
        snprintf(pg.msg, sizeof(pg.msg), "Cannot stop now. Wait for the result.");
    }
    snprintf(pg.hint, sizeof(pg.hint), "No key stops this    do not switch the power off");
    draw(e, pg, force);
}

void up_write_cb(void *ctx, int phase, uint32_t done, uint32_t total, const char *detail)
{
    UpRunUi *u = (UpRunUi *)ctx;
    const HcFlowEnv &e = *u->env;
    bool newphase = phase != u->phase;
    u->phase = phase;
    u->done = done;
    snprintf(u->detail, sizeof(u->detail), "%s", detail);
    if (total && phase != FWP_READBACK && (!strcmp(detail, "erasing") || !strcmp(detail, "programming"))) {
        snprintf(u->detail, sizeof(u->detail), "%s sector %u of %u", detail, (unsigned)(done + (done < total ? 1 : 0)), (unsigned)total);
    }
    if (u->detail[0] >= 'a' && u->detail[0] <= 'z') {
        u->detail[0] = (char)(u->detail[0] - 'a' + 'A');
    }
    int k;
    uint32_t now = e.now(e.ctx);
    while ((k = e.getch_nowait(e.ctx)) >= 0) {
        if (k == KEY_ESCAPE || k == KEY_BREAK || k == KEY_LEFT) {
            u->msg_until = now + 3000;
        }
    }
    idle(e);
    bool msg_now = e.now(e.ctx) < u->msg_until;
    bool msg_changed = msg_now != u->msg_on;
    u->msg_on = msg_now;
    up_run_page(*u, newphase || done == 0 || done >= total || msg_changed);
    hook(e, -5, phase, total ? done * 100 / total : 100);
}

struct UpDone {
    const char *written;      // "the host app", "the host and the host app"
    const char *skipped;      // "" or "the host"
    uint32_t bit_len, app_len;
    int partial;              // partial cores of 0.3.x on the media
    char warn[124];           // T265: the recovery copy or the record could not be written ("" when both are)
};

// `text` broken at spaces into lines of at most HC_LINE_W characters (a 480p screen holds about 56), from line n on, not past `limit`; returns the next line
#define HC_LINE_W 56
int up_wrap(HcPage &pg, int n, int limit, int tone, const char *text)
{
    const char *s = text;
    while (*s && n < limit) {
        int w = (int)strlen(s);
        if (w > HC_LINE_W) {
            w = HC_LINE_W;
            while (w > 0 && s[w] != ' ') {
                w--;
            }
            if (w == 0) {
                w = HC_LINE_W;
            }
        }
        char t[HC_LINE_W + 2];
        memcpy(t, s, (size_t)w);
        t[w] = 0;
        hp_line(&pg, n++, tone, t);
        s += w;
        while (*s == ' ') {
            s++;
        }
    }
    return n;
}

// What the write did, as a page (built and drawn; the waiting is the job's). The ok page ends in the restart page's steps.
// Every line fits 56 characters. Layout: what was written and what it means for the cores (at most lines 0-3), a blank row, the restart line `rl`, then what was not touched.
void up_result_page_ok(HcPage &pg, int &rl, const UpDone &d, const FwWriteResult &r, uint32_t ms)
{
    const int TAIL = 4;                                     // the blank row, the restart line and the two lines below it
    const int lim = HC_PAGE_LINES - TAIL;
    char a[124];
    hp_page(&pg, HCT_OK, "Update written");
    snprintf(a, sizeof(a), "Written and verified: %s.", d.written);
    int n = up_wrap(pg, 0, lim, HCT_OK, a);
    if (d.skipped[0]) {
        snprintf(a, sizeof(a), "Not written again, already in the flash: %s.", d.skipped);
        n = up_wrap(pg, n, lim, HCT_MUTED, a);
    }
    if (d.partial) {
        snprintf(a, sizeof(a), "%d partial core%s of 0.3.x on the media: this host starts large cores only.", d.partial, d.partial == 1 ? "" : "s");
        n = up_wrap(pg, n, lim, HCT_WARN, a);
        n = up_wrap(pg, n, lim, HCT_MUTED, "Large cores are not affected.");
    }
    if (d.warn[0]) {
        n = up_wrap(pg, n, lim, HCT_WARN, d.warn);
    }
    n++;                                                    // a blank row: the one thing to do stands apart (at most line 4, so the tail fits)
    rl = n++;
    snprintf(a, sizeof(a), "Took %u s. Boot menu, cores and settings untouched.", (unsigned)(ms / 1000));
    hp_line(&pg, n++, HCT_MUTED, a);
    hp_line(&pg, n, HCT_MUTED, "The next start shows what is new.");
    (void)r;
}

void up_result_page_fail(const HcFlowEnv &e, HcPage &pg, const FwWriteResult &r)
{
    char a[124];
    hp_page(&pg, HCT_BAD, r.started ? "The flash may not boot" : "Nothing was written");
    fw_sentence(a, sizeof(a), r.why);
    hp_line(&pg, 0, HCT_WARN, a);
    snprintf(a, sizeof(a), "Stopped %s %s (address 0x%06X).", r.phase == FWP_READBACK ? "during" : "while writing",
             r.phase == FWP_APP ? "the host app" : (r.phase == FWP_BIT ? "the host" : "the read-back check"), (unsigned)r.sector);
    hp_line(&pg, 1, HCT_INK, a);
    if (r.started) {
        hp_line(&pg, 2, HCT_BAD, "Do not switch the power off.");
        hp_line(&pg, 3, HCT_INK, "RETURN writes it again from the copy in memory.");
        hp_line(&pg, 4, HCT_MUTED, "If you leave, the board needs to be repaired with a JTAG cable.");
        snprintf(pg.hint, sizeof(pg.hint), "RETURN writes again    <- or LEFT leaves");
        hp_yesno(&pg, "Write again", KEY_RETURN, "Leave");
    } else {
        hp_line(&pg, 2, HCT_INK, "The flash is as it was.");
        snprintf(pg.hint, sizeof(pg.hint), "any key returns to the File Browser");
        hp_ok(&pg);
    }
    if (e.write_failed) {
        e.write_failed(e.ctx, r.why ? r.why : "");
    }
}

const char *up_what(bool host, bool app)
{
    return host && app ? "the host and the host app" : (host ? "the host" : "the host app");
}

}  // namespace

void hp_page(HcPage *pg, int border, const char *title)
{
    memset(pg, 0, sizeof(*pg));
    pg->border = (uint8_t)border;
    pg->bar = -1;
    snprintf(pg->title, sizeof(pg->title), "%s", title);
}

void hp_line(HcPage *pg, int i, int tone, const char *text)
{
    snprintf(pg->line[i], sizeof(pg->line[i]), "%s", text);
    pg->lcol[i] = (uint8_t)tone;
}

void hp_choice(HcPage *pg, const char *id, const char *label, int key)
{
    if (pg->nchoice < HC_CHOICES) {
        HcChoice &c = pg->choice[pg->nchoice++];
        snprintf(c.id, sizeof(c.id), "%s", id);
        snprintf(c.label, sizeof(c.label), "%s", label);
        c.key = key;
    }
}

void hp_ok(HcPage *pg, const char *label)
{
    pg->nchoice = 0;
    hp_choice(pg, "ok", label, KEY_RETURN);
}

void hp_yesno(HcPage *pg, const char *yes, int yes_key, const char *no)
{
    pg->nchoice = 0;
    hp_choice(pg, "yes", yes, yes_key);
    hp_choice(pg, "no", no, KEY_ESCAPE);
}

int hc_update_writes(void) { return g_up_writes; }

// ---- the update as a job -----------------------------------------------------------------------------------------------------------------------------
// Returns true when something was written and verified. Every refusal is a page of its own and ends the job not ok. The straight-line code of the old hc_update_run:
// probing (the file, the checks, the staging) -> asking (the two questions) -> running (the write, no key stops it) -> result (the page that says how it ended).
namespace {

class UpdateJob : public HcJob {
public:
    UpdateJob(const HcFlowEnv &e, const char *p) : HcJob(e), srcp(0)
    {
        snprintf(path, sizeof(path), "%s", p);
        kind = 1;
    }
    ~UpdateJob() { delete srcp; }

protected:
    bool run() override;

private:
    char path[200], file[56], title[72], l0[124];
    CorSource *srcp;
    txu_result_t pr;
    TxuRunning running;
    TxuCheck chk;
    Flash *fl;
    const char *chip, *cwhy;
    ReadUi ru;
    FwImage img;
    uint32_t parts, t0, ms;
    int mw;                       // T239.4.2 D9: txu_member_apply's answer
    bool w_host, w_app;
    UpAsk ask;
    AskSub asub;
    UpDone done;
    UpRunUi u;
    FwWriteResult wr;
    HcPage pg;
    int rl, k;
    RestartSub rsub;
    UnlockSub usub;
};

// a page that says no before anything is written: amber, one reason; it waits for a key and the job ends not ok
#define UP_REFUSE(t, a, b, c) do { state = HCJ_RESULT; flog(env, "[host] update from %s refused: %s", file, a); fw_refuse_draw(env, t, a, b, c); HJ_WAIT_KEY(k); return finish(false); } while (0)

bool UpdateJob::run()
{
    HJ_BEGIN();
    if (env.flash_locked && env.flash_locked(env.ctx)) {       // #499: before the file is opened, read or checked
        usub.begin(env, false);
        HJ_SUB(usub);
        return finish(false);
    }
    if (env.flash_ask_once && env.flash_ask_once(env.ctx)) {   // #499: the setting is on, the chip is open: no update without asking
        usub.begin(env, true);
        HJ_SUB(usub);
        if (!usub.went) {
            return finish(false);
        }
    }
    snprintf(file, sizeof(file), "%s", base_of(path));
    snprintf(title, sizeof(title), "Cannot update from %s", file);
    srcp = env.open(env.ctx, path);
    if (!srcp) {
        UP_REFUSE(title, "The file cannot be read.", "", "");
    }
    pr = txu_probe(*srcp, &up_info);
    if (pr != TXU_OK) {
        UP_REFUSE(title, txu_result_str(pr), pr == TXU_ERR_NOT_TXU ? "Only a .txu from the MultiCore update is installed here." : "", "");
    }
    running.iface_provided = TXU_IFACE_PROVIDED;
    running.iface_needed = TXU_IFACE_NEEDED;
    txu_check(up_info, running, &chk);
    if (!chk.ok) {
        UP_REFUSE(title, chk.why, "This package does not fit the host it would run on.", "Use the update that matches this system.");
    }
    fl = env.flash(env.ctx);
    chip = "none";
    cwhy = "";
    if (!fw_flash_check(fl, &chip, &cwhy)) {
        if (!fw_chip_ok(chip)) {
            snprintf(l0, sizeof(l0), "The update is written for a Winbond W25Q128 flash chip. This board has %s.", strcmp(chip, "none") ? chip : "none that is known");
        } else {
            snprintf(l0, sizeof(l0), "%s", cwhy);
        }
        UP_REFUSE(title, l0, "", "");
    }
    if (stage_guard()) {                                       // T327 review 2: DDR2 holds the flash drive's only copy (no local: the job is a switch)
        UP_REFUSE(title, stage_guard(), "", "");
    }
    // the check: read into DDR2 and compare every part, nothing is written
    memset(&ru, 0, sizeof(ru));
    ru.env = &env;
    snprintf(ru.title, sizeof(ru.title), "Checking %s", file);
    snprintf(ru.what, sizeof(ru.what), "Reading the file and checking every byte of it");
    read_cb(&ru, 0, 1);
    if (!txu_stage(*srcp, up_info, env.bit_buf(env.ctx), env.app_buf(env.ctx), read_cb, &ru, abort_cb, &up_staged, &img)) {
        if (!strcmp(up_staged.why, "cancelled")) {
            UP_REFUSE(title, "Cancelled while reading the file.", "", "");
        } else {
            UP_REFUSE("Update check failed", up_staged.why, fw_why_line(up_staged.why), "");
        }
    }
    // what the flash holds already is not written again
    parts = 0;
    if (img.bit && !fw_flash_equals_bit(fl, img)) {
        parts |= FW_PART_BIT;
    }
    if (img.app && !fw_flash_equals_app(fl, img)) {
        parts |= FW_PART_APP;
    }
    if (!parts) {
        mw = txu_member_apply(guard_fs(), *srcp, up_info, l0, sizeof(l0), env.log, env.ctx);   // T239.4.2 D9: the registry app, also when the parts are there
        state = HCJ_RESULT;
        hp_page(&pg, HCT_OK, "Nothing to write");
        hp_line(&pg, 0, HCT_OK, "The flash already holds exactly this update.");
        hp_line(&pg, 1, mw ? (mw > 0 ? HCT_OK : HCT_WARN) : HCT_MUTED, mw ? l0 : "Nothing was written.");
        snprintf(pg.hint, sizeof(pg.hint), "any key returns to the File Browser");
        hp_ok(&pg);
        draw(env, pg);
        HJ_WAIT_KEY(k);
        return finish(false);
    }
    w_host = (parts & FW_PART_BIT) != 0;
    w_app = (parts & FW_PART_APP) != 0;
    // the effect on the cores (D1, T284): the survey reads the cores' headers only
    up_survey_cores(env, &up_survey);
    memset(&ask, 0, sizeof(ask));
    snprintf(ask.title, sizeof(ask.title), "Update %s?", up_what(w_host, w_app));
    snprintf(ask.what, sizeof(ask.what), "This replaces %s in the flash.", up_what(w_host, w_app));
    {
        char sa[32], sb[32], sz[72];                            // the version and what is written, never a commit id
        ui_size_text(sa, sizeof(sa), img.bit_len);
        ui_size_text(sb, sizeof(sb), img.app_len);
        snprintf(sz, sizeof(sz), "%s%s%s", w_host ? sa : "", w_host && w_app ? " + " : "", w_app ? sb : "");
        snprintf(ask.version, sizeof(ask.version), "Version %s   %s", up_info.version, sz);
    }
    if (semver_cmp(up_info.version, txu_running_version) == -1) {
        snprintf(ask.older, sizeof(ask.older), "Downgrade from the running %s.", txu_running_version);
    }
    if (w_host && up_survey.partial) {
        snprintf(ask.cores, sizeof(ask.cores), "%d partial core%s of 0.3.x on the media: this host starts large cores only.", up_survey.partial, up_survey.partial == 1 ? "" : "s");
        ask.cores_col = HCT_WARN;
    } else if (w_host) {
        snprintf(ask.cores, sizeof(ask.cores), "No core on the media is affected.");
        ask.cores_col = HCT_OK;
    } else {
        snprintf(ask.cores, sizeof(ask.cores), "Only the app changes: no core is affected.");
        ask.cores_col = HCT_OK;
    }
    if (w_host && up_survey.large) {
        snprintf(ask.cores2, sizeof(ask.cores2), "%d large core%s %s not affected.", up_survey.large, up_survey.large == 1 ? "" : "s", up_survey.large == 1 ? "is" : "are");
    }
    if (img.bit && img.app && !(w_host && w_app)) {
        snprintf(ask.skip, sizeof(ask.skip), "Not written again, the flash holds it already: %s.", w_host ? "the host app" : "the host");
    }
    snprintf(ask.chip, sizeof(ask.chip), "%s", chip);
    snprintf(ask.last, sizeof(ask.last), "%s in the flash %s erased and written again.", up_what(w_host, w_app), w_host && w_app ? "are" : "is");
    if (ask.last[0] >= 'a' && ask.last[0] <= 'z') {
        ask.last[0] = (char)(ask.last[0] - 'a' + 'A');
    }
    flog(env, "[host] update from %s asked for: %s, %u + %u bytes staged", file, up_what(w_host, w_app), (unsigned)img.bit_len, (unsigned)img.app_len);
    state = HCJ_ASKING;
    asub.begin(env, &ask, up_ask_page_cb);
    HJ_SUB(asub);
    if (!asub.go) {
        flog(env, "[host] update from %s: not confirmed, nothing written", file);
        env.note(env.ctx, "update cancelled, nothing was written", HCT_MUTED);
        return finish(false);
    }
    memset(&done, 0, sizeof(done));
    done.written = up_what(w_host, w_app);
    done.skipped = (img.bit && img.app && !(w_host && w_app)) ? (w_host ? "the host app" : "the host") : "";
    done.bit_len = w_host ? img.bit_len : 0;
    done.app_len = w_app ? img.app_len : 0;
    done.partial = w_host ? up_survey.partial : 0;
    for (;;) {
        state = HCJ_RUNNING;
        can_cancel = false;
        memset(&u, 0, sizeof(u));
        u.env = &env;
        snprintf(u.title, sizeof(u.title), "Updating %s", up_what(w_host, w_app));
        u.parts = parts;
        u.a_sec = w_app ? (img.app_len + FW_SECTOR - 1) / FW_SECTOR : 0;
        u.b_sec = w_host ? (img.bit_len + FW_SECTOR - 1) / FW_SECTOR : 0;
        u.rb_pages = ((w_host ? img.bit_len : 0) + (w_app ? img.app_len : 0) + FW_PAGE - 1) / FW_PAGE;
        u.phase = w_app ? FWP_APP : FWP_BIT;
        snprintf(u.detail, sizeof(u.detail), "Starting");
        up_run_page(u, true);
        if (w_app && guard_active()) {
            guard_prepare_copy(img.app_len);                       // T327 D5, D8: every slot exists in one run before the recovery copy is written, room is made when it is not
        }
        g_up_writes++;
        flog(env, "[host] writing the update: host %u bytes at 0x%06X, app %u bytes at 0x%06X", (unsigned)(w_host ? img.bit_len : 0), (unsigned)FW_BIT_ADDR,
             (unsigned)(w_app ? img.app_len : 0), (unsigned)FW_APP_ADDR);
        t0 = env.now(env.ctx);
        fw_write_parts(fl, img, parts, up_write_cb, &u, &wr);
        done.warn[0] = 0;
        if (wr.ok && w_app && guard_active()) {                   // T265 P3: the order is the application, the recovery copy, the record
            u.phase = FWP_READBACK;
            u.done = u.rb_pages;
            snprintf(u.detail, sizeof(u.detail), "Writing the recovery copy");
            up_run_page(u, true);
            GuardOut go;
            guard_after_update(fl, img.app, img.app_len, &go);
            flog(env, "[host] guard: copy %s (%s), record %s (%s)", go.copy_ok ? "ok" : "FAILED", go.copy_why, go.record_ok ? "ok" : "FAILED", go.record_why);
            if (!go.copy_ok) {
                snprintf(done.warn, sizeof(done.warn), "%s", go.copy_room ? "The recovery copy does not fit on the flash drive. Delete files from it, then restart."
                                                                          : "The recovery copy could not be written. Restart the board to try again.");
            } else if (!go.record_ok) {
                snprintf(done.warn, sizeof(done.warn), "The recovery information could not be written. Restart the board to try again.");
            }
        }
        if (wr.ok && txu_member_apply(guard_fs(), *srcp, up_info, l0, sizeof(l0), env.log, env.ctx) < 0 && !done.warn[0]) {   // T239.4.2 D9: then the registry app
            snprintf(done.warn, sizeof(done.warn), "%s", l0);
        }
        ms = env.now(env.ctx) - t0;
        flog(env, "[host] update write: %s after %u ms (%u erases, %u programs): %s", wr.ok ? "ok" : "FAILED", (unsigned)ms, (unsigned)wr.erases,
             (unsigned)wr.programs, wr.why ? wr.why : "");
        state = HCJ_RESULT;
        can_cancel = false;
        if (wr.ok) {
            if (env.updated && !env.updated(env.ctx)) {           // T299 D15: the updater marks the update occasion in host.cfg
                flog(env, "[host] update: host.cfg not marked, the next start shows no update tour");
            }
            up_result_page_ok(pg, rl, done, wr, ms);
            rsub.begin(env, pg, rl, "the new version");
            HJ_SUB(rsub);
            return finish(true);
        }
        up_result_page_fail(env, pg, wr);
        draw(env, pg);
        hook(env, -8, 0, 0);                                      // the result page of a write that failed is up
        if (!wr.started) {
            HJ_WAIT_KEY(k);
            return finish(false);
        }
        for (;;) {
            k = poll_key();
            if (k == KEY_RETURN) {
                break;                                           // write again from the copy in memory
            }
            if (k == KEY_ESCAPE || k == KEY_BREAK || k == KEY_LEFT) {
                return finish(false);
            }
            if (k < 0) {
                idle(env);
                sleep_ms(env, 20);
            }
            HJ_YIELD();
        }
    }
    HJ_END();
}

}  // namespace

HcJob *hc_update_job(const HcFlowEnv &e, const char *path) { return new UpdateJob(e, path); }

namespace {
class UnlockJob : public HcJob {
public:
    UnlockJob(const HcFlowEnv &e, bool o) : HcJob(e), once(o) { kind = 1; }

protected:
    bool run() override
    {
        HJ_BEGIN();
        usub.begin(env, once);
        HJ_SUB(usub);
        return finish(usub.went);                          // ok: this one update was allowed (the caller goes on with it)
        HJ_END();
    }

private:
    UnlockSub usub;
    bool once;
};
}  // namespace

HcJob *hc_unlock_job(const HcFlowEnv &e, bool once) { return new UnlockJob(e, once); }

namespace {
class AskJob : public HcJob {
public:
    AskJob(const HcFlowEnv &e, const char *t, const char *q) : HcJob(e), k(-1)
    {
        kind = HCJK_ASK;
        snprintf(title, sizeof(title), "%s", t);
        snprintf(text, sizeof(text), "%s", q);
    }

protected:
    bool run() override
    {
        HJ_BEGIN();
        state = HCJ_ASKING;
        hp_page(&pg, HCT_WARN, title);
        up_wrap(pg, 0, HC_PAGE_LINES, HCT_WARN, text);
        snprintf(pg.hint, sizeof(pg.hint), "RETURN yes    <- no");
        hp_yesno(&pg, "Yes", KEY_RETURN, "No");
        pg.hint_foot = true;
        draw(env, pg);
        guard.open(env.now(env.ctx));                      // T324 D16: a typed-ahead or held RETURN of the board does not answer (returnguard.h)
        for (;;) {
            HJ_WAIT_KEY(k);
            if (hostapi_key_local() && !guard.pass(env.now(env.ctx), k == KEY_RETURN, k == KEY_ESCAPE || k == KEY_BREAK || k == KEY_LEFT)) {
                continue;
            }
            if (k == KEY_RETURN) {
                return finish(true);
            }
            if (k == KEY_ESCAPE || k == KEY_BREAK || k == KEY_LEFT) {
                return finish(false);
            }
        }
        HJ_END();
    }

private:
    char title[64], text[200];
    HcPage pg;
    ReturnGuard guard;
    int k;
};
}  // namespace

namespace {
class CallJob : public HcJob {
public:
    CallJob(const HcFlowEnv &e, const char *t, bool (*f)(const char *, char *, int), const char *a, int (*q)(const char *, char *, int)) : HcJob(e), fn(f), look(q)
    {
        kind = HCJK_CALL;
        can_cancel = false;
        msg[0] = 0;
        snprintf(title, sizeof(title), "%s", t);
        snprintf(arg, sizeof(arg), "%s", a);
    }
    char title[72];

protected:
    bool run() override
    {
        HJ_BEGIN();
        state = HCJ_RUNNING;
        HJ_YIELD();
        if (look) {
            k = look(arg, msg, sizeof(msg));
            if (k <= 0) {
                if (env.note) {
                    env.note(env.ctx, msg, k ? HCT_BAD : HCT_OK);
                }
                return finish(!k);
            }
            state = HCJ_ASKING;
            hp_page(&pg, HCT_WARN, title);
            snprintf(pg.ask, sizeof(pg.ask), "%s", msg);
            hp_line(&pg, 0, HCT_WARN, msg);
            snprintf(pg.hint, sizeof(pg.hint), "RETURN yes    <- no");
            hp_yesno(&pg, "Yes", KEY_RETURN);
            hcf::draw(env, pg);
            guard.open(env.now(env.ctx));
            do {
                HJ_WAIT_KEY(k);
                if (hostapi_key_local() && !guard.pass(env.now(env.ctx), k == KEY_RETURN, k == KEY_ESCAPE || k == KEY_BREAK || k == KEY_LEFT)) {
                    k = 0;
                }
            } while (k != KEY_RETURN && k != KEY_ESCAPE && k != KEY_BREAK && k != KEY_LEFT);
            if (k != KEY_RETURN) {
                if (env.note) {
                    env.note(env.ctx, "Not done. Nothing was changed.", HCT_MUTED);
                }
                return finish(false);
            }
            state = HCJ_RUNNING;
            msg[0] = 0;
        }
        ok = fn(arg, msg, sizeof(msg));
        if (msg[0] && env.note) {
            env.note(env.ctx, msg, ok ? HCT_OK : HCT_BAD);
        }
        return finish(ok);
        HJ_END();
    }

private:
    bool (*fn)(const char *, char *, int);
    int (*look)(const char *, char *, int);
    int k;
    char arg[240], msg[200];
    HcPage pg;
    ReturnGuard guard;
};
}  // namespace

HcJob *hc_call_job(const HcFlowEnv &e, const char *title, bool (*fn)(const char *arg, char *msg, int n), const char *arg, int (*look)(const char *arg, char *msg, int n))
{
    return new CallJob(e, title, fn, arg, look);
}
const char *hc_call_title(const HcJob *j) { return static_cast<const CallJob *>(j)->title; }

HcJob *hc_ask_job(const HcFlowEnv &e, const char *title, const char *text) { return new AskJob(e, title, text); }

bool hc_update_run(const HcFlowEnv &e, const char *path) { return hc_job_run(new UpdateJob(e, path)); }
