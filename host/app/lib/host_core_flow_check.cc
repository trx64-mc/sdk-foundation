// The check of all entries of the boot menu (host_core_flow_check.h).
#include "host_core_flow_check.h"
#include "host_core_flow_util.h"
#include "host_core_job.h"
#include "host_core.h"
#include "hostfs.h"
#include "cor.h"
#include "cfw.h"
#include "keyboard.h"
#include "listwin.h"
#include <stdio.h>
#include <string.h>

using namespace hcf;

void HcLines::add(int tn, const char *text)
{
    // A line of the panel holds about 50 characters at 480p: a longer text goes on in the next line, indented, broken at a space
    const int COLS = 48;
    int ind = 0;
    while (text[ind] == ' ') {
        ind++;
    }
    const char *p = text + ind;
    for (bool more = false; ; more = true) {
        const int in = more ? (ind < 6 ? ind + 3 : ind) : ind, room = COLS - in, len = (int)strlen(p);
        int cut = len;
        if (len > room) {
            for (cut = room; cut > room / 2 && p[cut] != ' '; cut--) { }
            if (p[cut] != ' ') {
                cut = room;                                      // one long word (a file name)
            }
        }
        if (n >= MAX) {
            snprintf(t[MAX - 1], sizeof(t[0]), "%s", "... and more");
            return;
        }
        tone[n] = (uint8_t)tn;
        memset(t[n], ' ', (size_t)in);
        memcpy(t[n] + in, p, (size_t)cut);
        t[n++][in + cut] = 0;
        p += cut;
        while (*p == ' ') {
            p++;
        }
        if (!*p) {
            return;
        }
    }
}

bool HcLines::key(int k)
{
    const int maxtop = n > ROWS ? n - ROWS : 0, was = first;
    if (k == KEY_UP) {
        first--;
    } else if (k == KEY_DOWN) {
        first++;
    } else if (hc_page_dir(hc_resolve(HCX_LIST, k)) > 0) {
        first += ROWS;
    } else if (hc_page_dir(hc_resolve(HCX_LIST, k)) < 0) {
        first -= ROWS;
    } else {
        return false;
    }
    first = first < 0 ? 0 : first > maxtop ? maxtop : first;
    return first != was || maxtop > 0;
}

void HcLines::draw(const HcFlowEnv &e, int border, const char *title, const char *keys, const char *yes)
{
    static HcPage pg;
    hp_page(&pg, border, title);
    for (int i = 0; i < ROWS && first + i < n; i++) {
        hp_line(&pg, i, tone[first + i], t[first + i]);
    }
    if (n > ROWS) {
        char pos[48];
        snprintf(pos, sizeof(pos), "%d-%d of %d", first + 1, first + ROWS < n ? first + ROWS : n, n);
        hp_line(&pg, ROWS, HCT_MUTED, pos);
        snprintf(pg.hint, sizeof(pg.hint), "UP/DOWN scroll    +/- page    %s", keys);
    } else {
        snprintf(pg.hint, sizeof(pg.hint), "%s", keys);
    }
    pg.hint_foot = true;
    pg.scroll = n > ROWS;
    snprintf(pg.yes, sizeof(pg.yes), "%s", yes);
    hcf::draw(e, pg);
}

namespace {

class CheckAllJob : public HcJob {
public:
    explicit CheckAllJob(const HcFoEnv &fe) : HcJob(*fe.base), fo(fe), i(0), ready(0), bad(0), changed(false), stopped(false), step_done(0), step_total(0), shown(-1)
    {
        kind = 11;
        list.clear();
        memset(old_, 0, sizeof(old_));
    }

protected:
    bool run() override;

private:
    // The file as the checks read it; after a stop every read fails, so a check in a large file ends at once.
    struct StopSource : CorSource {
        FileSource &f;
        CheckAllJob &j;
        StopSource(FileSource &s, CheckAllJob &job) : f(s), j(job) { }
        uint32_t size() { return f.size(); }
        bool read(uint32_t off, void *buf, uint32_t len) { return !j.stopped && f.read(off, buf, len); }
    };
    static void on_verify(uint32_t done, uint32_t total, void *ctx)
    {
        CheckAllJob &j = *(CheckAllJob *)ctx;
        j.step_done = done;
        j.step_total = total;
        j.bar(false);
        j.stopped = j.stopped || abort_key(j.env);
    }
    void bar(bool force);
    void one(void);
    const HcFoEnv &fo;
    HcLines list;
    HcPage pg;
    int i, ready, bad;
    bool changed, stopped;
    uint32_t step_done, step_total;
    int shown;
    uint8_t old_[BOOT_MAX];                  // the entries whose stored size, time or hash is new: their row is read again
};

void CheckAllJob::bar(bool force)
{
    const int n = hc_cfg().n > 0 ? hc_cfg().n : 1;
    const uint32_t part = step_total ? (uint32_t)((uint64_t)step_done * 100 / step_total) : 0;
    const int pct = (int)((i * 100u + part) / (unsigned)n);
    if (!force && pct == shown) {
        return;
    }
    shown = pct;
    char l[124];
    hp_page(&pg, HCT_HOST, "Check all cores");
    snprintf(l, sizeof(l), "%d of %d: %s", i + 1, hc_cfg().n, hc_cfg().e[i].name);
    hp_line(&pg, 0, HCT_INK, l);
    snprintf(l, sizeof(l), "%d ready, %d not", ready, bad);
    hp_line(&pg, 1, HCT_MUTED, l);
    pg.bar = pct;
    fw_pct(pg.pct, sizeof(pg.pct), (unsigned)pct);
    snprintf(pg.hint, sizeof(pg.hint), "%s", "<- stops");
    hcf::draw(env, pg, force);
}

void CheckAllJob::one(void)
{
    const BootEntry &en = hc_cfg().e[i];
    static CfwInfo cw;
    static CorInfo ci;
    char sha[65] = "";
    const char *why = 0;
    uint32_t size = 0, mtime = 0, fsize = 0;
    FileSource f(en.path);
    StopSource s(f, *this);
    if (!f.ok() || !hostfs_stat(en.path, &size, &mtime)) {
        why = "the file is not there. Put its card or stick in, or remove the entry in F7";
    } else if (!hc_is_full(en.path)) {
        why = cor_result_str(cor_probe(s, ci));                 // a .cor that is no large core is a core of 0.3.x or older: the same words as R
    } else {
        const cfw_result_t r = cfw_probe(s, cfw_host_idcode(), cw);
        if (r != CFW_OK) {
            why = cfw_result_str(r);
        } else {
            fsize = cw.file_size;
            if (cfw_is_name(en.path)) {
                if (!hc_bitsha_file(en.path, sha)) {
                    why = cfw_result_str(CFW_ERR_IO);
                }
            } else if (cor_probe(s, ci) != COR_ERR_LARGE || !cor_large_verify(s, ci, &why, on_verify, this)) {
                why = why ? why : cor_result_str(COR_ERR_IO);
            }
        }
    }
    if (stopped) {
        return;
    }
    if (why) {
        char l[124];
        bad++;
        snprintf(l, sizeof(l), "%s: %s", en.name, why);
        list.add(HCT_WARN, l);
        return;
    }
    ready++;
    if (en.size != fsize || en.mtime != mtime || en.hdr != 0 || strcmp(en.hash, sha)) {
        if (hc_entry_checked(i, sha, fsize, mtime) == HCR_OK) {
            changed = true;
            old_[i] = 1;
        }
    }
}

bool CheckAllJob::run()
{
    int k;
    char t[124];
    HJ_BEGIN();
    state = HCJ_PROBING;
    can_cancel = true;
    for (i = 0; i < hc_cfg().n && !stopped; i++) {
        step_done = step_total = 0;
        bar(true);
        one();
        stopped = stopped || abort_key(env);
        idle(env);
        HJ_YIELD();
    }
    if (changed && hc_cfg_save() != HCR_OK) {
        list.add(HCT_BAD, "The boot menu could not be saved. The check counts until the next restart.");
    }
    for (int m = 0; m < hc_cfg().n; m++) {
        if (old_[m] || !stopped) {
            fo.mark(fo.ctx, m);
        }
    }
    snprintf(t, sizeof(t), "[host] check all: %d ready, %d not, of %d%s", ready, bad, hc_cfg().n, stopped ? ", stopped" : "");
    flog(env, "%s", t);
    state = HCJ_RESULT;
    for (;;) {
        if (stopped) {
            snprintf(t, sizeof(t), "Stopped: %d ready, %d not, %d not checked", ready, bad, hc_cfg().n - ready - bad);
        } else if (!hc_cfg().n) {
            snprintf(t, sizeof(t), "%s", "The boot menu is empty");
        } else if (!bad) {
            snprintf(t, sizeof(t), "All %d cores are ready", ready);
        } else {
            snprintf(t, sizeof(t), "%d ready, %d not", ready, bad);
        }
        if (!list.n) {
            list.add(HCT_INK, !hc_cfg().n ? "Add cores in F3 or F5." : stopped ? "Run the check again to check the rest." : "Every file was read and is complete.");
        }
        list.draw(env, stopped || bad || !hc_cfg().n ? HCT_WARN : HCT_OK, t, "RETURN back", "Close");
        do {
            HJ_WAIT_KEY(k);
            if (k == KEY_RETURN || k == KEY_ESCAPE || k == KEY_BREAK || k == KEY_LEFT) {
                return finish(!stopped);
            }
        } while (!list.key(k));
    }
    HJ_END();
}

}  // namespace

HcJob *hc_checkall_job(const HcFoEnv &e) { return new CheckAllJob(e); }
