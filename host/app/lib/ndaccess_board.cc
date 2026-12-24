// T352: the board's side of F8 tab 5 (host_core_nd.h): the list of network drives on the flash drive and the drives themselves (netdrive_store.h), and the connection test on a
// task of its own (a connect waits for the server up to op_ms + net_ms: the screen's task never does).
#include "host_core_nd.h"
#include "netdrive_store.h"
#include "FreeRTOS.h"
#include "task.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

using namespace netshare;

static_assert(HC_ND_MAX == NETDRIVE_MAX, "the page holds as many drives as the file manager");

namespace {

void to_row(const NetDriveCfg &c, HcNdRow *r)
{
    memset(r, 0, sizeof(*r));
    snprintf(r->name, sizeof(r->name), "%s", c.c.name);
    r->type = c.c.type == TYPE_SMB ? HCND_SMB : HCND_NFS;
    snprintf(r->server, sizeof(r->server), "%s", c.c.server);
    snprintf(r->path, sizeof(r->path), "%s", c.c.path);
    snprintf(r->user, sizeof(r->user), "%s", c.c.user);
    r->read_only = c.c.read_only;
    r->connect_at_start = c.connect_at_start;
    r->has_password = c.has_password;
    NetDriveInfo ni;
    if (netdrive_find(c.c.name, &ni) && ni.tried) {
        r->state = ni.status == ST_OK ? HCND_OK : HCND_OFFLINE;
        snprintf(r->why, sizeof(r->why), "%s", netdrive_status_text(c.c.name));
    }
}

int nd_list(HcNdRow *out, int max)
{
    static NetDriveCfg c[NETDRIVE_MAX];
    int n = netdrive_list(c, max < NETDRIVE_MAX ? max : NETDRIVE_MAX);
    for (int i = 0; i < n; i++) {
        to_row(c[i], &out[i]);
    }
    memset(c, 0, sizeof(c));
    return n;
}

void from_form(const HcNdForm *f, NetDriveCfg *nc)
{
    snprintf(nc->c.name, sizeof(nc->c.name), "%s", f->row.name);
    nc->c.type = f->row.type == HCND_SMB ? TYPE_SMB : TYPE_NFS;
    snprintf(nc->c.server, sizeof(nc->c.server), "%s", f->row.server);
    snprintf(nc->c.path, sizeof(nc->c.path), "%s", f->row.path);
    snprintf(nc->c.user, sizeof(nc->c.user), "%s", f->row.user);
    nc->c.read_only = f->row.read_only;
    nc->connect_at_start = f->row.connect_at_start;
}

// The list as it is stored, changed at `at` (-1 add, with f: the form; null f: remove), and stored again
bool nd_put(const HcNdForm *f, int at, char *why, int n)
{
    static NetDriveCfg c[NETDRIVE_MAX];
    int cnt = netdrive_list(c, NETDRIVE_MAX);
    const char *w = "The drive is gone";
    bool ok = false;
    if (at >= cnt || (at < 0 && (!f || cnt >= NETDRIVE_MAX))) {
        w = at < 0 ? "There are 8 network drives already" : w;
    } else if (!f) {
        for (int i = at; i + 1 < cnt; i++) {
            c[i] = c[i + 1];
        }
        ok = netdrive_save(c, cnt - 1, &w);
    } else {
        NetDriveCfg nc;
        memset(&nc, 0, sizeof(nc));
        if (at >= 0) {
            nc = c[at];                                              // what the page does not ask for (domain, ids, timeouts) stays
        }
        from_form(f, &nc);
        const bool keep = f->pw_mode == HCND_PW_KEEP && at >= 0;
        memset(nc.c.password, 0, sizeof(nc.c.password));             // keep: the store holds it
        if (f->pw_mode == HCND_PW_NEW) {
            snprintf(nc.c.password, sizeof(nc.c.password), "%s", f->password);
        }
        nc.has_password = keep ? c[at].has_password : nc.c.password[0] != 0;
        c[at < 0 ? cnt++ : at] = nc;
        ok = netdrive_save(c, cnt, &w);
        memset(&nc, 0, sizeof(nc));
    }
    snprintf(why, (size_t)n, "%s", ok ? "" : w);
    memset(c, 0, sizeof(c));
    return ok;
}

bool nd_save(const HcNdForm *f, int at, char *why, int n) { return nd_put(f, at, why, n); }
bool nd_remove(int at, char *why, int n) { return at >= 0 && nd_put(0, at, why, n); }

// ---- the test: one at a time, on a task of its own
volatile int g_state;                    // 0 idle, 1 running, 2 done
int g_status;
Config g_cfg;
char g_name[24];                         // the drive that is tested (empty: a drive not saved yet)

void test_task(void *)
{
    Config c = g_cfg;
    memset(&g_cfg, 0, sizeof(g_cfg));
    g_status = netdrive_test(c);
    if (g_name[0]) {
        netdrive_note_test(g_name, g_status);
    }
    memset(&c, 0, sizeof(c));
    g_state = 2;
    vTaskDelete(NULL);
}

bool nd_test_start(const HcNdForm *f, int at)
{
    if (g_state != 0) {
        return false;
    }
    NetDriveInfo ni;
    g_name[0] = 0;
    if (at >= 0 && netdrive_info(at, &ni)) {
        snprintf(g_name, sizeof(g_name), "%s", ni.name);
    }
    if (!g_name[0] || !netdrive_config(g_name, &g_cfg)) {                                    // a drive that is set up: what it runs with, password included
        NetDriveCfg nc;
        memset(&nc, 0, sizeof(nc));
        from_form(f, &nc);
        g_cfg = nc.c;
        snprintf(g_cfg.password, sizeof(g_cfg.password), "%s", f->password);
    }
    g_state = 1;
    if (xTaskCreate(test_task, "Net test", 4 * configMINIMAL_STACK_SIZE, NULL, tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
        g_state = 0;
        memset(&g_cfg, 0, sizeof(g_cfg));
        return false;
    }
    return true;
}

int nd_test_poll(char *text, int n)
{
    if (g_state != 2) {
        return 0;
    }
    g_state = 0;
    snprintf(text, (size_t)n, "%s", status_text((Status)g_status));
    return g_status == ST_OK ? 1 : 2;
}

const HcNdAccess g_access = { nd_list, nd_save, nd_remove, nd_test_start, nd_test_poll };

}  // namespace

void ndaccess_install(void) { hc_nd_install(&g_access); }
