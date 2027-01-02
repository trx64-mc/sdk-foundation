// The import of ROMs from a folder (host_core_flow_roms.h).
#include "host_core_flow_roms.h"
#include "host_core_flow_check.h"
#include "host_core_flow_util.h"
#include "host_core_job.h"
#include "host_core.h"
#include "hostfs.h"
#include "keyboard.h"
#include "romimport.h"
#include "romsums.h"
#include <new>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

using namespace hcf;

namespace {

class RomsJob : public HcJob {
public:
    RomsJob(const HcFoEnv &fe, CmFs &c, const char *folder, bool d) : HcJob(*fe.base), fo(fe), cm(c), drop(d), plan(ri_plan_new()), i(0), copied(0), failed(0), stopped(false), last(0), shown(-1)
    {
        kind = 12;
        list.clear();
        snprintf(root, sizeof(root), "%s", folder);
    }
    ~RomsJob() { ri_plan_free(plan); }

protected:
    bool run() override;

private:
    static bool on_tick(void *ctx, const char *what, int files);
    static int on_copy(void *ctx, int phase, uint64_t done, uint64_t total);
    void build(bool after);
    bool end(bool okv)
    {
        if (drop) {
            hc_roms_drop_clear(*hostfs_fo(), cm, root, true);
        }
        return finish(okv);
    }
    const HcFoEnv &fo;
    CmFs &cm;
    bool drop;
    RiPlan *plan;
    char root[CM_PATH];
    HcLines list;
    HcPage pg;
    int i, copied, failed;
    bool stopped;
    uint32_t last;
    int shown;
    char title[72];
};

bool RomsJob::on_tick(void *ctx, const char *what, int files)
{
    RomsJob &j = *(RomsJob *)ctx;
    j.stopped = j.stopped || abort_key(j.env);
    const uint32_t t = j.env.now ? j.env.now(j.env.ctx) : 0;
    if (!j.last || t - j.last > 200) {
        char l[124];
        j.last = t ? t : 1;
        hp_page(&j.pg, HCT_HOST, "Import ROMs");
        hp_line(&j.pg, 0, HCT_INK, "Looking for ROM files ...");
        hp_line(&j.pg, 1, HCT_MUTED, what);
        snprintf(l, sizeof(l), "%d found that a core can use", files);
        hp_line(&j.pg, 2, HCT_MUTED, l);
        snprintf(j.pg.hint, sizeof(j.pg.hint), "%s", "<- stops");
        hcf::draw(j.env, j.pg, true);
        idle(j.env);
    }
    return j.stopped;
}

int RomsJob::on_copy(void *ctx, int phase, uint64_t done, uint64_t total)
{
    RomsJob &j = *(RomsJob *)ctx;
    const int n = j.plan->ncopies;
    const uint32_t part = total ? (uint32_t)((phase ? 50 : 0) + done * 50 / total) : 0;      // one half is the copy, one half the reading back
    const int pct = (int)((j.i * 100u + part) / (unsigned)(n ? n : 1));
    j.stopped = j.stopped || abort_key(j.env);
    if (pct != j.shown) {
        char l[124];
        const RiCopy &c = j.plan->copy[j.i];
        j.shown = pct;
        hp_page(&j.pg, HCT_HOST, "Import ROMs");
        snprintf(l, sizeof(l), "Copying %d of %d: %s", j.i + 1, n, c.as);
        hp_line(&j.pg, 0, HCT_INK, l);
        snprintf(l, sizeof(l), "to %s", j.plan->core[c.core].label);
        hp_line(&j.pg, 1, HCT_MUTED, l);
        j.pg.bar = pct;
        fw_pct(j.pg.pct, sizeof(j.pg.pct), (unsigned)pct);
        snprintf(j.pg.hint, sizeof(j.pg.hint), "%s", "<- stops");
        hcf::draw(j.env, j.pg, true);
        idle(j.env);
    }
    return j.stopped;
}

// The page is amber only while there is no core or a core still misses a ROM
static bool roms_lack(const RiPlan &p)
{
    for (int c = 0; c < p.ncores; c++) {
        if (p.core[c].known && p.core[c].after < p.core[c].need) {
            return true;
        }
    }
    return !p.ncores;
}

// The list, before the copy (what each core will get) and after it (what it got): the cores that get something, the ones that miss something, then the complete ones.
void RomsJob::build(bool after)
{
    char t[124];
    list.clear();
    for (int part = 0; part < 3; part++) {
        for (int c = 0; c < plan->ncores; c++) {
            const RiCore &o = plan->core[c];
            const bool lacks = o.known && o.after < o.need;
            if ((o.ncopy ? 0 : lacks || !o.known ? 1 : 2) != part) {
                continue;
            }
            const char *files = o.ncopy == 1 ? "file" : "files";
            if (!o.known) {
                snprintf(t, sizeof(t), "%s: does not say what it needs", o.label);
            } else if (!o.need && !o.ncopy) {
                snprintf(t, sizeof(t), "%s: needs no ROMs", o.label);
            } else if (o.ncopy) {
                snprintf(t, sizeof(t), "%s: %d %s, %s", o.label, o.ncopy, files, lacks ? "still not complete" : after ? "complete" : "then complete");
            } else {
                snprintf(t, sizeof(t), "%s: %s", o.label, lacks ? "not complete, nothing found for it" : "has all its ROMs");
            }
            list.add(!o.known ? HCT_MUTED : lacks ? HCT_WARN : o.ncopy ? HCT_OK : HCT_MUTED, t);
            for (int k = 0; k < plan->ncopies; k++) {
                const RiCopy &y = plan->copy[k];
                if (y.core != c) {
                    continue;
                }
                const RiFile &f = plan->file[y.file];
                char sub[CM_PATH];
                const size_t rl = strlen(plan->root);
                snprintf(sub, sizeof(sub), "%s", strlen(f.path) > rl ? f.path + rl + 1 : f.path);      // where it is, below the folder that was picked
                if (y.done && y.why) {
                    snprintf(t, sizeof(t), "   %s not copied: %s", y.as, y.why);
                } else if (after && !y.done) {
                    snprintf(t, sizeof(t), "   %s not copied: stopped", y.as);
                } else {                                               // T378: a listed dump says which ROM it is, and its version
                    char is[90] = "";
                    if (y.role) {
                        snprintf(is, sizeof(is), " (%s%s%s)", y.role, y.label[0] ? ", " : "", y.label);
                    }
                    const bool moved = strcmp(sub, y.as) != 0;
                    snprintf(t, sizeof(t), "   %s%s%s%s", y.as, is, moved ? " from " : "", moved ? sub : "");
                }
                list.add(after && (y.why || !y.done) ? HCT_BAD : HCT_INK, t);
            }
            if (lacks) {
                for (const char *m = o.missing; *m;) {                 // "<role>\t<count>\t<name>|..." a line each (coremaint.h CM_MISS)
                    const char *e = strchr(m, '\n'), *a = strchr(m, '\t'), *b = a ? strchr(a + 1, '\t') : 0;
                    const char *end = e ? e : m + strlen(m);
                    if (b && b < end) {
                        const char *bar = strchr(b + 1, '|');
                        char role[56], nm[60];
                        int rl = (int)(a - m), nl = (int)((bar && bar < end ? bar : end) - b - 1);
                        rl = rl > 55 ? 55 : rl;
                        nl = nl > 59 ? 59 : nl;
                        memcpy(role, m, (size_t)rl);
                        role[rl] = 0;
                        memcpy(nm, b + 1, (size_t)nl);
                        nm[nl] = 0;
                        snprintf(t, sizeof(t), "   missing: %s (%s)", role, nm);
                        list.add(HCT_WARN, t);
                    }
                    m = e ? e + 1 : end;
                }
            }
            if (o.unsure[0]) {
                snprintf(t, sizeof(t), "   %s: several different files, pick a folder with the right one", o.unsure);
                list.add(HCT_WARN, t);
            }
            if (o.left) {
                snprintf(t, sizeof(t), "   %d left out: Auto would start %s instead of yours", o.left, o.left == 1 ? "it" : "them");
                list.add(HCT_WARN, t);
            }
        }
    }
    if (plan->full) {
        list.add(HCT_WARN, "More ROM files than one import takes. Run it again after this one.");
    }
    if (plan->unread) {
        list.add(HCT_WARN, "A folder could not be read to its end.");
    }
}

bool RomsJob::run()
{
    int k;
    char t[124];
    HJ_BEGIN();
    state = HCJ_PROBING;
    can_cancel = true;
    on_tick(this, root, 0);
    HJ_YIELD();
    k = plan && ri_cores(cm, plan, on_tick, this) && ri_walk(hostfs_page, *hostfs_fo(), root, plan, on_tick, this) && ri_sort(cm, *hostfs_fo(), plan, on_tick, this);
    rom_sums().save(*hostfs_fo());                                    // T419 D7: also after a stop
    if (!k) {
        if (!stopped) {
            list.add(HCT_BAD, "Not enough memory for the list. Restart the board and try again.");
        } else {
            env.note(env.ctx, "Stopped. Nothing was copied.", HCT_MUTED);
            return end(false);
        }
        state = HCJ_RESULT;
        list.draw(env, HCT_BAD, "Import ROMs", "RETURN back", "Close");
        HJ_WAIT_KEY(k);
        return end(false);
    }
    build(false);
    flog(env, "[host] rom import: %d files, %d copies, %d cores", plan->nfiles, plan->ncopies, plan->ncores);
    if (!plan->ncores) {
        list.clear();
        list.add(HCT_WARN, "No core is installed. Install one with F5 first.");
    }
    state = plan->ncopies ? HCJ_ASKING : HCJ_RESULT;
    if (plan->ncopies) {
        snprintf(t, sizeof(t), "Copy %d ROM %s to the cores?", plan->ncopies, plan->ncopies == 1 ? "file" : "files");
    } else {
        snprintf(t, sizeof(t), "%s", "Nothing to copy");
    }
    snprintf(title, sizeof(title), "%s", t);
    for (;;) {
        list.draw(env, plan->ncopies || !roms_lack(*plan) ? HCT_HOST : HCT_WARN, title, plan->ncopies ? "RETURN copies    <- cancels" : "RETURN back", plan->ncopies ? "Copy" : "Close");
        do {
            HJ_WAIT_KEY(k);
            if (k == KEY_ESCAPE || k == KEY_BREAK || k == KEY_LEFT || (k == KEY_RETURN && !plan->ncopies)) {
                env.note(env.ctx, plan->ncopies ? "Cancelled. Nothing was copied." : "", HCT_MUTED);
                return end(false);
            }
            if (k == KEY_RETURN) {
                goto go;
            }
        } while (!list.key(k));
    }
go:
    state = HCJ_RUNNING;
    for (i = 0; i < plan->ncopies && !stopped; i++) {
        shown = -1;
        on_copy(this, 0, 0, 1);
        if (!stopped) {
            ri_copy(*hostfs_fo(), plan, i, fo.buf, fo.buf_size, on_copy, this);
            copied += plan->copy[i].done && !plan->copy[i].why;
            failed += plan->copy[i].done && plan->copy[i].why != 0;
        }
        HJ_YIELD();
    }
    if (copied < plan->ncopies) {                                      // what each core has now is read again: a file did not get there
        for (int c = 0; c < plan->ncores; c++) {
            static CmEntry e[CM_SUB];
            RiCore &o = plan->core[c];
            char dir[CM_PATH + 8];
            snprintf(dir, sizeof(dir), "%s/roms", o.dir);
            int n = o.known && cm.dir_exists(dir) ? cm.list(dir, e, CM_SUB) : 0, need;
            if (o.known) {
                cm_rom_missing_rows(*o.rows, e, n < 0 ? 0 : n, &need, &o.after, o.missing, sizeof(o.missing));
            }
        }
    }
    build(true);
    list.first = 0;
    flog(env, "[host] rom import: %d copied, %d failed%s", copied, failed, stopped ? ", stopped" : "");
    state = HCJ_RESULT;
    if (copied == plan->ncopies) {
        snprintf(title, sizeof(title), "%d ROM %s copied and checked", copied, copied == 1 ? "file" : "files");
    } else {
        snprintf(title, sizeof(title), "%d of %d ROM files copied%s", copied, plan->ncopies, stopped ? ", stopped" : "");
    }
    for (;;) {
        list.draw(env, copied == plan->ncopies ? HCT_OK : HCT_WARN, title, "RETURN back", "Close");
        do {
            HJ_WAIT_KEY(k);
            if (k == KEY_RETURN || k == KEY_ESCAPE || k == KEY_BREAK || k == KEY_LEFT) {
                return end(copied > 0);
            }
        } while (!list.key(k));
    }
    HJ_END();
}

}  // namespace

HcJob *hc_roms_job(const HcFoEnv &e, CmFs &cm, const char *folder, bool drop) { return new RomsJob(e, cm, folder, drop); }
