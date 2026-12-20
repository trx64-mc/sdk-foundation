#include "picmodes.h"
#include "edid.h"
#include <stdio.h>
#include <string.h>

uint32_t picmodes_row_dhz(int row)
{
    const EdidRow *r = edid_row(row);
    if (row >= VID_HDMI_800x600 && row <= VID_HDMI_1280x1024) {
        return 500;                                // T316 P4: a 50 Hz PC row of a core's table (tools/hdmi_modes.py MODES[(0, 3..5)]: 1040 x 672, 1344 x 806, 1688 x 1092, each 50.000 Hz)
    }
    if (!r || !r->htotal || !r->vtotal) {
        return 0;
    }
    uint64_t tot = (uint64_t)r->htotal * r->vtotal;
    return (uint32_t)(((uint64_t)r->pixel_hz * 10 + tot / 2) / tot);
}

// T288: the row the VIC path's gateware runs for a resolution: the machine's family; a PC mode has only a 60 Hz row (mode_req.v folds it, edid.cc resolve says the same).
static int picmodes_vic_row(int hdmi, int msys)
{
    int fam = (msys == VID_SYS_NTSC60 || hdmi >= VID_HDMI_800x600) ? VID_SYS_NTSC60 : VID_SYS_PAL50;
    return video_row_of(hdmi, fam);
}

void picmodes_set_row(PictureModes *pm, int i, const char *name, int hdmi, uint16_t mask, uint16_t native, int msys, int now_hdmi, bool cur_auto)
{
    PictureModeRow &r = pm->row[i];
    snprintf(r.name, sizeof(r.name), "%s", name);
    r.refresh_dhz = 0;
    r.native = false;
    r.mode = -1;
    r.named = false;
    int row;
    if (hdmi >= 0 && video_modes_resolve(mask, msys, hdmi, &row)) {
        if (pm->vic) {                                                                  // T288: the gateware runs this row whatever the screen names
            row = picmodes_vic_row(hdmi, msys);
        }
        r.refresh_dhz = picmodes_row_dhz(row);
        r.native = (native >> row) & 1;
        if (!pm->vic && i > 0 && hdmi < VID_HDMI_800x600 && video_row_sys(row) != (msys == VID_SYS_NTSC60 ? 1 : 0)) {      // a PC mode has only a 60 Hz row: that is no fallback
            pm->fallback = true;
        }
    }
    r.now = i == 0 ? cur_auto : (!cur_auto && hdmi >= 0 && hdmi == now_hdmi);       // T187 D9: one mark, on the row that is chosen (Auto's resolved mode keeps none)
    pm->sys60 = msys == VID_SYS_NTSC60;
}

void picmodes_set_row_at(PictureModes *pm, int i, const char *name, int row, uint16_t named, uint16_t native, int msys, int now_hdmi, bool cur_auto)
{
    PictureModeRow &r = pm->row[i];
    snprintf(r.name, sizeof(r.name), "%s", name);
    r.refresh_dhz = row >= 0 ? picmodes_row_dhz(row) : 0;
    r.native = row >= 0 && ((native >> row) & 1u);
    r.named = row >= 0 && ((named >> row) & 1u);
    r.mode = -1;                                                                        // as picmodes_set_row: the cursor keeps a row by its name (picpage_refresh)
    r.now = !cur_auto && row >= 0 && video_row_hdmi(row) == now_hdmi;
    pm->sys60 = msys == VID_SYS_NTSC60;
}

void picmodes_mode_text(uint16_t mask, int sys, int hdmi, char *out, int n)
{
    int row;
    if (hdmi < 0 || hdmi >= VID_HDMI_COUNT) {
        snprintf(out, n, "the previous mode");
        return;
    }
    uint32_t dhz = 0;
    if (video_modes_resolve(mask, sys, hdmi, &row)) {
        dhz = picmodes_row_dhz(row);
    }
    if (dhz) {
        snprintf(out, n, "%s, %u.%u Hz", video_hdmi_name(hdmi), (unsigned)(dhz / 10), (unsigned)(dhz % 10));
    } else {
        snprintf(out, n, "%s", video_hdmi_name(hdmi));
    }
}

void picmodes_refresh_text(const PictureModes *pm, int i, char *out, int n)
{
    uint32_t d = pm->row[i].refresh_dhz;
    if (d) {
        snprintf(out, n, "%u.%u Hz", (unsigned)(d / 10), (unsigned)(d % 10));
    } else if (n > 0) {
        out[0] = 0;
    }
}

void picmodes_tag_text(const PictureModes *pm, int i, char *out, int n)
{
    const PictureModeRow &r = pm->row[i];
    snprintf(out, n, "%s%s%s%s%s", r.now ? "now" : "", r.now && r.native ? "  " : "", r.native ? "native" : "", (r.now || r.native) && r.named ? "  " : "", r.named ? "EDID" : "");   // T316 D2: the mark of a row the screen's EDID names
}

static bool picmodes_other_family(const PictureModes *pm, int i)   // T187 F6: a row of the other family than the machine's (a PC mode has only a 60 Hz row)
{
    uint32_t d = pm->row[i].refresh_dhz;
    return d && (pm->sys60 ? d < 550 : d >= 550);
}

static void picmodes_append(char *out, int n, const char *s)
{
    size_t l = strlen(out);
    if (l + 1 < (size_t)n) {
        snprintf(out + l, n - l, "%s%s", l ? " " : "", s);
    }
}

void picmodes_info(const PictureModes *pm, char *out, int n)
{
    const int first = pm->ndefault ? pm->ndefault : 1;
    const int nres = pm->n - first;                                                  // the resolutions: the rows after the defaults
    char t[160];
    int nother = 0;
    for (int i = first; i < pm->n; i++) {
        nother += picmodes_other_family(pm, i);
    }
    out[0] = 0;
    if (!pm->msys_name || !pm->msys_name[0]) {                                       // the host's own page (no System Mode to name): the sentences it always had
        if (pm->no_edid) {
            snprintf(out, n, "The screen did not name its modes; the standard TV modes are listed.");
        } else if (pm->fallback) {
            snprintf(out, n, "This screen names no %d Hz modes; %d Hz modes are listed.", pm->sys60 ? 60 : 50, pm->sys60 ? 50 : 60);
        } else if (nres > 0 && nother > 0) {
            snprintf(out, n, "Your screen offers %d modes. The %d Hz ones are listed too: the core runs at %d Hz.", nres, pm->sys60 ? 50 : 60, pm->sys60 ? 60 : 50);
        } else if (nres == 1) {
            snprintf(out, n, "Your screen offers 1 mode. Nothing changes until you pick one.");
        } else {
            snprintf(out, n, "Your screen offers %d modes. Nothing changes until you pick one.", nres);
        }
        return;
    }
    if (pm->table) {                                                                 // T316 D2: the list is the core's table; the EDID only marks
        picmodes_append(out, n, pm->no_edid ? "The screen did not name its modes." : "EDID marks the modes your screen names.");
    } else if (pm->no_edid) {
        picmodes_append(out, n, "The screen did not name its modes; the standard TV modes are listed.");
    } else if (pm->fallback) {
        snprintf(t, sizeof(t), "This screen names no %d Hz modes; %d Hz modes are listed.", pm->sys60 ? 60 : 50, pm->sys60 ? 50 : 60);
        picmodes_append(out, n, t);
    } else if (nother == 0) {
        if (nres == 1) {
            picmodes_append(out, n, "Your screen offers 1 mode. Nothing changes until you pick one.");
        } else {
            snprintf(t, sizeof(t), "Your screen offers %d modes. Nothing changes until you pick one.", nres);
            picmodes_append(out, n, t);
        }
    }
    snprintf(t, sizeof(t), "The rate follows the System Mode: %s.", pm->msys_name);   // T235 D4: the rate is the machine's, not a choice of the picture
    picmodes_append(out, n, t);
    if (nother > 0 && (pm->table || (!pm->no_edid && !pm->fallback))) {             // T259 D12: the rows that keep their own rate, named from the table
        char names[120] = "";
        int k = 0;
        for (int i = first; i < pm->n; i++) {
            if (!picmodes_other_family(pm, i)) {
                continue;
            }
            size_t l = strlen(names);
            k++;
            snprintf(names + l, sizeof(names) - l, "%s%s", k == 1 ? "" : (k == nother ? " and " : ", "), pm->row[i].name);
        }
        snprintf(t, sizeof(t), "%s run%s at %d Hz.", names, nother == 1 ? "s" : "", pm->sys60 ? 50 : 60);
        picmodes_append(out, n, t);
    }
}

const char *picmodes_confirm_keys(void)
{
    return "RETURN keeps it      LEFT or <- goes back now";
}

void picmodes_hint_text(int hint_hz, char *out, int n)
{
    if (hint_hz != 50 && hint_hz != 60) {
        if (n > 0) {
            out[0] = 0;
        }
        return;
    }
    snprintf(out, n, "Your screen does not list %d Hz - it may still work. Do you see the picture?", hint_hz);   // T288 D6 (Alex): option B
}

void picmodes_confirm_hint(int left_s, const char *now, const char *prev, int hint_hz, char *out, int n, bool keeps_family)
{
    char h[96];
    picmodes_hint_text(hint_hz, h, sizeof(h));
    char back[128];
    if (keeps_family) {      // T288 D6: on the VIC path the timeout cannot leave the System Mode's family (D4): only the resolution comes back
        snprintf(back, sizeof(back), "In %d s the previous resolution comes back.", left_s);
    } else {
        snprintf(back, sizeof(back), "In %d s %s comes back.", left_s, prev);
    }
    snprintf(out, n, "%s\n%s%s%s\n\n%s", now, h, h[0] ? "\n" : "", back, picmodes_confirm_keys());
}

void picmodes_confirm(int left_s, const char *now, const char *prev, char *out, int n)
{
    picmodes_confirm_hint(left_s, now, prev, 0, out, n);
}

void picmodes_kept_text(const char *name, char *out, int n)
{
    snprintf(out, n, "Picture %s", name);
}

void picmodes_back_text(const char *prev, char *out, int n)
{
    snprintf(out, n, "Picture: back to %s", prev);
}

void picpage_open(PicPage *p, const PictureModes *pm)
{
    p->pm = *pm;
    p->sel = pm->cur < pm->n ? pm->cur : 0;
}

void picpage_refresh(PicPage *p, const PictureModes *pm, bool keep)
{
    char name[48] = "";
    int mode = -1;
    if (keep && p->sel < p->pm.n) {
        snprintf(name, sizeof(name), "%s", p->pm.row[p->sel].name);
        mode = p->pm.row[p->sel].mode;
    }
    p->pm = *pm;
    if (keep) {
        p->sel = pm->cur < pm->n ? pm->cur : 0;
        for (int i = 0; i < pm->n; i++) {
            if (!strcmp(pm->row[i].name, name) && pm->row[i].mode == mode) {
                p->sel = i;
                break;
            }
        }
    } else if (p->sel >= pm->n) {
        p->sel = pm->n - 1;
    }
}

PmAct picmodes_key(int *sel, int n, int cur, int k)
{
    switch (k) {
    case PMK_UP:
        if (*sel > 0) {
            (*sel)--;
        }
        return PMA_REDRAW;
    case PMK_DOWN:
        if (*sel < n - 1) {
            (*sel)++;
        }
        return PMA_REDRAW;
    case PMK_HOME:
        *sel = 0;
        return PMA_REDRAW;
    case PMK_END:
        *sel = n - 1;
        return PMA_REDRAW;
    case PMK_OK:
        return *sel == cur || n <= 2 ? PMA_CLOSE : PMA_APPLY;       // D5 edge case 1: one mode - Auto and the mode are the same picture, RETURN on either closes
    case PMK_BACK:
        return PMA_CLOSE;
    }
    return PMA_NONE;
}

PmAct picpage_key(PicPage *p, int k)
{
    return picmodes_key(&p->sel, p->pm.n, p->pm.cur, k);
}
