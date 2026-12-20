// T239.4.2: the board side of regclient.h - the RcEnv over the FileManager (hostfs.h), the host's boot menu (host_core.h) and the stored settings (regsetup.h).
// The list of sources the user added is a text file beside boot.state, /Flash/trx/registries.txt, one address a line. Nothing here decides anything: the rules are
// apps/registry/src/regclient.cc's (the app registry.u2a, D9), run by tests/hostapp/test_regclient.cc.
#include "regclient.h"
#include "regsetup.h"
#include "hostfs.h"
#include "host_core.h"
#include "coretouch.h"
#include "startcheck.h"
#include "cfw.h"
#include "cor.h"
#include "txu.h"
#include "itu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define REG_SOURCES_DIR  "/Flash/trx"
#define REG_SOURCES_FILE "registries.txt"

namespace {

class BoardEnv : public RcEnv {
public:
    FoFs &fs() { return *hostfs_fo(); }
    int fpga_type() { return (int)((getFpgaCapabilities() & CFW_CAPS_FPGA_TYPE) >> CFW_CAPS_TYPE_SHIFT); }
    int media(char out[][RC_MEDIUM_MAX], int max)
    {
        static HostDirEntry e[RC_MEDIA + 4];
        int n = hostfs_list("/", e, RC_MEDIA + 4, false);
        int k = 0;
        for (int i = 0; i < n && k < max; i++) {
            if (e[i].dir && strcasecmp(e[i].name, "Flash") && strlen(e[i].name) < RC_MEDIUM_MAX) {
                snprintf(out[k++], RC_MEDIUM_MAX, "%s", e[i].name);
            }
        }
        return k;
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
        int ar = hc_entry_add(name, path, hash, size, mtime, hdr);
        if (ar != HCR_OK) {
            snprintf(why, whylen, ar == HCR_REFUSED ? "the menu cannot take the name" : "boot.cfg could not be written");
            return 1;
        }
        return 0;
    }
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
    int sources_load(char *buf, int cap) { return hostfs_load(REG_SOURCES_DIR "/" REG_SOURCES_FILE, buf, cap); }
    bool sources_save(const char *text, int n) { return hostfs_save(REG_SOURCES_DIR, REG_SOURCES_FILE, text, n); }
    void touched(const char *path) { core_touched(path); }
    void log(const char *line) { printf("[host] %s\n", line); }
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
    return env;
}
