// P on a .ue2/.cfw that holds an application and no bitstream (T292 P2, #292): the file is a patch for a vendor bitstream, so it becomes a .txp (T271) instead of a .cor.
// The person picks the firmware of the boot menu the patch changes; the .txp takes that firmware's bitstream (IDCODE and SHA-256). Name and version are prefilled from the file
// name, the base product and version from the picked firmware, the other fields are asked; one form page shows the six fields with what they are prefilled with, RETURN on a row
// edits that field, the last row writes the patch (T292 D5). The .txp is written
// into HC_TXP_DIR, so the host offers it for the core at once (host_core_txp.h).
#include "host_core_flow_convert.h"
#include "host_core_flow_util.h"
#include "host_core_txp.h"
#include "host_core_cfgov.h"
#include "cfw.h"
#include "txp.h"
#include "mediaui.h"
#include "keyboard.h"
#include <stdio.h>
#include <string.h>

using namespace hcf;

namespace {

#define PT_PICK_ROWS 5
#define PT_WIDTH 50                                         // characters a line holds on a 640x480 screen
#define PT_FIELDS 6
#define PT_MAX 50                                           // what a text page shows (HcPage::typed holds 52)

struct Field {
    const char *what;
    const char *help;
};
const Field FIELDS[PT_FIELDS] = {
    { "name", "The name the Config menu shows." },
    { "version", "The patch's own version." },
    { "author", "Who made it." },
    { "base product", "The vendor firmware: \"Commodore\" or \"Gideon\"." },
    { "base version", "That firmware's version, like \"1.2.1\"." },
    { "ESP32 version", "The ESP32 firmware it needs: 1.14 or V1.14." },
};

class PatchJob : public HcDstJob {
public:
    PatchJob(const HcFlowEnv &e, const char *p) : HcDstJob(e), existed(false), srcp(0), nent(0), sel(0), top(0), fld(0), len(0), row(0), k(0)
    {
        snprintf(path, sizeof(path), "%s", p);
        memset(&ti, 0, sizeof(ti));
        memset(val, 0, sizeof(val));
        kind = 3;
    }
    ~PatchJob() { delete srcp; }

protected:
    bool run() override;

private:
    void pick_page();
    void text_page();
    void form_page();
    int first_bad() const;
    bool field_ok(int f) const;
    void refuse(const char *l0, const char *l1);
    void row_text(int i, char *out, int n) const;
    bool existed;

    char path[200], file[56], title[72], fname[48], l0[124], l1[124];
    CorSource *srcp;
    CfwInfo ci;
    TxpInfo ti, back;
    int ent[16], nent, sel, top;
    char val[PT_FIELDS][PT_MAX + 4];
    int fld, len, row;
    char bak[PT_MAX + 4];
    char msg[96];
    HcPage pg;
    int k;
    const char *why;
    txp_write_t wr;
    txp_result_t pr;
};

// `text` on lines from `line` on, broken at spaces so that no line is longer than PT_WIDTH (a screen cuts a longer one with "..."); returns the next free line
int put_wrapped(HcPage *pg, int line, int tone, const char *text)
{
    const char *s = text;
    while (*s && line < HC_PAGE_LINES) {
        int n = (int)strlen(s);
        if (n > PT_WIDTH) {
            n = PT_WIDTH;
            while (n > 0 && s[n] != ' ') {
                n--;
            }
            if (n == 0) {
                n = PT_WIDTH;
            }
        }
        char t[PT_WIDTH + 2];
        memcpy(t, s, n);
        t[n] = 0;
        hp_line(pg, line++, tone, t);
        s += n;
        while (*s == ' ') {
            s++;
        }
    }
    return line;
}

struct WriteUi {
    const HcFlowEnv *env;
    char title[72];
};

int write_cb(uint32_t done, uint32_t total, void *ctx)
{
    WriteUi *u = (WriteUi *)ctx;
    const HcFlowEnv &e = *u->env;
    HcPage pg;
    hp_page(&pg, HCT_HOST, u->title);
    hp_line(&pg, 0, HCT_INK, "Reading the application and writing the patch");
    char a[32], b[32];
    ui_size_text(a, sizeof(a), done);
    ui_size_text(b, sizeof(b), total);
    snprintf(pg.msg, sizeof(pg.msg), "%s of %s", a, b);
    pg.mcol = HCT_MUTED;
    pg.bar = total ? (int)((uint64_t)done * 100 / total) : 100;
    snprintf(pg.hint, sizeof(pg.hint), "<- or LEFT cancels    nothing is left behind");
    draw(e, pg, done == 0 || done >= total);
    idle(e);
    return abort_key(e) ? 1 : 0;
}

void PatchJob::refuse(const char *a, const char *b)
{
    state = HCJ_RESULT;
    HcPage p;
    hp_page(&p, HCT_WARN, title);
    int n = 0;
    hp_line(&p, n++, HCT_WARN, a);
    if (b && b[0]) {
        hp_line(&p, n++, HCT_INK, b);
    }
    hp_line(&p, n, HCT_INK, "No patch was written.");
    snprintf(p.hint, sizeof(p.hint), "any key returns to the File Browser");
    hp_ok(&p);
    snprintf(l0, sizeof(l0), "%s", a);
    draw(env, p);
}

// A row of the pick page: the boot-menu name and the version it shows; the file name too when another row has the same name (two entries must not read the same)
void PatchJob::row_text(int i, char *out, int n) const
{
    const BootEntry &e = hc_cfg().e[ent[i]];
    const EState st = hc_est(ent[i]);
    const char *v = st == ES_OK || st == ES_CHANGED ? hc_einfo(ent[i]).version : "";    // what the menu row shows, without its "x.y.z" trimming
    const char *ver = (v[0] == 'v' || v[0] == 'V') ? v + 1 : v;
    bool twice = false;
    for (int k = 0; k < nent; k++) {
        twice = twice || (k != i && !strcmp(hc_cfg().e[ent[k]].name, e.name));
    }
    snprintf(out, n, "%s  %s", e.name, ver);
    if (twice) {
        size_t l = strlen(out);
        snprintf(out + l, n - l, "  (%s)", base_of(e.path));
    }
}

enum { PICK_WIN = 24 };
void PatchJob::pick_page()
{
    hp_page(&pg, HCT_HOST, "Which core does this patch change?");
    hp_line(&pg, 0, HCT_INK, file);
    for (int i = 0; i < PT_PICK_ROWS && top + i < nent; i++) {
        char t[124], r[100];
        row_text(top + i, r, sizeof(r));
        snprintf(t, sizeof(t), "%s %s", top + i == sel ? ">" : " ", r);
        hp_line(&pg, 1 + i, top + i == sel ? HCT_INK : HCT_MUTED, t);
    }
    hp_line(&pg, 6, HCT_MUTED, "An application only, no bitstream.");
    snprintf(l1, sizeof(l1), "Core %d of %d. The patch takes its bitstream.", sel + 1, nent);
    hp_line(&pg, 7, HCT_MUTED, l1);
    snprintf(pg.hint, sizeof(pg.hint), "UP/DOWN picks    RETURN takes it    <- cancels, nothing is written");
    pg.hint_foot = true;
    static char lab[PICK_WIN][60];                                    // the rows for a client: a window of the list around the cursor
    static const char *rows[PICK_WIN];
    const int from = sel > PICK_WIN / 2 ? sel - PICK_WIN / 2 : 0;
    for (pg.nrows = 0; pg.nrows < PICK_WIN && from + pg.nrows < nent; pg.nrows++) {
        char r[100];
        row_text(from + pg.nrows, r, sizeof(r));
        snprintf(lab[pg.nrows], sizeof(lab[0]), "%s", r);
        rows[pg.nrows] = lab[pg.nrows];
    }
    pg.rows = rows;
    pg.sel = sel - from;
    draw(env, pg);
}

void PatchJob::text_page()
{
    char t[72];
    snprintf(t, sizeof(t), "Patch field: %s", FIELDS[fld].what);
    hp_page(&pg, HCT_HOST, t);
    snprintf(l1, sizeof(l1), "For %s", hc_cfg().e[ent[sel]].name);
    hp_line(&pg, 0, HCT_MUTED, l1);
    hp_line(&pg, 1, HCT_INK, FIELDS[fld].help);
    pg.input = true;
    snprintf(pg.typed, sizeof(pg.typed), "%s_", val[fld]);
    snprintf(pg.msg, sizeof(pg.msg), "%s", msg);
    pg.mcol = HCT_WARN;
    snprintf(pg.hint, sizeof(pg.hint), "RETURN takes it    BACKSPACE deletes    <- keeps the old value");
    pg.hint_foot = true;
    draw(env, pg);
}

// The first field that is not valid, or -1
int PatchJob::first_bad() const
{
    for (int f = 0; f < PT_FIELDS; f++) {
        if (!field_ok(f)) {
            return f;
        }
    }
    return -1;
}

// The form (T292 D5): "For <core>", the six fields with their values (row 0-5), "Write patch" (row 6; off while a field is not valid, the message says which)
void PatchJob::form_page()
{
    hp_page(&pg, HCT_HOST, "Patch fields");
    snprintf(l1, sizeof(l1), "For %s", hc_cfg().e[ent[sel]].name);
    hp_line(&pg, 0, HCT_MUTED, l1);
    const int bad = first_bad();
    static char lab[PT_FIELDS + 1][60];
    static const char *rows[PT_FIELDS + 1];
    for (int i = 0; i <= PT_FIELDS; i++) {
        char t[124];
        rows[i] = lab[i];
        snprintf(lab[i], sizeof(lab[0]), "%s%s%s", i < PT_FIELDS ? FIELDS[i].what : "Write patch", i < PT_FIELDS ? ": " : "", i < PT_FIELDS ? val[i] : "");
        const bool on = i == row;
        if (i == PT_FIELDS) {
            snprintf(t, sizeof(t), "%s Write patch%s", on ? ">" : " ", bad < 0 ? "" : "  (not yet)");
            hp_line(&pg, 1 + i, bad < 0 ? (on ? HCT_OK : HCT_INK) : HCT_MUTED, t);
            continue;
        }
        char v[PT_WIDTH + 2];
        const int room = PT_WIDTH - 4 - (int)strlen(FIELDS[i].what);        // "> " + "what" + ": "
        snprintf(v, sizeof(v), "%s", val[i]);
        if ((int)strlen(v) > room) {
            v[room - 3 > 0 ? room - 3 : 0] = 0;
            strncat(v, "...", sizeof(v) - strlen(v) - 1);
        }
        snprintf(t, sizeof(t), "%s %s: %s", on ? ">" : " ", FIELDS[i].what, v[0] ? v : "(empty)");
        hp_line(&pg, 1 + i, on ? HCT_INK : (field_ok(i) ? HCT_MUTED : HCT_WARN), t);
    }
    if (row == PT_FIELDS && bad >= 0) {
        snprintf(msg, sizeof(msg), "%s: %s", FIELDS[bad].what, bad == 5 ? "type it as 1.14 or V1.14." : "1 to 63 plain characters needed.");
    } else if (row < PT_FIELDS) {
        snprintf(msg, sizeof(msg), "%s", FIELDS[row].help);
    } else {
        msg[0] = 0;
    }
    snprintf(pg.msg, sizeof(pg.msg), "%s", msg);
    pg.mcol = row == PT_FIELDS && bad >= 0 ? HCT_WARN : HCT_MUTED;
    snprintf(pg.hint, sizeof(pg.hint), "UP/DOWN picks    RETURN edits or writes    <- cancels, nothing is written");
    pg.hint_foot = true;
    pg.rows = rows;
    pg.nrows = PT_FIELDS + 1;
    pg.sel = row;
    draw(env, pg);
}

bool PatchJob::field_ok(int f) const
{
    uint16_t a, b;
    return txp_text_ok(val[f]) && (f != 5 || txp_ver_parse(val[f], &a, &b));
}

#define PT_REFUSE(a_, b_) do { refuse(a_, b_); HJ_WAIT_KEY(k); return finish(false); } while (0)

bool PatchJob::run()
{
    HJ_BEGIN();
    snprintf(file, sizeof(file), "%s", base_of(path));
    snprintf(title, sizeof(title), "Cannot make a patch of %s", file);
    snprintf(fname, sizeof(fname), "%s", "");
    srcp = env.open(env.ctx, path);
    if (!srcp || cfw_probe_app_only(*srcp, ci) != CFW_OK) {
        PT_REFUSE(srcp ? "The file does not hold an application on its own." : "The file cannot be read.", "");
    }
    if (!hc_txp_place()) {
        PT_REFUSE("There is no SD card and no MultiCore folder for the patch.", "");
    }
    hc_patch_file_name(path, fname, sizeof(fname));
    nent = hc_patch_cores(ent, 16);
    if (nent == 0) {
        PT_REFUSE("No Commodore or Gideon firmware is in the boot menu.", "Add the firmware this patch is for (A in the File Browser), then press P again.");
    }
    sel = top = 0;
    state = HCJ_ASKING;
    for (;;) {                                                    // which core
        pick_page();
        HJ_WAIT_KEY(k);
        if (k == KEY_ESCAPE || k == KEY_BREAK || k == KEY_LEFT) {
            if (env.note) {
                env.note(env.ctx, "Cancelled. No patch was written.", HCT_MUTED);
            }
            return finish(false);
        }
        if (k == KEY_UP && sel > 0) {
            sel--;
        } else if (k == KEY_DOWN && sel + 1 < nent) {
            sel++;
        }
        if (sel < top) {
            top = sel;
        } else if (sel >= top + PT_PICK_ROWS) {
            top = sel - PT_PICK_ROWS + 1;
        }
        if (k == KEY_RETURN) {
            break;
        }
    }
    {
        TxpBit bit;
        char prod[TXP_TEXT], ver[TXP_TEXT];
        why = "";
        if (!hc_patch_base(ent[sel], &bit, prod, sizeof(prod), ver, sizeof(ver), &why)) {
            PT_REFUSE(why, "");
        }
        ti.nbits = 1;
        ti.bits[0] = bit;
        char nm[TXP_TEXT], vr[TXP_TEXT];
        hc_patch_name_version(path, nm, sizeof(nm), vr, sizeof(vr));
        snprintf(val[0], sizeof(val[0]), "%s", nm);
        snprintf(val[1], sizeof(val[1]), "%s", vr);
        snprintf(val[3], sizeof(val[3]), "%s", prod);
        snprintf(val[4], sizeof(val[4]), "%s", ver);
    }
    row = first_bad();                                            // the form: on the first field to fill, else on "Write patch"
    if (row < 0) {
        row = PT_FIELDS;
    }
    for (;;) {
        form_page();
        HJ_WAIT_KEY(k);
        if (k == KEY_ESCAPE || k == KEY_BREAK) {
            if (env.note) {
                env.note(env.ctx, "Cancelled. No patch was written.", HCT_MUTED);
            }
            return finish(false);
        }
        if (k == KEY_UP && row > 0) {
            row--;
        } else if (k == KEY_DOWN && row < PT_FIELDS) {
            row++;
        } else if (k == KEY_RETURN && row == PT_FIELDS) {
            if (first_bad() < 0) {
                break;
            }
        } else if (k == KEY_RETURN) {
            fld = row;                                                // the line editor for this one field; ESC gives the old value back
            snprintf(bak, sizeof(bak), "%s", val[fld]);
            msg[0] = 0;
            len = (int)strlen(val[fld]);
            for (;;) {
                text_page();
                HJ_WAIT_KEY(k);
                if (k == KEY_ESCAPE || k == KEY_BREAK) {
                    snprintf(val[fld], sizeof(val[fld]), "%s", bak);
                    break;
                }
                if (k == KEY_RETURN) {
                    if (field_ok(fld)) {
                        if (row < PT_FIELDS - 1) {
                            row++;                                    // on to the next field
                        } else {
                            row = first_bad() < 0 ? PT_FIELDS : first_bad();
                        }
                        break;
                    }
                    snprintf(msg, sizeof(msg), fld == 5 ? "Type the version as 1.14 or V1.14." : "Type 1 to 63 plain characters.");
                    continue;
                }
                msg[0] = 0;
                if ((k == KEY_BACK || k == KEY_DELETE) && len > 0) {
                    val[fld][--len] = 0;
                } else if (k >= 0x20 && k < 0x7F && len < PT_MAX) {
                    val[fld][len++] = (char)k;
                    val[fld][len] = 0;
                }
            }
        }
    }
    snprintf(ti.name, sizeof(ti.name), "%s", val[0]);
    snprintf(ti.version, sizeof(ti.version), "%s", val[1]);
    snprintf(ti.author, sizeof(ti.author), "%s", val[2]);
    snprintf(ti.base_product, sizeof(ti.base_product), "%s", val[3]);
    snprintf(ti.base_version, sizeof(ti.base_version), "%s", val[4]);
    snprintf(ti.esp_version, sizeof(ti.esp_version), "%s", val[5]);
    snprintf(dst, sizeof(dst), "%s/%s", HC_TXP_DIR, fname);
    {
        FoStat st;
        if (!hostfs_fo()->stat(HC_TXP_DIR, &st) && !hostfs_fo()->make_dir(HC_TXP_DIR)) {
            PT_REFUSE("The patches folder could not be made. Is the medium write protected?", "");
        }
        if (hostfs_fo()->stat(dst, &st)) {                        // a patch of that file name is registered: ask
            state = HCJ_ASKING;
            existed = true;
            hp_page(&pg, HCT_WARN, "Replace the patch that is there?");
            snprintf(l0, sizeof(l0), "%s is registered already.", fname);
            hp_line(&pg, 0, HCT_WARN, l0);
            put_wrapped(&pg, 1, HCT_INK, "The new file is written and checked first; the old one is replaced only then.");
            snprintf(pg.hint, sizeof(pg.hint), "RETURN or Y replaces it    any other key cancels");
            hp_yesno(&pg, "Replace", KEY_RETURN);
            draw(env, pg);
            HJ_WAIT_KEY(k);
            if (k != KEY_RETURN && k != 'y' && k != 'Y') {
                if (env.note) {
                    env.note(env.ctx, "Not replaced. Nothing was changed.", HCT_MUTED);
                }
                return finish(false);
            }
        }
    }
    {
        static WriteUi wu;
        wu.env = &env;
        snprintf(wu.title, sizeof(wu.title), "Writing %s", fname);
        state = HCJ_RUNNING;
        wr = txp_write(*hostfs_fo(), *srcp, ci.app_data, ci.app_len, ti, dst, write_cb, &wu);
    }
    flog(env, "[host] patch of %s: %s", file, txp_write_str(wr));
    state = HCJ_RESULT;
    pr = TXP_ERR_IO;
    if (wr == TXW_OK) {                                           // the file as the host reads it later: probe, the application's hash, and the bitstream it names
        CorSource *rs = env.open(env.ctx, dst);
        pr = rs ? txp_probe(*rs, back) : TXP_ERR_IO;
        if (pr == TXP_OK) {
            pr = txp_verify_app(*rs, back);
        }
        if (pr == TXP_OK && !txp_fits(back, ti.bits[0].sha)) {
            pr = TXP_ERR_NO_BITS;
        }
        delete rs;
    }
    if (wr != TXW_OK || pr != TXP_OK) {
        {                                                         // locals end before the wait: a job's step returns and comes back
        const bool wrote = wr == TXW_OK;                          // the file is on the card but does not read back as the host reads a patch
        if (wrote && !existed) {
            hostfs_fo()->remove(dst);                             // a new file that cannot be used: gone again (one that replaced an older patch cannot be taken back: txp_write checked it, and the old one is gone)
        }
        hc_cfgov_forget();
        char why_s[124];
        snprintf(why_s, sizeof(why_s), "%s", wr != TXW_OK ? txp_write_str(wr) : txp_result_str(pr));
        if (why_s[0] >= 'a' && why_s[0] <= 'z') {                 // the reasons are written in lower case, the page writes a sentence
            why_s[0] = (char)(why_s[0] - 32);
        }
        strncat(why_s, ".", sizeof(why_s) - strlen(why_s) - 1);
        hp_page(&pg, HCT_WARN, wr == TXW_ERR_CANCEL ? "Patch cancelled" : "Writing the patch failed");
        int n = put_wrapped(&pg, 0, HCT_WARN, why_s);
        if (!wrote) {
            put_wrapped(&pg, n, HCT_INK, "Nothing was written. The firmware file and a patch that was there are untouched.");
        } else if (!existed) {
            put_wrapped(&pg, n, HCT_INK, "The new file was removed again. The firmware file is untouched.");
        } else {
            put_wrapped(&pg, n, HCT_INK, "The patch that was there is replaced by this file. Delete it in the patches folder and press P again.");
        }
        snprintf(pg.hint, sizeof(pg.hint), "any key returns to the File Browser");
        hp_ok(&pg);
        draw(env, pg);
        }
        HJ_WAIT_KEY(k);
        return finish(false);
    }
    hc_cfgov_forget();                                            // the registry reads the patches folder again and the configs are counted again: the patch is offered for the core at once
    hp_page(&pg, HCT_OK, "Patch written");
    snprintf(l0, sizeof(l0), "%s, written and checked.", fname);
    hp_line(&pg, 0, HCT_OK, l0);
    snprintf(l0, sizeof(l0), "%s %s", ti.name, ti.version);
    hp_line(&pg, 1, HCT_INK, l0);
    snprintf(l0, sizeof(l0), "For %s (%s %s).", hc_cfg().e[ent[sel]].name, ti.base_product, ti.base_version);
    hp_line(&pg, 2, HCT_INK, l0);
    if (hc_est(ent[sel]) == ES_CHANGED) {                         // a changed file has no bitstream hash the patch can be matched against until R checks the entry
        put_wrapped(&pg, 3, HCT_WARN, "That core is marked changed: press R on it in the boot menu, then its Config menu offers the patch.");
    } else {
        put_wrapped(&pg, 3, HCT_MUTED, "It is registered in the patches folder: the Config menu of that core offers it.");
    }
    snprintf(pg.hint, sizeof(pg.hint), "any key returns to the File Browser");
    hp_ok(&pg);
    draw(env, pg);
    HJ_WAIT_KEY(k);
    return finish(true);
    HJ_END();
}

}  // namespace

HcJob *hc_patch_job(const HcFlowEnv &env, const char *path) { return new PatchJob(env, path); }

bool hc_patch_file(const HcFlowEnv &env, const char *path)
{
    if (!cfw_is_name(path)) {
        return false;
    }
    CorSource *s = env.open(env.ctx, path);
    if (!s) {
        return false;
    }
    CfwInfo *ci = new CfwInfo;                                    // on the heap: no static and no stack for the 300 bytes
    bool r = cfw_probe(*s, cfw_host_idcode(), *ci) == CFW_ERR_NO_BIT && cfw_probe_app_only(*s, *ci) == CFW_OK;
    delete ci;
    delete s;
    return r;
}
