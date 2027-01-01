// T239.4.2 D9: reg_open / reg_close on the board. registry.u2a comes from the MultiCore folder (cores/apps) or the flash drive (T383) through regload.cc, placed in the FreeRTOS heap by the
// board's LibHost (hostapps_board.cc); what only the host has goes to the app as RegHost (regapp.h), the export "reghost" of the library install. When the file
// is missing or does not match this host, regfix.cc writes it from a .txu on the media first. reg_open and reg_close each log the FreeRTOS heap in one line
// ("[registry] heap free ..."), so a run in ue2emu (the real RISC-V image) shows what the app and its client take and that the close gives it back.
#include "regaccess.h"
#include "regload.h"
#include "regfix.h"
#include "hostapps_board.h"
#include "hostfs.h"
#include "appindex.h"
#include "fm_fs.h"
#include "guardnote.h"
#include "trng.h"
#include "netlib_board.h"
#include "FreeRTOS.h"
#include <stdio.h>

namespace {

int h_vsnprintf(char *buf, size_t n, const char *fmt, va_list ap)
{
    return vsnprintf(buf, n, fmt, ap);
}

// Review D6: the generator's ID register (+0 of the block trng_board.cc reads, host/trng.v, 0x10060920) reads 0x52; a host gateware without the block
// reads something else there. trng_ok() is false in both cases; this tells them apart, so the app says "update the host" and not "a health test failed".
static bool trng_id_answers(void)
{
    return *(volatile uint8_t *)0x10060920 == 0x52;
}

const RegHost g_host = { sizeof(RegHost), REGAPP_ABI, https_port, trng_ok, trng_read, trng_id_answers, h_vsnprintf, regload_attach };

RegLoad *g_rig;                  // made on the first open and kept, as the File Browser keeps its zip loader

// regfix.h over the FileManager (hostfs.h) and the client's own environment (regclient_board.cc)
class BoardFix : public RegFixEnv {
public:
    int list(const char *dir, HostDirEntry *out, int max) { return !strcmp(dir, "/") ? hostfs_media(out, max) : hostfs_list(dir, out, max, false); }
    int txu_files(const char *dir, HostDirEntry *out, int max) { return hostfs_list_files(dir, out, max, ".txu"); }
    CorSource *open(const char *path)
    {
        FileSource *s = new FileSource(path);
        if (!s->ok()) {
            delete s;
            return 0;
        }
        return s;
    }
    FoFs &fs() { return rc_board_env().fs(); }
    const char *host_version() { return rc_board_env().host_version(); }
    void log(const char *line) { rc_board_env().log(line); }
};

RegClient *open_file(char *why, int whylen)
{
    CoreFs *fs = fm_fs();
    RegClient *rc = 0;
    bool any = false;
    for (int k = 0; k < 2 && !rc; k++) {                                 // T383: the MultiCore folder's, then the flash's
        char dir[SETLOC_PATH_MAX], path[SETLOC_PATH_MAX + 16];
        if (!setloc_app_dir(k, dir, sizeof(dir))) {
            continue;
        }
        snprintf(path, sizeof(path), "%s/" TXU_MEMBER_REGISTRY, dir);
        CoreFile *f = fs ? fs->open(path, false) : 0;
        if (!f) {
            continue;
        }
        any = true;
        printf("[registry] %s\n", path);
        CoreFileSource src(f);
        rc = g_rig->open(&src, rc_board_env(), why, whylen);
        fs->close(f);
        if (!rc && g_rig->failed() != RLF_MISMATCH) {
            break;
        }
    }
    return rc || any ? rc : g_rig->open(0, rc_board_env(), why, whylen);
}

// T352 D1: netdrives.u2a is missing or does not match when the first network drive connects: the same self-repair as F5's, from a .txu of the media
bool netdrives_repair(void)
{
    BoardFix fix;
    return regfix_run_netdrives(fix);
}

}  // namespace

void netdrives_repair_install(void)
{
    netshare::netlib_set_repair(netdrives_repair);
}

const void *reghost_table(void)
{
    return &g_host;
}

static unsigned heap_kb(void) { return (unsigned)(xPortGetFreeHeapSize() / 1024); }
static unsigned heap_min_kb(void) { return (unsigned)(xPortGetMinimumEverFreeHeapSize() / 1024); }

RegClient *reg_open(char *why, int whylen)
{
    unsigned before = heap_kb();
    if (!g_rig) {
        LibLoader::Use keep(0);  // the loader made here does not take the zip loader's place
        g_rig = new RegLoad(hostapps_libhost());
    }
    if (g_rig->loaded()) {                              // T407 E12
        return g_rig->open(0, rc_board_env(), why, whylen);
    }
    RegClient *rc = open_file(why, whylen);
    if (!rc && (g_rig->failed() == RLF_MISSING || g_rig->failed() == RLF_MISMATCH)) {
        BoardFix fix;
        if (regfix_run(fix)) {
            rc = open_file(why, whylen);
        } else if (fdrive_holder() && fix.fs().busy_why()) {    // fix check B2-a: the member could not be written because the boot check holds the drive: say so, not "missing"
            snprintf(why, (size_t)whylen, "Not saved: %s", fix.fs().busy_why());
        }
    }
    printf("[registry] heap free %u KB before load, %u KB after open%s (min ever %u KB)\n", before, heap_kb(), rc ? "" : " (no client)", heap_min_kb());
    return rc;
}

void reg_close(void)
{
    if (g_rig) {
        g_rig->close();
    }
    printf("[registry] heap free %u KB after close (min ever %u KB)\n", heap_kb(), heap_min_kb());
}
