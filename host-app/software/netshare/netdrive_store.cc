#include "netdrive_store.h"
#include "filemanager.h"
#include "setloc.h"
#include "FreeRTOS.h"
#include "task.h"
#include "lwip/netif.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>

#define NDCFG_FILE  setloc_cpath(SETF_NETDRIVES_CFG)     // T358: where they lie is the settings block's (setloc.h)
#define NDCFG_PW    setloc_cpath(SETF_NETDRIVES_PW)

using namespace netshare;

namespace {

NetDriveCfg g_cfg[NETDRIVE_MAX];
int g_n;
NdWriteFn g_writer;

bool g_unread;                   // T360: a file of the list is there and could not be read at the start: the list in memory is not the list, it is not written over the file
bool g_pw_unsafe;                // T358 review F4: the passwords' file could not be made private: it is neither read nor written

// The file's length; -1: it is not there; -2: it is there, or its medium is not, and it cannot be read now.
int read_file(const char *path, bool priv, char *buf, int cap)
{
    if (priv && g_pw_unsafe) {
        return -1;
    }
    FileManager *fm = FileManager::getFileManager();
    ::File *f = 0;
    FRESULT r = priv ? fm->fopen_private(path, FA_READ, &f) : fm->fopen(path, FA_READ, &f);
    if (r != FR_OK || !f) {
        return (r == FR_NO_FILE || r == FR_NO_PATH) && strncmp(path, "/?", 2) ? -1 : -2;
    }
    uint32_t got = 0, total = 0;
    r = FR_OK;
    while (total < (uint32_t)cap - 1 && (r = f->read(buf + total, cap - 1 - total, &got)) == FR_OK && got) {
        total += got;
    }
    fm->fclose(f);
    if (r != FR_OK) {
        return -2;
    }
    buf[total] = 0;
    return (int)total;
}

bool write_file(const char *path, bool priv, const char *data, int n)
{
    if (priv && g_pw_unsafe) {
        return false;
    }
    if (g_writer) {
        return g_writer(path, data, n, priv);
    }
    FileManager *fm = FileManager::getFileManager();
    ::File *f = 0;
    uint8_t flags = FA_WRITE | FA_CREATE_ALWAYS;
    FRESULT r = priv ? fm->fopen_private(path, flags, &f) : fm->fopen(path, flags, &f);
    if (r != FR_OK || !f) {
        return false;
    }
    uint32_t put = 0;
    bool ok = n == 0 || (f->write(data, n, &put) == FR_OK && put == (uint32_t)n);
    ok = f->sync() == FR_OK && ok;
    return fm->fclose(f) == FR_OK && ok;
}

bool same(const Config &a, const Config &b)
{
    return a.type == b.type && !strcmp(a.server, b.server) && !strcmp(a.path, b.path) && !strcmp(a.user, b.user) && !strcmp(a.domain, b.domain) &&
           !strcmp(a.password, b.password) && a.read_only == b.read_only && a.uid == b.uid && a.gid == b.gid;
}

// make the drives equal to g_cfg
void apply()
{
    NetDriveInfo ni;
    for (int i = 0; netdrive_info(i, &ni);) {
        bool keep = false;
        for (int k = 0; k < g_n; k++) {
            Config cur;
            if (!strcasecmp(g_cfg[k].c.name, ni.name) && netdrive_config(ni.name, &cur) && same(cur, g_cfg[k].c)) {
                keep = true;
            }
        }
        if (!keep) {
            netdrive_remove(ni.name);       // the list shrinks: look at the same index again
        } else {
            i++;
        }
    }
    for (int k = 0; k < g_n; k++) {
        if (!netdrive_find(g_cfg[k].c.name, 0)) {
            const char *why = "";
            if (!netdrive_add(g_cfg[k].c, &why)) {
                printf("[NET] drive '%s' not set up: %s\n", g_cfg[k].c.name, why);
            }
        }
    }
}

// "Connect at start" waits for the network: DHCP takes seconds after the machine is up (measured in ue2emu: the first try came before the address and failed with "No network").
// Up to 60 s; then the drive is tried anyway, so a drive with a fixed server name still says what is wrong.
bool net_has_address(void)
{
    return netif_default && netif_is_up(netif_default) && !ip4_addr_isany_val(*netif_ip4_addr(netif_default));
}

void start_task(void *)
{
    for (int i = 0; i < 120 && !net_has_address(); i++) {
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    for (int k = 0; k < g_n; k++) {
        if (g_cfg[k].connect_at_start) {
            Config c = g_cfg[k].c;
            netdrive_connect(c.name);
        }
    }
    vTaskDelete(NULL);
}

}   // namespace

// The two files into g_cfg; false when one of them could not be read.
static bool list_read(void)
{
    static char cfg[4096], pw[2048];
    int a = read_file(NDCFG_FILE, false, cfg, sizeof(cfg));
    int b = read_file(NDCFG_PW, true, pw, sizeof(pw));
    g_unread = a < -1 || b < -1;
    if (!g_unread || a >= 0) {
        g_n = a < 0 ? 0 : ndcfg_parse(cfg, b < 0 ? 0 : pw, g_cfg, NETDRIVE_MAX);
    }
    memset(cfg, 0, sizeof(cfg));
    memset(pw, 0, sizeof(pw));
    return !g_unread;
}

void netdrive_set_writer(NdWriteFn w) { g_writer = w; }

void netdrive_start()
{
    // T358 review F4: the file lies in the settings block's folder, however deep: its whole path is registered (a path that does not fit is refused, never cut) and the file is not used without it. The settings
    // block registers the other secrets (fm_setloc_protect_secrets); a medium that is not there gives no path and nothing to protect.
    const char *pwp = NDCFG_PW;
    g_pw_unsafe = false;
    if (strncmp(pwp, "/?", 2) && !FileManager::getFileManager()->add_private_file(pwp)) {
        g_pw_unsafe = true;
        printf("[NET] %s cannot be kept private (path too long): the passwords are neither read nor written\n", pwp);
    }
    list_read();
    apply();
    bool any = false;
    for (int k = 0; k < g_n; k++) {
        any |= g_cfg[k].connect_at_start;
    }
    if (any) {
        xTaskCreate(start_task, "Net start", 3 * configMINIMAL_STACK_SIZE, NULL, tskIDLE_PRIORITY + 1, NULL);
    }
}

int netdrive_list(NetDriveCfg *out, int max)
{
    int n = g_n < max ? g_n : max;
    for (int i = 0; i < n; i++) {
        out[i] = g_cfg[i];
        out[i].has_password = g_cfg[i].c.password[0] != 0 || g_cfg[i].has_password;
        memset(out[i].c.password, 0, sizeof(out[i].c.password));
    }
    return n;
}

bool netdrive_save(const NetDriveCfg *d, int n, const char **why)
{
    static const char *dummy;
    if (!why) {
        why = &dummy;
    }
    *why = "";
    if (g_unread) {                                                  // nothing is written over a list that is not known; readable again, it is shown and the person makes the change anew
        if (list_read()) {
            apply();
            *why = "The saved list could not be read before. It is back now: open this page again";
        } else {
            *why = "The saved list of network drives cannot be read, so it is not changed";
        }
        return false;
    }
    if (n > NETDRIVE_MAX) {
        *why = "Too many network drives";
        return false;
    }
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < i; k++) {
            if (!strcasecmp(d[i].c.name, d[k].c.name)) {
                *why = "This name is taken by another drive";
                return false;
            }
        }
        bool known = false;                                          // a drive that is set up keeps its name; a new one must not take the name of SD, USB or Flash
        for (int k = 0; k < g_n; k++) {
            known = known || !strcasecmp(g_cfg[k].c.name, d[i].c.name);
        }
        if (!ndcfg_name_ok(d[i].c.name) || (!known && !netdrive_name_ok(d[i].c.name, why))) {
            if (!(*why)[0]) {
                *why = "A network drive needs another name: not SD, Flash, Temp, USB, and no slash, colon or wildcard";
            }
            return false;
        }
    }
    static NetDriveCfg nw[NETDRIVE_MAX];
    for (int i = 0; i < n; i++) {
        nw[i] = d[i];
        if (!nw[i].c.password[0] && nw[i].has_password) {           // the menu does not know it: keep the one we hold
            for (int k = 0; k < g_n; k++) {
                if (!strcasecmp(g_cfg[k].c.name, nw[i].c.name)) {
                    memcpy(nw[i].c.password, g_cfg[k].c.password, sizeof(nw[i].c.password));
                }
            }
        }
        nw[i].has_password = nw[i].c.password[0] != 0;
    }
    static char cfg[4096], pw[2048];
    if (!ndcfg_format_cfg(nw, n, cfg, sizeof(cfg)) || !ndcfg_format_pw(nw, n, pw, sizeof(pw))) {
        *why = "The list of network drives is too long";
        return false;
    }
    bool ok = write_file(NDCFG_PW, true, pw, (int)strlen(pw)) && write_file(NDCFG_FILE, false, cfg, (int)strlen(cfg));
    memset(pw, 0, sizeof(pw));
    if (!ok) {
        *why = "The settings could not be written: the flash drive is busy or full";
        return false;
    }
    for (int i = 0; i < n; i++) {
        g_cfg[i] = nw[i];
    }
    memset(nw, 0, sizeof(nw));
    g_n = n;
    apply();
    return true;
}
