// The model the service sees over the core's state (host_core_model.h): the code of hostui.cc's UiModel, moved with its texts and its order unchanged.
#include "host_core_model.h"
#include "host_core_fh.h"
#include "host_core_ui.h"
#include "host_core_dl.h"
#include "host_core_nav_rw.h"
#include "hostvideo.h"
#include "flashlock.h"
#include "ftpstate.h"
#include "ntpstate.h"
#include "mediaui.h"
#include "host_core_rows.h"
#include "contrib.h"                       // APPS_PAGE_TITLE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "hostsetup.h"
#include "ledshare.h"
#include "find.h"
#include "host_core_wiz.h"
#include "host_core_webcfg.h"
#include "picmodes.h"

#ifndef HOSTAPP_FLASH_LOCK
#define HOSTAPP_FLASH_LOCK 0
#endif

#define nv (hc_nav())
#define cfg (hc_cfg())
#define c_wifi (hc_status().wifi)
#define c_wcfg (hc_status().wcfg)
#define c_wcfg_ok (hc_status().wcfg_ok)
#define c_enet (hc_status().enet)
#define c_eip (hc_status().eip)
#define c_net (hc_status().net)
#define c_media (hc_status().media)
#define c_ip (hc_status().ip)

const HcUiEnv &hc_ui_env(void);
#define g_env (hc_ui_env())

namespace {

static bool parse_bool(const char *v, bool *out)
{
    if (!strcasecmp(v, "on") || !strcasecmp(v, "true") || !strcasecmp(v, "yes") || !strcmp(v, "1")) {
        *out = true;
        return true;
    }
    if (!strcasecmp(v, "off") || !strcasecmp(v, "false") || !strcasecmp(v, "no") || !strcmp(v, "0")) {
        *out = false;
        return true;
    }
    return false;
}

// something the person did not do with a key changed the state: the screen draws it
void touched(void)
{
    hc_ui_changed();
    if (g_env.redraw) {
        g_env.redraw(g_env.ctx);
    }
}

class HcModel : public HostModel {
public:
    int view() override { return nv.view; }
    int mode() override { return (int)nv.br_mode; }
    bool wifi_page() override { return nv.wm_mode != 0; }
    bool cores_page() override { return nv.cm_mode != HCM_OFF; }
    bool eth_page() override { return nv.em_mode != 0; }
    int set_tab() override { return nv.stab; }
    bool picture_pending() override { return hv_state()->pending; }
    bool find_open() override { return hc_find_open(); }
    bool dl_reading() override { return hc_dl_reading(); }

    bool overlay_open() override { return hc_find_open() || hc_wiz_is_open() || hv_state()->pending || nv.view == HCV_COLORS || hc_setov_is_open() || (nv.view == HCV_SET && nv.pm_mode); }

    // T360 D13: what the board shows over its pages, as data (the web page draws it the same for every kind; every key it sends is the board's own key)
    bool overlay(HostOverlay *o) override
    {
        memset(o, 0, sizeof(*o));
        if (hc_find_open()) {
            const FindState &f = hc_find_state();
            snprintf(o->kind, sizeof(o->kind), "search");
            snprintf(o->title, sizeof(o->title), "Search");
            snprintf(o->sub, sizeof(o->sub), "%s", f.nhit ? "" : f.q[0] ? "Nothing found." : "Type to search settings, pages and actions");
            o->text = true;
            snprintf(o->typed, sizeof(o->typed), "%s", f.q);
            o->first = f.first;
            o->total = f.nhit;
            for (int i = f.first; i < f.nhit && o->nrows < HOST_OVL_ROWS && o->nrows < FIND_ROWS; i++) {
                const FindEntry &e = f.e[f.hit[i]];
                HostOverlayRow &r = o->row[o->nrows++];
                snprintf(r.name, sizeof(r.name), "%s", e.label ? e.label : "");
                snprintf(r.value, sizeof(r.value), "%s%s%s", e.path ? e.path : "", e.path && e.path[0] && e.value && e.value[0] ? "   " : "", e.value ? e.value : "");
                r.focused = i == f.sel;
                if (r.focused && e.why) {                       // why the row cannot be used: one line under the list, as the board shows it
                    snprintf(o->msg, sizeof(o->msg), "%s", e.why);
                    o->tone = HCT_WARN;
                }
                r.enabled = !e.why;
                r.act = r.enabled ? 2 : 0;
            }
            snprintf(o->footer, sizeof(o->footer), "RETURN goes there    ESC closes    +/- pages the list");
            return true;
        }
        if (hc_wiz_is_open()) {
            static HcWizView v;
            hc_wiz_view(&v, HC_WIZ_ROWS, 0);
            snprintf(o->kind, sizeof(o->kind), "wizard");
            snprintf(o->title, sizeof(o->title), "%s", v.title);
            snprintf(o->sub, sizeof(o->sub), "%s", v.note);
            snprintf(o->lines, sizeof(o->lines), "%s%s%s%s%s", v.text ? v.text : "", v.foot1[0] ? "\n" : "", v.foot1, v.foot2[0] ? "\n" : "", v.foot2);
            o->coach = v.coach;
            if (v.coach) {                                      // a tour's step: the board marks an element of the view behind it; the page names it, the step's place in the tour, and the key that works
                char c[160];
                snprintf(c, sizeof(c), "%s%s%s%s", v.tpos[0] ? "Step " : "", v.tpos, v.anchor[0] ? (v.tpos[0] ? "   Look at: " : "Look at: ") : "", v.anchor);
                if (c[0]) {
                    const size_t l = strlen(o->lines);
                    snprintf(o->lines + l, sizeof(o->lines) - l, "%s%s", l ? "\n" : "", c);
                }
            } else if (v.pos[0] || v.pick) {
                const size_t l = strlen(o->lines);
                snprintf(o->lines + l, sizeof(o->lines) - l, "%s%s", l && v.pos[0] ? "\n" : "", v.pos);
            }
            if (v.note[0]) {
                snprintf(o->msg, sizeof(o->msg), "%s", v.note);
                o->tone = v.note_tone;
                o->sub[0] = 0;
            }
            for (int i = 0; i < v.nrows && o->nrows < HOST_OVL_ROWS; i++) {
                HostOverlayRow &r = o->row[o->nrows++];
                snprintf(r.name, sizeof(r.name), "%s", v.row[i].a);
                snprintf(r.value, sizeof(r.value), "%s", v.row[i].b);
                r.focused = v.row[i].sel;
                r.enabled = true;
                r.act = 2;
            }
            o->first = v.first;
            o->total = v.total;
            snprintf(o->footer, sizeof(o->footer), "%s", v.hint && v.hint_text[0] ? v.hint_text : v.keys);
            return true;
        }
        if (hc_setov_is_open()) {                              // the settings of a core, opened from the page: the board draws the same rows (hostui.cc setov_draw)
            HcSetView v;
            hc_setov_view(&v);
            snprintf(o->kind, sizeof(o->kind), "settings");
            snprintf(o->title, sizeof(o->title), "%s", v.title);
            snprintf(o->sub, sizeof(o->sub), "%s", v.sub);
            o->first = v.first;
            o->total = v.total;
            for (int i = 0; i < v.n && o->nrows < HOST_OVL_ROWS; i++) {
                HostOverlayRow &r = o->row[o->nrows++];
                snprintf(r.name, sizeof(r.name), "%s", v.row[i].name);
                r.heading = v.row[i].kind == HC_SETROW_HEAD;
                if (!r.heading) {
                    snprintf(r.value, sizeof(r.value), "%s", v.row[i].value);
                    snprintf(r.tag, sizeof(r.tag), "%s", v.row[i].kind == HC_SETROW_SAVED ? "saved" : v.row[i].kind == HC_SETROW_DEFAULT ? "default" : "locked");
                }
                r.focused = i == v.sel;
                r.enabled = v.row[i].kind != HC_SETROW_LOCKED;
                r.act = v.row[i].act;
            }
            snprintf(o->msg, sizeof(o->msg), "%s", v.msg);
            o->tone = v.tone;
            snprintf(o->footer, sizeof(o->footer), "%s", v.legend);
            return true;
        }
        if (hv_state()->pending) {
            snprintf(o->kind, sizeof(o->kind), "picture");
            snprintf(o->title, sizeof(o->title), "Keep this picture mode?");
            snprintf(o->lines, sizeof(o->lines), "The board goes back to the old mode after a few seconds unless a key keeps it.");
            snprintf(o->footer, sizeof(o->footer), "RETURN keeps it    ESC or LEFT goes back");
            return true;
        }
        if (nv.view == HCV_SET && nv.pm_mode) {                // F8 > Picture: the modes the screen names (the same rows, texts and cursor as the board's page)
            const PicPage &pp = hc_ui_pm();
            snprintf(o->kind, sizeof(o->kind), "picmodes");
            snprintf(o->title, sizeof(o->title), "Settings > Picture");
            picmodes_info(&pp.pm, o->sub, sizeof(o->sub));
            for (int i = 0; i < pp.pm.n && i < HOST_OVL_ROWS; i++) {
                HostOverlayRow &r = o->row[o->nrows++];
                char hz[24] = "", tag[24] = "";
                picmodes_refresh_text(&pp.pm, i, hz, sizeof(hz));
                picmodes_tag_text(&pp.pm, i, tag, sizeof(tag));
                snprintf(r.name, sizeof(r.name), "%s", pp.pm.row[i].name);
                snprintf(r.value, sizeof(r.value), "%s%s%s", hz, hz[0] && tag[0] ? "   " : "", tag);
                r.focused = i == pp.sel;
                r.enabled = true;
                r.act = 2;
            }
            o->total = pp.pm.n;
            snprintf(o->msg, sizeof(o->msg), "%s", nv.note);
            o->tone = nv.note_tone;
            snprintf(o->footer, sizeof(o->footer), "%s", hc_foot(HCF_PM));
            return true;
        }
        if (nv.view == HCV_COLORS) {
            snprintf(o->kind, sizeof(o->kind), "colors");
            snprintf(o->title, sizeof(o->title), "Colour test");
            snprintf(o->lines, sizeof(o->lines), "The board shows its colour test pattern.");
            snprintf(o->footer, sizeof(o->footer), "ESC or RETURN leaves");
            return true;
        }
        return false;
    }
    bool key(int k) override { return g_env.key ? g_env.key(g_env.ctx, k) : false; }

    int rows(const char *src) override
    {
        if (!strcmp(src, "entry")) return cfg.n;
        if (!strcmp(src, "file")) return nv.bn;
        if (!strcmp(src, "app")) return hc_apps_list ? hc_apps_list->count() : 0;
        if (!strcmp(src, "cmline")) return nv.cm_mode != HCM_OFF ? hc_cm_lines() : 0;
        return 0;
    }

    bool row(const char *src, int i, HRow *r) override
    {
        memset(r, 0, sizeof(*r));
        r->enabled = true;
        if (!strcmp(src, "entry")) {
            HcEntryRow v;
            if (!hc_row_entry(i, true, &v)) return false;
            snprintf(r->ident, sizeof(r->ident), "%s", v.name);
            snprintf(r->title, sizeof(r->title), "%s", v.name);
            snprintf(r->sub, sizeof(r->sub), "%s", v.sub);
            snprintf(r->badge, sizeof(r->badge), "%s", v.badge);
            snprintf(r->ver, sizeof(r->ver), "%s", v.ver);
            r->def = v.def;
            r->configs = v.configs;
            r->startable = hc_startable(i);
            return true;
        }
        if (!strcmp(src, "file")) {
            if (i < 0 || i >= nv.bn) return false;
            snprintf(r->ident, sizeof(r->ident), "%s", nv.bl[i].name);
            snprintf(r->title, sizeof(r->title), "%s", nv.bl[i].name);
            r->dir = nv.bl[i].dir;
            if (!nv.bl[i].dir) {
                ui_size_text(r->value, sizeof(r->value), nv.bl[i].size64);
            }
            return true;
        }
        if (!strcmp(src, "app")) {
            if (!hc_apps_list || !hc_apps_list->row(i, r->title, sizeof(r->title), r->ver, sizeof(r->ver))) return false;
            snprintf(r->ident, sizeof(r->ident), "%s", r->title);
            return true;
        }
        if (!strcmp(src, "cmline")) {
            if (i < 0 || i >= hc_cm_lines()) return false;
            snprintf(r->ident, sizeof(r->ident), "%d", i);
            char fl[HC_CM_LINE + 8];
            snprintf(r->title, sizeof(r->title), "%s", hc_cm_flat(i, 0, fl, sizeof(fl)));
            return true;
        }
        return false;
    }

    int cursor(const char *src) override
    {
        if (!strcmp(src, "entry")) return cfg.n ? nv.sel : -1;
        if (!strcmp(src, "file")) return nv.bn ? nv.bsel : -1;
        if (!strcmp(src, "cmline")) return nv.cm_top;
        if (!strcmp(src, "app")) return hc_apps_list && hc_apps_list->count() ? hc_apps_list->sel() : -1;
        return -1;
    }

    void focus(const char *src, int i) override
    {
        hc_arm_drop(HARM_END_GONE);
        if (!strcmp(src, "entry")) {
            hc_nav_focus(0, i);
        } else if (!strcmp(src, "file")) {
            hc_nav_focus(1, i);
        } else if (!strcmp(src, "cmline")) {
            hc_nav_focus(2, i);
        } else if (!strcmp(src, "app") && hc_apps_list) {
            hc_apps_list->select(i);
        }
        touched();
    }

    bool field(const char *key, HField *f) override
    {
        memset(f, 0, sizeof(*f));
        f->visible = true;
        f->enabled = true;
        int kind = hc_set_kind_of(key);
        if (kind >= 0) {
            int kinds[HC_SET_KINDS_CAP], n = hc_set_kinds(kinds);
            f->visible = false;                                      // shown now: on the tab that is up and not behind a page
            for (int i = 0; i < n; i++) {
                f->visible = f->visible || kinds[i] == kind;
            }
            char v[64];
            const char *name, *help;
            int kinds2[HC_SET_KINDS_CAP], n2 = hc_set_kinds(kinds2);
            bool selected = n2 > 0 && kinds2[nv.ssel < n2 ? nv.ssel : 0] == kind;
            hc_set_row_text(kind, name, v, help, selected);         // the chip is asked for the flash lock's help of the selected row only
            snprintf(f->value, sizeof(f->value), "%s", v);
            snprintf(f->help, sizeof(f->help), "%s", help);
            f->on = hc_set_toggle_state(kind);
            return true;
        }
        if (!strncmp(key, "eth.", 4) && (!strcmp(key + 4, "state") || !strcmp(key + 4, "addr") || !strcmp(key + 4, "mac"))) {
            static HcEthTexts et;
            hc_eth_texts(&et);
            const HcCell &c = key[4] == 's' ? et.a : key[4] == 'a' ? et.b : et.c;
            snprintf(f->value, sizeof(f->value), "%s", c.text);
            return true;
        }
        int er = hc_eth_row_of(key);                                 // T328 D13: the Ethernet page's rows, as the WiFi page's
        if (er >= 0) {
            const WifiNetCfg &ec = hc_status().ecfg;
            const bool ok = hc_status().ecfg_ok;
            if (!ok) {
                snprintf(f->value, sizeof(f->value), "(no Ethernet store)");
                f->enabled = false;
            } else if (er == EN_DHCP) {
                snprintf(f->value, sizeof(f->value), "%s", ec.dhcp ? "Enabled" : "Disabled");
                f->on = ec.dhcp;
            } else {
                snprintf(f->value, sizeof(f->value), "%s", er == EN_IP ? ec.ip : er == EN_MASK ? ec.netmask : er == EN_GW ? ec.gateway : ec.dns);
                f->enabled = !ec.dhcp;
                if (ec.dhcp) snprintf(f->help, sizeof(f->help), "The static addresses are used when DHCP is disabled");
            }
            return true;
        }
        int wr = hc_wifi_row_of(key);
        if (wr >= 0) {
            if (wr == NS_RADIO) {
                snprintf(f->value, sizeof(f->value), "%s", hc_wifi_radio_text(c_wifi));
                f->on = !(c_wifi.state == WN_NO_MODULE || c_wifi.state == WN_DISABLED || c_wifi.state == WN_OFF);
                f->enabled = c_wifi.state != WN_NO_MODULE;
            } else if (!c_wcfg_ok) {
                snprintf(f->value, sizeof(f->value), "(no WiFi store)");
                f->enabled = false;
            } else if (wr == NS_DHCP) {
                snprintf(f->value, sizeof(f->value), "%s", c_wcfg.dhcp ? "Enabled" : "Disabled");
                f->on = c_wcfg.dhcp;
            } else {
                snprintf(f->value, sizeof(f->value), "%s", wr == NS_IP ? c_wcfg.ip : wr == NS_MASK ? c_wcfg.netmask : wr == NS_GW ? c_wcfg.gateway : c_wcfg.dns);
                f->enabled = !c_wcfg.dhcp;
                if (c_wcfg.dhcp) snprintf(f->help, sizeof(f->help), "The static addresses are used when DHCP is disabled");
            }
            return true;
        }
        char st[160];
        const char *wnet, *wip;
        if (!strncmp(key, "wifi.", 5) || !strncmp(key, "net.wifi_", 9)) {
            hc_wifi_texts3(st, wnet, wip);
            const char *k = key[0] == 'w' ? key + 5 : key + 9;
            if (!strcmp(k, "state")) { snprintf(f->value, sizeof(f->value), "%s", st); return true; }
            if (!strcmp(k, "net")) { snprintf(f->value, sizeof(f->value), "%s", wnet); return true; }
            if (!strcmp(k, "addr")) { snprintf(f->value, sizeof(f->value), "%s", wip); return true; }
            if (!strcmp(k, "mac")) {
                bool mod = c_wifi.state != WN_NO_MODULE && c_wifi.mac[0];
                snprintf(f->value, sizeof(f->value), "%s%s%s", mod ? c_wifi.mac : "(none)", mod && c_wifi.module[0] ? "    " : "", mod ? c_wifi.module : "");
                return true;
            }
        }
        if (!strcmp(key, "net.eth")) {
            snprintf(f->value, sizeof(f->value), c_enet ? "link up, %s" : "no link or no address yet%s", c_enet ? c_eip : "");
            return true;
        }
        if (!strcmp(key, "net.ftp")) {
            ftp_state_text(ftp_state_now(), c_net, f->value, sizeof(f->value));
            return true;
        }
        if (!strcmp(key, "net.note")) {
            snprintf(f->value, sizeof(f->value), "%s", nv.nnote[0] ? nv.nnote : "Ethernet and WiFi are set in the rows below.");
            return true;
        }
        if (!strcmp(key, "cores.head")) {
            char h[HC_CM_LINE];
            int hc;
            hc_cm_head(h, sizeof(h), &hc);
            snprintf(f->value, sizeof(f->value), "%s", h);
            f->enabled = nv.cm_mode == HCM_LIST && hc_cm_ndelete() > 0;
            return true;
        }
        return false;
    }

    void field_focus(const char *key) override
    {
        hc_arm_drop(HARM_END_GONE);
        int kind = hc_set_kind_of(key);
        if (kind >= 0) {
            if (hc_set_tab_of(kind) >= 0) {
                hc_ui_set_tab(hc_set_tab_of(kind));                  // T328: a row's id brings its tab up (and the tab reads what it shows)
            }
            int kinds[HC_SET_KINDS_CAP], n = hc_set_kinds(kinds);
            for (int i = 0; i < n; i++) {
                if (kinds[i] == kind) {
                    hc_nav_set_ssel(i);
                }
            }
        } else {
            int wr = hc_wifi_row_of(key);
            int er = hc_eth_row_of(key);
            if (wr >= 0) {
                hc_nav_set_nsel(wr);
            } else if (er >= 0) {
                hc_nav_set_nsel(er);
            }
        }
        touched();
    }

    int field_step(const char *key, int dir, char *why, int n) override
    {
        if (hc_dl_reading()) {
            snprintf(why, n, "F5 is reading the registries");
            return 1;
        }
        hc_arm_drop(HARM_END_GONE);
        if (!strcmp(key, "pick.here")) {
            if (nv.br_mode != HCB_PICK) {
                snprintf(why, n, "no folder pick is open");
                return 1;
            }
            hc_ui_pick_confirm();
            touched();
            return 0;
        }
        int kind = hc_set_kind_of(key);
        if (kind >= 0) {
            if (hc_set_tab_of(kind) >= 0) {
                hc_ui_set_tab(hc_set_tab_of(kind));                  // T328: a row's id brings its tab up (and the tab reads what it shows)
            }
            int kinds[HC_SET_KINDS_CAP], cnt = hc_set_kinds(kinds), at = -1;
            for (int i = 0; i < cnt; i++) {
                if (kinds[i] == kind) {
                    at = i;
                }
            }
            if (at < 0) {
                snprintf(why, n, "that row is not on the page now");
                return 1;
            }
            if (hc_set_is_action(kind)) {                           // T327 Q7 review: the four action rows of tab 3 run on RETURN only (dir 2); a step to the left or right does nothing, as at the keyboard
                if (dir != 2) {
                    snprintf(why, n, "only RETURN runs this row");
                    return 1;
                }
                dir = 1;
            }
            hc_nav_set_ssel(at);
            if (kind == SK_HDMI) {                                  // the Picture row has no step: RETURN opens the page of the modes (settings_key), so does the page's row
                hc_ui_pm_open();
                touched();
                return 0;
            }
            hc_ui_settings_change(kind, dir > 0 ? 1 : -1);
            touched();
            return 0;
        }
        int wr = hc_wifi_row_of(key);
        if (wr >= 0 && nv.wm_mode) {
            hc_nav_set_nsel(wr);
            hc_ui_wifi_key(dir < 0 ? HCA_WIFI_DEC : HCA_WIFI_INC, -1);
            touched();
            return 0;
        }
        int er = hc_eth_row_of(key);
        if (er >= 0 && nv.em_mode) {
            hc_nav_set_nsel(er);
            hc_ui_eth_key(dir < 0 ? HCA_WIFI_DEC : HCA_WIFI_INC, -1);
            touched();
            return 0;
        }
        snprintf(why, n, "no such field");
        return 1;
    }

    int field_set(const char *key, const char *value, char *why, int n) override
    {
        int kind = hc_set_kind_of(key);
        if (kind == SK_AV) {                              // T259 P5: Off, RGB or S-Video by name; on is RGB as before
            int m = !strcasecmp(value, "off") || !strcmp(value, "0") ? 0 : !strcasecmp(value, "rgb") || !strcasecmp(value, "on") || !strcmp(value, "1") ? 1
                  : !strcasecmp(value, "s-video") || !strcasecmp(value, "svideo") || !strcmp(value, "2") ? 2 : -1;
            if (m < 0) {
                snprintf(why, n, "off, rgb or s-video");
                return 1;
            }
            hc_av_set(m);
            snprintf(why, n, "%s", m == 2 ? "Analogue out: S-Video" : m ? "Analogue out: RGB" : "Analogue out: off");
            touched();
            return 0;
        }
        if (kind == SK_AVCOL) {                           // T259 D32: Auto, NTSC or PAL by name
            int m = !strcasecmp(value, "auto") || !strcmp(value, "0") ? 0 : !strcasecmp(value, "ntsc") || !strcmp(value, "1") ? 1 : !strcasecmp(value, "pal") || !strcmp(value, "2") ? 2 : -1;
            if (m < 0) {
                snprintf(why, n, "auto, ntsc or pal");
                return 1;
            }
            hc_avcol_set(m);
            snprintf(why, n, "%s", m == 2 ? "A/V colour: PAL" : m ? "A/V colour: NTSC" : "A/V colour: Auto");
            touched();
            return 0;
        }
        if (kind == SK_SYNCPAUSE || kind == SK_CONFIRM) {  // T395: by name
            const bool pause = kind == SK_SYNCPAUSE;
            const VidTime *list = pause ? VID_SYNC_PAUSE : VID_CONFIRM_TIME;
            const int count = pause ? VID_SYNC_PAUSE_COUNT : VID_CONFIRM_COUNT;
            const char *title = pause ? "Sync pause" : "Confirm time";
            const int i = video_time_find(list, count, value);
            if (i < 0) {
                snprintf(why, n, "%s", pause ? "short, 0.3 s, 0.6 s, 1 s or 2 s" : "8 s, 12 s, 20 s or 30 s");
                return 1;
            }
            if (!(pause ? hv_sync_pause_set(i) : hv_confirm_time_set(i))) {
                char b[96], w[64];
                snprintf(w, sizeof(w), "%s: host.cfg could not be written", title);
                snprintf(why, n, "%s", hc_save_failed_text(b, sizeof(b), w));
                return 1;
            }
            snprintf(why, n, "%s: %s - used at the next change of the picture", title, list[i].name);
            touched();
            return 0;
        }
        if (kind == SK_COREAPP) {                         // T297 D16: Core medium or Flash by name (T415 D3: "sd" and "SD card" still work)
            int m = !strcasecmp(value, "medium") || !strcasecmp(value, "core medium") || !strcasecmp(value, "sd") || !strcasecmp(value, "sd card") || !strcmp(value, "0") ? 0 : !strcasecmp(value, "flash") || !strcmp(value, "1") ? 1 : -1;
            if (m < 0) {
                snprintf(why, n, "medium or flash");
                return 1;
            }
            if (!hs_app_flash_set(m == 1)) {
                char b[96];
                snprintf(why, n, "%s", hc_save_failed_text(b, sizeof(b), "Core program: host.cfg could not be written"));
                return 1;
            }
            snprintf(why, n, "%s", m ? "Core program: Flash - later starts are fast starts" : "Core program: Core medium - no fast start for large cores");
            touched();
            return 0;
        }
        if (kind == SK_CORECHECK) {                       // T297 D17: Off or On by name
            int m = !strcasecmp(value, "off") || !strcmp(value, "0") ? 0 : !strcasecmp(value, "on") || !strcmp(value, "1") ? 1 : -1;
            if (m < 0) {
                snprintf(why, n, "off or on");
                return 1;
            }
            if (!hs_core_check_set(m == 1)) {
                char b[96];
                snprintf(why, n, "%s", hc_save_failed_text(b, sizeof(b), "Check the core copy: host.cfg could not be written"));
                return 1;
            }
            snprintf(why, n, "%s", m ? "Check the core copy: On - every core start takes longer" : "Check the core copy: Off");
            touched();
            return 0;
        }
        if (kind == SK_JOYMENU) {                         // T287 D1: Off or On by name
            int m = !strcasecmp(value, "off") || !strcmp(value, "0") ? 0 : !strcasecmp(value, "on") || !strcmp(value, "1") ? 1 : -1;
            if (m < 0) {
                snprintf(why, n, "off or on");
                return 1;
            }
            if (!hs_joystick_menu_set(m == 1)) {
                char b[96];
                snprintf(why, n, "%s", hc_save_failed_text(b, sizeof(b), "Joystick in menus: host.cfg could not be written"));
                return 1;
            }
            snprintf(why, n, "%s", m ? "Joystick in menus: On - a core follows at its next start" : "Joystick in menus: Off - the menus answer the keyboard only");
            touched();
            return 0;
        }
        if (kind >= SK_LED1 && kind <= SK_LED3) {         // T385 D1: one of ledshare.h's values by name
            const int led = kind - SK_LED1, v = ledshare_index(value);
            if (v < 0) {
                snprintf(why, n, "auto, off, power, drive, drive idle, hard disk or audio filter");
                return 1;
            }
            if (!hs_led_set(led, v)) {
                char b[96], m[48];
                snprintf(m, sizeof(m), "%s: host.cfg could not be written", ledshare_item(led));
                snprintf(why, n, "%s", hc_save_failed_text(b, sizeof(b), m));
                return 1;
            }
            snprintf(why, n, "%s: %s - a core follows at its next start", ledshare_item(led), ledshare_labels()[v]);
            touched();
            return 0;
        }
        if (kind == SK_BOOT) {                            // T290 D8: Auto, Last or Menu by name
            int m = !strcasecmp(value, "auto") || !strcmp(value, "0") ? BOOT_AUTO : !strcasecmp(value, "last") || !strcmp(value, "1") ? BOOT_LAST
                  : !strcasecmp(value, "menu") || !strcmp(value, "2") ? BOOT_MENU : -1;
            if (m < 0) {
                snprintf(why, n, "auto, last or menu");
                return 1;
            }
            hc_ui_cfg_after(hc_boot_set(m));
            snprintf(why, n, "%s", m == BOOT_AUTO ? "Auto: the auto core starts at power-on" : m == BOOT_LAST ? "Last: the core started last starts at power-on"
                                                                                                     : "Menu: the boot menu comes up at power-on");
            touched();
            return 0;
        }
        if (kind == SK_PROTECT || kind == SK_FTP || kind == SK_NTP) {
            bool want;
            if (!parse_bool(value, &want)) {
                snprintf(why, n, "on or off");
                return 1;
            }
            if (kind == SK_PROTECT && !HOSTAPP_FLASH_LOCK) {
                snprintf(why, n, "this build has no flash lock");
                return 1;
            }
            if (kind == SK_PROTECT) {
                hc_protect_set(want);
                snprintf(why, n, "%s", want ? "Flash protection on: a large core cannot write the host or its app" : "Flash protection off: a large core can write the whole flash");
            } else if (kind == SK_FTP) {
                hc_ftp_set(want);                         // stored in host.cfg and effectuated (ftpd.cc follows its setting)
                snprintf(why, n, "%s", want ? "FTP service on" : "FTP service off");
            } else {
                ntp_state_set(want);                      // T331 P5 (#436): the same for the SNTP client
                snprintf(why, n, "%s", want ? "NTP on" : "NTP off");
            }
            touched();
            return 0;
        }
        if (kind == SK_HDMI) {
            int id = -1;
            if (value[0] && strcasecmp(value, "screen") && strcasecmp(value, "auto")) {
                id = -2;
                for (int i = 0; i < VID_HDMI_COUNT; i++) {
                    if (!strcasecmp(value, video_hdmi_name(i))) {
                        id = i;
                    }
                }
                if (id == -2) {
                    snprintf(why, n, "no such picture mode (the names the screen offers, or screen)");
                    return 1;
                }
            }
            if (!(g_env.picture_set && g_env.picture_set(g_env.ctx, id, "saved"))) {
                snprintf(why, n, "%s", nv.note);
                return 1;
            }
            return 0;
        }
        if (kind == SK_APPSLOT) {
            char *e = 0;
            const long v = strtol(value, &e, 10);
            if (!value[0] || *e || !hc_fh_app_slot_set((uint32_t)v, why, n)) {
                if (!why[0]) snprintf(why, n, "256 to 1024 clusters in steps of 64");
                return 1;
            }
            hc_fh_app_slot_text(why, n);
            touched();
            return 0;
        }
        if (kind == SK_FHBACKUP || kind == SK_SHOWTEST) {
            const bool fh = kind == SK_FHBACKUP;
            bool want;
            if (fh && (!strcasecmp(value, "ddr2") || !strcasecmp(value, "medium"))) {
                want = !strcasecmp(value, "medium");
            } else if (fh || !parse_bool(value, &want)) {
                snprintf(why, n, fh ? "ddr2 or medium" : "on or off");
                return 1;
            }
            char m[120];
            if ((fh ? hc_fh_backup_medium() : hc_reg_show_test()) != want) {
                if (fh) {
                    hc_fh_backup_step(m, sizeof(m));
                } else {
                    hc_reg_show_test_toggle(m, sizeof(m));
                }
                if ((fh ? hc_fh_backup_medium() : hc_reg_show_test()) != want) {
                    snprintf(why, n, "%s", m);
                    return 1;
                }
                snprintf(why, n, "%s", m);
                touched();
            }
            return 0;
        }
        int wr = hc_wifi_row_of(key);
        if (wr == NS_RADIO || wr == NS_DHCP) {
            bool want;
            if (!parse_bool(value, &want)) {
                snprintf(why, n, "on or off");
                return 1;
            }
            const int r = hc_wifi_set_on(*g_env.wifi, wr, want, why, n);
            touched();
            return r;
        }
        if (wr >= NS_IP) {
            if (hc_wifi_set_addr(*g_env.wifi, wr, value, why, n)) {
                return 1;
            }
            if (g_env.history) g_env.history(g_env.ctx, value);
            touched();
            return 0;
        }
        int er = hc_eth_row_of(key);                                  // T328 D13
        if (er == EN_DHCP) {
            bool want;
            if (!parse_bool(value, &want)) {
                snprintf(why, n, "on or off");
                return 1;
            }
            const int r = g_env.eth ? hc_wifi_set_on(*g_env.eth, NS_DHCP, want, why, n) : 1;
            if (!g_env.eth) snprintf(why, n, "no Ethernet store");
            touched();
            return r;
        }
        if (er >= EN_IP) {
            if (!g_env.eth || hc_wifi_set_addr(*g_env.eth, NS_DHCP + er, value, why, n)) {
                if (!g_env.eth) snprintf(why, n, "no Ethernet store");
                return 1;
            }
            if (g_env.history) g_env.history(g_env.ctx, value);
            touched();
            return 0;
        }
        snprintf(why, n, "no such setting");
        return 1;
    }

    bool text(const char *what, char *out, int n) override
    {
        out[0] = 0;
        if (!strcmp(what, "path")) {
            if (nv.view != HCV_BROWSE) return false;
            snprintf(out, n, "%s", nv.bpath);
            return true;
        }
        if (!strcmp(what, "marks")) {                       // T393: how many rows are marked, and the marks' revision
            snprintf(out, n, "%d/%u", hc_marks().count(), hc_marks_rev());
            return true;
        }
        if (!strcmp(what, "bpath")) {                       // the browser's folder, whatever the view
            snprintf(out, n, "%s", nv.bpath);
            return true;
        }
        if (!strcmp(what, "crumb")) {
            if (nv.view == HCV_APPS) {
                snprintf(out, n, "Host / %s", APPS_PAGE_TITLE);
            } else if (nv.view < HCV_COLORS) {
                snprintf(out, n, "Host / %s", hc_nav_title(nv.view));
            } else {
                snprintf(out, n, "Host / Colour test");
            }
            return true;
        }
        if (!strcmp(what, "footer")) {
            const char *sf = g_env.footer ? g_env.footer(g_env.ctx) : 0;
            const char *f = sf ? sf : (nv.view == HCV_MENU ? hc_menu_foot() : (nv.view == HCV_EDIT ? hc_edit_foot() : nv.view == HCV_SET ? hc_foot(hc_set_foot()) : nv.view != HCV_COLORS ? hc_foot_of_view(nv.view) : ""));   // F8: the tab's foot or the question's, as the screen's (hc_set_foot)
            snprintf(out, n, "%s", f ? f : "");
            return true;
        }
        if (!strcmp(what, "note")) {
            snprintf(out, n, "%s", nv.note);
            return true;
        }
        if (!strcmp(what, "chips")) {
            snprintf(out, n, "%s%s%s", hc_chip_net_text(), c_media[0] ? " | " : "", c_media);
            return true;
        }
        if (!strcmp(what, "cursor")) {
            if (nv.view != HCV_SET) return false;
            if (nv.cm_mode != HCM_OFF) return false;
            if (nv.wm_mode) {
                snprintf(out, n, "%s", hc_wifi_field_name(nv.nsel < NS_N ? nv.nsel : 0));
                return true;
            }
            if (nv.em_mode) {
                snprintf(out, n, "%s", hc_eth_field_name(nv.nsel < EN_N ? nv.nsel : 0));
                return true;
            }
            int kinds[HC_SET_KINDS_CAP], cnt = hc_set_kinds(kinds);
            if (cnt == 0) return false;
            hc_set_key_at(kinds[nv.ssel < cnt ? nv.ssel : 0], out, n);
            return true;
        }
        if (!strcmp(what, "detail")) {
            if (nv.bsel < 0 || nv.bsel >= nv.bn) return false;
            char sz[24];
            ui_size_text(sz, sizeof(sz), nv.bl[nv.bsel].size64);
            if (nv.bl[nv.bsel].dir) {
                snprintf(out, n, "%s (folder)", nv.bl[nv.bsel].name);
            } else {
                snprintf(out, n, "%s, %s", nv.bl[nv.bsel].name, sz);
            }
            return true;
        }
        return false;
    }

    int browse_goto(const char *path, char *why, int n) override
    {
        if (!hc_browse_goto(path, why, n)) {
            return 1;
        }
        touched();
        return 0;
    }

    // ---- T192 D21: the arm of a destructive row action, for the API. The code that arms and that runs is the board's own key's (entry_remove_arm, browse_delete_arm,
    // wf_forget_try_arm; the *_run functions); this part only gets the screen to the right place and keeps the token.
    int arm(int act, int row, const char *ident, uint32_t *token, char *why, int n) override
    {
        if (hv_state()->pending) {
            snprintf(why, n, "a picture change waits for a key");
            return HARM_BUSY;
        }
        if (hc_dl_reading()) {
            snprintf(why, n, "F5 is reading the registries");
            return HARM_BUSY;
        }
        if (nv.br_mode != HCB_NORMAL || hc_fo_replace_pending() || nv.cm_mode != HCM_OFF) {   // go() would end these silently: a target pick, a pending question, the ask-twice state
            snprintf(why, n, "a pick, a question or a confirmation of the screen is open");
            return HARM_BUSY;
        }
        hc_arm_drop(HARM_END_GONE);                            // an arm of the board's own keys gives way
        touched();
        switch (act) {
        case HARM_ENTRY_REMOVE:
            if (row < 0 || row >= cfg.n || strcmp(cfg.e[row].name, ident)) {
                snprintf(why, n, "that entry is not there any more");
                return HARM_REFUSED;
            }
            if (nv.view != HCV_EDIT) {
                hc_ui_go(HCV_EDIT);
            }
            hc_nav_set_sel(row);
            hc_nav_edit_first(cfg.n);
            hc_ui_entry_remove_arm(nv.sel);
            break;
        case HARM_FILE_DELETE: {
            if (nv.view != HCV_BROWSE) {
                hc_ui_go(HCV_BROWSE);
            }
            int at = -1;
            if (row >= 0 && row < nv.bn && !strcmp(nv.bl[row].name, ident)) {
                at = row;                                          // the row itself: a cut name (T393) reads like the whole name of another file
            }
            for (int i = 0; at < 0 && i < nv.bn; i++) {
                if (!strcmp(nv.bl[i].name, ident)) {
                    at = i;
                }
            }
            if (at < 0) {
                snprintf(why, n, "that file is not there any more");
                return HARM_REFUSED;
            }
            hc_nav_set_bsel(at);
            hc_note_clear();
            char path[200];
            const char *warn;
            int c = hc_ui_delete_check(path, sizeof(path), &warn);
            if (c == 1) {
                snprintf(why, n, "%s", hc_browse_at_media() ? "a medium is not deleted here" : "the parent folder row cannot be deleted");
                return HARM_REFUSED;
            }
            if (c == 2) {
                hc_ui_note(warn, HCT_WARN);
                snprintf(why, n, "%s", warn);
                return HARM_REFUSED;
            }
            hc_ui_delete_arm(path);
            break;
        }
        case HARM_WIFI_FORGET:
            if (!(nv.view == HCV_SET && nv.wm_mode)) {
                hc_ui_go(HCV_SET);
                hc_nav_wifi_open();
            }
            wifi_net_status(&hc_status().wifi);                      // the reason must be the module's state now, not the last look
            if (const char *reason = hc_ui_wifi_forget_arm()) {
                snprintf(why, n, "%s", reason);
                return HARM_REFUSED;
            }
            break;
        default:
            snprintf(why, n, "no such action");
            return HARM_REFUSED;
        }
        *token = hc_arm().token;
        return HARM_ARMED;
    }

    // The arm's note is taken away when it is still the line on the screen.
    static void arm_note_off(void)
    {
        if (hc_arm().act == AR_WIFI) {
            if (!strcmp(nv.nnote, hc_arm().note)) hc_nnote_clear();
        } else if (!strcmp(nv.note, hc_arm().note)) {
            hc_note_clear();
        }
    }

    bool confirm(uint32_t token, char *why, int n) override
    {
        if (!hc_arm().act || hc_arm().token != token) {
            snprintf(why, n, "Not done: the screen is not armed for it any more");
            return false;
        }
        const int act = hc_arm().act, row = hc_arm().row;
        char name[sizeof(hc_arm().name)];
        snprintf(name, sizeof(name), "%s", hc_arm().name);
        arm_note_off();
        hc_arm_quiet();
        touched();
        if (act == AR_ENTRY && nv.view == HCV_EDIT && row >= 0 && row < cfg.n && !strcmp(cfg.e[row].name, name)) {
            hc_nav_set_sel(row);
            hc_ui_entry_remove_run(nv.sel);
            return true;
        }
        if (act == AR_FILE && nv.view == HCV_BROWSE && nv.br_mode == HCB_NORMAL && !hc_fo_replace_pending() && row >= 0 && row < nv.bn && !strcmp(nv.bl[row].name, name)) {
            char path[200];
            const char *warn;
            hc_nav_set_bsel(row);
            if (hc_ui_delete_check(path, sizeof(path), &warn) == 0) {
                hc_ui_delete_run(path);
                return true;
            }
        }
        if (act == AR_WIFI && nv.view == HCV_SET && nv.wm_mode) {
            return hc_wifi_forget_confirm(*g_env.wifi, why, n);
        }
        snprintf(why, n, "Not done: the row is not there any more");
        return false;
    }

    void disarm(uint32_t token) override
    {
        if (!hc_arm().act || hc_arm().token != token) {
            return;
        }
        arm_note_off();
        hc_arm_quiet();
        touched();
    }

    bool armed(uint32_t token) override { return hc_arm().act && hc_arm().token == token; }

    bool arm_question(int act, int row, char *out, int n) override
    {
        if (act != HARM_FILE_DELETE || row < 0 || row >= nv.bn) {
            return false;
        }
        const char *warn = 0;
        if (hc_marks().count()) {
            return !hc_fo_delete_list(nv.bpath, hc_marks(), false, out, n, &warn);
        }
        if (!nv.bl[row].dir || !strcmp(nv.bl[row].name, "..")) {
            return false;
        }
        const HcFoRow r = { true, nv.bpath, nv.bl[row].name, true };
        char path[200];
        snprintf(path, sizeof(path), "%s%s%s", nv.bpath, strcmp(nv.bpath, "/") ? "/" : "", nv.bl[row].name);
        FoNames one;
        one.add(nv.bl[row].name);
        return hc_fo_delete_folder(r, path) && !hc_fo_delete_list(nv.bpath, one, false, out, n, &warn);
    }

    uint32_t arm_open(char *note, int n, int *act) override
    {
        if (!hc_arm().act) {
            return 0;
        }
        if (note && n > 0) {
            snprintf(note, n, "%s", hc_arm().note);
        }
        if (act) {
            *act = hc_arm().act == AR_WIFI ? HARM_WIFI_FORGET : hc_arm().act == AR_FILE ? HARM_FILE_DELETE : HARM_ENTRY_REMOVE;
        }
        return hc_arm().token;
    }
};

HcModel g_model;

}  // namespace

HostModel *hc_model(void) { return &g_model; }
