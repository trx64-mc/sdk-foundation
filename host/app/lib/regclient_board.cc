// T239.4.2: the board side of regclient.h - the RcEnv over the FileManager (hostfs.h), the host's boot menu (host_core.h) and the stored settings (regsetup.h).
// The list of sources the user added is a text file beside boot.state, /Flash/trx/registries.txt, one address a line. Nothing here decides anything: the rules are
// apps/registry/src/regclient.cc's (the app registry.u2a, D9), run by tests/hostapp/test_regclient.cc.
#include "regclient.h"
#include "regsetup.h"
#include "hostfs.h"
#include "host_core.h"
#include "coretouch.h"
#include "host_core_cfgov.h"
#include "host_core_txp.h"
#include "host_core_flow_convert.h"
#include "coremaint.h"
#include "coretable.h"
#include "startcheck.h"
#include "cfw.h"
#include "cor.h"
#include "txu.h"
#include "itu.h"
#include "FreeRTOS.h"
#include "task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>


namespace {

uint32_t board_ms(void) { return xTaskGetTickCount() * portTICK_PERIOD_MS; }

#define LINK_SEEN 16
struct Seen {
    char path[FO_PATH_MAX];
    uint64_t size;
    uint32_t mtime;
};
Seen g_seen[LINK_SEEN];
unsigned g_seen_at;

bool board_there(void *, const char *dir)                        // T407: one directory entry, not a listing of the folder
{
    FoStat st;
    return hostfs_fo()->stat(dir, &st) && st.dir;
}

// T407: the core table, with what the card holds of it read in at its first use
bool g_table_in;
CoreTable &table()
{
    CoreTable &t = host_table();
    if (!g_table_in && setloc_mc_medium() != SETM_FLASH && setloc_file_ready(SETF_CORE_TABLE)) {   // E10: without a MultiCore folder the table lives in memory only
        g_table_in = true;
        t.load(*hostfs_fo(), setloc_cpath(SETF_CORE_TABLE));
    }
    return t;
}

class BoardEnv : public RcEnv {
public:
    FoFs &fs() { return *hostfs_fo(); }
    int fpga_type() { return (int)((getFpgaCapabilities() & CFW_CAPS_FPGA_TYPE) >> CFW_CAPS_TYPE_SHIFT); }
    int media(char out[][RC_MEDIUM_MAX], int max)
    {
        static HostDirEntry e[RC_MEDIA + 4];
        int n = hostfs_media(e, RC_MEDIA + 4);
        int k = 0;
        for (int i = 0; i < n && k < max; i++) {
            if (e[i].dir && strcasecmp(e[i].name, "Flash") && strlen(e[i].name) < RC_MEDIUM_MAX) {
                snprintf(out[k++], RC_MEDIUM_MAX, "%s", e[i].name);
            }
        }
        return k;
    }
    int folder_medium(char *out, int cap)
    {
        const SetMedium m = setloc_mc_medium();
        if (m == SETM_FLASH) {
            return 0;
        }
        char home[SETLOC_PATH_MAX];
        if (setloc_medium_ok() && setloc_home(home, (int)sizeof(home))) {
            const char *r = setloc_global().root + 1;                // "SD", "USB1", "SD/Part2"
            if ((int)strlen(r) < cap) {
                snprintf(out, (size_t)cap, "%s", r);
                return 1;
            }
        }
        snprintf(out, (size_t)cap, "%s", m == SETM_SD ? "SD" : "USB");
        return 2;
    }
    int cores_dirs(const char *medium, char out[2][RC_CDIR_MAX])
    {
        char d[2][CM_PATH];
        const int n = cm_cores_dirs_fn(board_there, 0, medium, d);
        for (int i = 0; i < n; i++) {
            snprintf(out[i], RC_CDIR_MAX, "%s", d[i]);
        }
        return n;
    }
    int scan(const char *dir, void (*put)(void *ctx, const RcFile &f), void *ctx)
    {
        const int r = hostfs_visit(dir, put, ctx);
        FoStat st;
        return r == -1 && !hostfs_fo()->stat(dir, &st) ? 0 : r;          // a folder that is not there is empty
    }
    bool cor_row(const char *path, uint32_t size, uint32_t mtime, bool read, RcCor *out) { return table().rc_row(path, size, mtime, read, out); }
    void cor_note(const char *path, const char *source, const char *sha) { table().rc_note(path, source, sha); }
    void cor_seen(const char *dir, const RcFile *f, int n, bool whole) { table().rc_seen(dir, f, n, whole); }
    void cor_known(const char *dir, void (*put)(void *ctx, const RcFile &f), void *ctx) { table().rc_known(dir, put, ctx); }
    void cor_save()
    {
        CoreTable &t = table();
        if (setloc_mc_medium() != SETM_FLASH && t.dirty() && setloc_file_ready(SETF_CORE_TABLE) && !t.save(*hostfs_fo(), setloc_cpath(SETF_CORE_TABLE))) {
            printf("[host] core table: %s could not be written\n", setloc_cpath(SETF_CORE_TABLE));
        }
    }
    int patch_folders(char out[2][RC_CDIR_MAX])
    {
        if (!hc_txp_place()) {
            return 0;
        }
        snprintf(out[0], RC_CDIR_MAX, "%s", HC_TXP_DIR);
        snprintf(out[1], RC_CDIR_MAX, "%s", HC_TXP_DIR_OLD);
        return strcasecmp(out[0], out[1]) ? 2 : 1;
    }
    const char *keep_old()
    {
        static char p[SETLOC_PATH_MAX + 24];
        const SetMedium m = setloc_medium();
        if (m == SETM_FLASH) {
            return SETLOC_FLASH_TRX "/registry.idx";
        }
        snprintf(p, sizeof(p), "%s%s/%s/registry.idx", setloc_root(m), setloc_global().folder, SETLOC_TRX);
        return p;
    }
    const BootCfg &boot() { return hc_cfg(); }
    // The header checks (the manifest, the IDCODEs), then the line. The parts are not hashed again here (T331 P2, #444): both callers
    // hand over a file whose whole SHA-256 matched the registry's entry (fetch(): the stream; load(): file_sha() of a cut .part).
    // A file the File Browser adds has no such proof and keeps the full check (host_core_flow_fileops.cc hc_fo_add_full).
    int boot_add(const char *path, char *why, int whylen)
    {
        FileSource src(path);
        static CorInfo ci;
        cor_result_t r = src.ok() ? cor_probe(src, ci) : COR_ERR_IO;
        char name[BOOT_NAME_MAX + 1];
        char hash[65] = "";
        unsigned size = 0, hdr = 0;
        if (r == COR_ERR_LARGE) {
            static CfwInfo cw;
            cfw_result_t cr = cfw_probe(src, cfw_host_idcode(), cw);
            if (cr != CFW_OK) {
                snprintf(why, whylen, "%s", cfw_result_str(cr));
                return 1;
            }
            snprintf(name, sizeof(name), "%s", cfw_title(cw));
            size = cw.file_size;
        } else {                                                 // T284: a partial core of 0.3.x (COR_ERR_PARTIAL) says why it is refused
            snprintf(why, whylen, "%s", cor_result_str(r));
            return 1;
        }
        uint32_t fsz = 0, mtime = 0;
        if (!hostfs_stat(path, &fsz, &mtime)) {
            snprintf(why, whylen, "cannot read the directory entry");
            return 1;
        }
        if (!bootcfg_path_fits(path)) {                          // T358 review F4 (D16): said, never cut
            snprintf(why, whylen, "the path is longer than the boot menu takes (%d characters)", BOOT_PATH_MAX);
            return 1;
        }
        int ar = hc_entry_add(name, path, hash, size, mtime, hdr);
        if (ar != HCR_OK) {
            snprintf(why, whylen, ar == HCR_REFUSED ? "the menu cannot take the name" : "the boot menu could not be written");
            return 1;
        }
        return 0;
    }
    int fw_make(const char *fw, const char *cor, int (*prog)(void *, uint32_t, uint32_t), void *ctx, char *why, int whylen) { return hc_convert_quiet(fw, cor, prog, ctx, why, whylen); }   // T374
    int boot_remove(int index) { return hc_entry_remove(index) == HCR_OK ? 0 : 1; }
    bool cor_info(const char *path, char *version, int vcap, int *hooks)
    {
        FileSource src(path);
        static CorInfo ci;
        cor_result_t r = src.ok() ? cor_probe(src, ci) : COR_ERR_IO;
        if (r != COR_ERR_LARGE) {
            return false;
        }
        snprintf(version, vcap, "%s", ci.version);
        *hooks = (ci.size[COR_PART_PRE] ? 1 : 0) + (ci.size[COR_PART_POST] ? 1 : 0);
        return true;
    }
    const char *host_version() { return txu_running_version; }
    bool show_test() { return rs_show_test(); }
    bool set_show_test(bool on) { return rs_show_test_set(on); }
    int sources_load(char *buf, int cap) { return hostfs_load_sure(setloc_cpath(SETF_REG_SOURCES), buf, cap); }
    bool sources_save(const char *text, int n) { const SetPath p(SETF_REG_SOURCES); return hostfs_save(p.dir, p.name, text, n); }
    // T358 review F1: registry.u2a has a settings state of its own that nothing sets (every image that includes setloc.h has one), so it would put these two files into the flash whatever the pointer says: the host resolves them.
    // Null while the settings medium is not there: the app keeps both in memory only.
    const char *keep_file() { return setloc_file_ready(SETF_REG_INDEX) ? setloc_cpath(SETF_REG_INDEX) : 0; }
    const char *sessions_file() { return setloc_file_ready(SETF_TLS_SESSIONS) ? setloc_cpath(SETF_TLS_SESSIONS) : 0; }
    void touched(const char *path) { core_touched(path); }
    void log(const char *line) { printf("[host] %s\n", line); }
    uint32_t ms() { return board_ms(); }
    // T328 D19: hostfs_list puts the folders first (hostfs.cc list_infos), so the first max entries hold every folder up to max
    int files(const char *dir, const char *suffix, char out[][RC_FILE_MAX], int max)   // review A5: only files, so the folders of `dir` hide none
    {
        HostDirEntry *e = (HostDirEntry *)malloc(sizeof(HostDirEntry) * (size_t)(max > 0 ? max : 1));
        if (!e) {
            return -1;
        }
        const int n = hostfs_list_files(dir, e, max, suffix);
        int k = 0;
        for (int i = 0; i < n && k < max; i++) {
            if (strlen(e[i].name) < RC_FILE_MAX) {
                snprintf(out[k++], RC_FILE_MAX, "%s", e[i].name);
            }
        }
        free(e);
        return n < 0 ? -1 : k;
    }
    int dirs(const char *path, char out[][RC_ID_MAX], int max)
    {
        HostDirEntry *e = (HostDirEntry *)malloc(sizeof(HostDirEntry) * (size_t)(max > 0 ? max : 1));
        if (!e) {
            return -1;
        }
        const int n = hostfs_list(path, e, max, true);
        int k = 0;
        for (int i = 0; i < n && k < max; i++) {
            if (e[i].dir && strlen(e[i].name) < RC_ID_MAX) {
                snprintf(out[k++], RC_ID_MAX, "%s", e[i].name);
            }
        }
        free(e);
        return n < 0 ? -1 : k;
    }
    // T347 D9: the results of the comparison live in the host's RAM while it runs (the client is made again at every F5): 16 files, the oldest is forgotten first
    bool file_date(const char *path, uint64_t *size, uint32_t *mtime)
    {
        uint32_t sz = 0;
        if (!hostfs_stat(path, &sz, mtime)) {
            return false;
        }
        *size = sz;
        return true;
    }
    bool link_seen(const char *path, uint64_t size, uint32_t mtime)
    {
        for (int i = 0; i < LINK_SEEN; i++) {
            if (g_seen[i].size == size && g_seen[i].mtime == mtime && !strcasecmp(g_seen[i].path, path)) {
                return true;
            }
        }
        return false;
    }
    void link_remember(const char *path, uint64_t size, uint32_t mtime)
    {
        Seen &s = g_seen[g_seen_at++ % LINK_SEEN];
        snprintf(s.path, sizeof(s.path), "%s", path);
        s.size = size;
        s.mtime = mtime;
    }
    // T379: the patches
    bool patches_dir(char *out, int cap, const char *id)
    {
        if (!hc_txp_place()) {
            return false;
        }
        char f[2][SETLOC_PATH_MAX + 40];
        snprintf(f[0], sizeof(f[0]), "%s/%s.txp", HC_TXP_DIR, id);
        snprintf(f[1], sizeof(f[1]), "%s/%s.txp", HC_TXP_DIR_OLD, id);
        FoStat st;
        const bool old = !hostfs_fo()->stat(f[0], &st) && hostfs_fo()->stat(f[1], &st);
        return snprintf(out, cap, "%s", old ? HC_TXP_DIR_OLD : HC_TXP_DIR) < cap;
    }
    bool txp_info(const char *path, char *version, int vcap, char bits[65])
    {
        FileSource src(path);
        static TxpInfo ti;
        if (!src.ok() || txp_probe(src, ti) != TXP_OK) {
            return false;
        }
        snprintf(version, vcap, "%s", ti.version);
        bits[0] = 0;
        for (int i = 0; i < ti.nbits; i++) {
            if (((ti.bits[i].idcode ^ cfw_host_idcode()) & 0x0FFFFFFFu) == 0) {
                memcpy(bits, ti.bits[i].sha, 65);
            }
        }
        return true;
    }
    bool bits_in_menu(const char *bits)
    {
        for (int i = 0; i < hc_cfg().n; i++) {
            const char *s = hc_ebitsha(i);
            char now[65];
            if (!s[0] && hc_efull(i) && !cfw_is_name(hc_cfg().e[i].path)) {   // a .cor whose check at the start has not come to it yet: its manifest names the SHA-256, nothing is hashed
                bool keyed;
                const char *kept = table().bits_of(hc_cfg().e[i].path, &keyed);   // T407 E3: a .cor of a cores folder is read once, through the table
                if (keyed) {
                    s = kept ? kept : s;
                } else if (hc_bitsha_now(hc_cfg().e[i].path, now)) {
                    s = now;
                }
            }
            if (!strcmp(s, bits)) {
                return true;
            }
        }
        return false;
    }
    bool cor_bits(const char *path, char bits[65]) { return hc_bitsha_now(path, bits); }
    void patch_changed(const char *file, bool gone)
    {
        hc_cfgov_forget();
        if (gone) {
            hc_txp_gone(file);
        }
    }
    bool cor_name(const char *path, char *name, int ncap)
    {
        FileSource src(path);
        static CorInfo ci;
        cor_result_t r = src.ok() ? cor_probe(src, ci) : COR_ERR_IO;
        if (r != COR_ERR_LARGE) {
            return false;
        }
        snprintf(name, ncap, "%s", ci.name);
        return true;
    }
};

}  // namespace

RcEnv &rc_board_env(void)
{
    static BoardEnv env;
    hostfs_set_clock(board_ms);                                     // T407: the listing of a cores folder says its time
    return env;
}
