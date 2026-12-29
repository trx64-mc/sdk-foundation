// T239.4.2 D9: regfix.h - registry.u2a from a .txu's member when F5 finds it missing or not matching this host.
#include "regfix.h"
#include "regapp.h"
#include "netlib.h"
#include "libfmt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define RF_MEDIA 8                    // media in "/"
#define RF_FILES 64                   // .txu files of one folder that are looked at

namespace {

// What one file of /Flash/trx that the host runs from a .txu's member needs to be told apart: the registry app (T239.4.2 D9) and the network drive library (T352 D1).
struct Kind {
    const char *member;       // the member's name in the .txu
    const char *app;          // the app's own name (U2a3Header)
    uint32_t major;           // the major of the app's own version
    const char *tag;          // the log lines begin with it
    const char *export_name;  // the export of the host the app needs, null: the base only
    uint32_t export_major;
    const char *noun;         // for the sentences
};
const Kind K_REG = { TXU_MEMBER_REGISTRY, REGAPP_NAME, REGAPP_MAJOR, "registry", REGHOST_EXPORT, REGHOST_MAJOR, "registry app" };
const Kind K_NDL = { TXU_MEMBER_NETDRIVES, NDAPP_NAME, NDAPP_MAJOR, "netdrives", 0, 0, "network drive library" };

const TxuMember *pick(const TxuInfo &ci, const Kind &k)
{
    if (ci.has_member && !strcmp(ci.member.name, k.member)) {
        return &ci.member;
    }
    if (ci.has_member2 && !strcmp(ci.member2.name, k.member)) {
        return &ci.member2;
    }
    return 0;
}

bool fits(const Kind &k, CorSource &src, const TxuInfo &ci, const char *host_version, const char **why)
{
    static char w[80];
    const TxuMember *m = pick(ci, k);
    if (!m) {
        snprintf(w, sizeof(w), "it carries no %s", k.noun);
        *why = w;
        return false;
    }
    if (!host_version || !host_version[0] || strcmp(ci.version, host_version)) {
        *why = "it is the update of another host version";
        return false;
    }
    U2a3Header h;
    if (m->size < sizeof(h) || !src.read(m->off, &h, sizeof(h)) || h.magic != U2A3_MAGIC || h.header_size != U2A3_HEADER_SIZE || strncmp(h.name, k.app, sizeof(h.name))) {
        snprintf(w, sizeof(w), "its member is not the %s", k.noun);
        *why = w;
        return false;
    }
    if ((h.version >> 16) != k.major) {
        snprintf(w, sizeof(w), "its %s is of another major", k.noun);
        *why = w;
        return false;
    }
    if (h.needs_count > U2A3_NEEDS_MAX || h.needs_offset > m->size || m->size - h.needs_offset < (uint32_t)h.needs_count * U2A3_NEED_SIZE) {
        snprintf(w, sizeof(w), "its %s is damaged", k.noun);
        *why = w;
        return false;
    }
    if (!k.export_name) {
        return true;
    }
    for (int i = 0; i < h.needs_count; i++) {
        U2a3Need nd;
        if (!src.read(m->off + h.needs_offset + (uint32_t)i * U2A3_NEED_SIZE, &nd, sizeof(nd))) {
            *why = "the file cannot be read";
            return false;
        }
        if (!strncmp(nd.name, k.export_name, sizeof(nd.name))) {
            if ((nd.min_version >> 16) == k.export_major) {
                return true;
            }
            snprintf(w, sizeof(w), "its %s needs another major of this host's %s", k.noun, k.export_name);
            *why = w;
            return false;
        }
    }
    snprintf(w, sizeof(w), "its %s does not need %s", k.noun, k.export_name);
    *why = w;
    return false;
}

// One .txu: 1 written, 0 not this one.
int try_txu(const Kind &k, RegFixEnv &env, const char *path)
{
    CorSource *s = env.open(path);
    if (!s) {
        return 0;
    }
    char l[SETLOC_PATH_MAX + 300];
    TxuInfo ci;
    txu_result_t r = txu_probe(*s, &ci);
    const char *why = "";
    int done = 0;
    if (r != TXU_OK) {
        snprintf(l, sizeof(l), "%s: %s: %s", k.tag, path, txu_result_str(r));
    } else if (!fits(k, *s, ci, env.host_version(), &why)) {
        snprintf(l, sizeof(l), "%s: %s: %s", k.tag, path, why);
    } else {
        const TxuMember *m = pick(ci, k);
        char dir[SETLOC_PATH_MAX], file[SETLOC_PATH_MAX + 32];
        int w = TXU_MEMBER_FAILED;
        for (int p = 0; p < 2 && w == TXU_MEMBER_FAILED; p++) {         // T383: the MultiCore folder; the flash when there is none or it refuses
            if (setloc_app_dir(p, dir, sizeof(dir))) {
                w = txu_member_write(env.fs(), *s, *m, dir, &why);
            }
        }
        snprintf(file, sizeof(file), "%s/%s", dir, k.member);
        if (w == TXU_MEMBER_WRITTEN) {
            snprintf(l, sizeof(l), "%s: %s written from %s, %u bytes, read back", k.tag, file, path, (unsigned)m->size);
            done = 1;
        } else if (w == TXU_MEMBER_SAME) {
            snprintf(l, sizeof(l), "%s: %s carries what %s holds already", k.tag, path, file);
        } else {
            snprintf(l, sizeof(l), "%s: %s from %s NOT written: %s", k.tag, file, path, why);
        }
    }
    delete s;
    env.log(l);
    return done;
}

bool run(const Kind &k, RegFixEnv &env)
{
    HostDirEntry *media = (HostDirEntry *)malloc(RF_MEDIA * sizeof(HostDirEntry));
    HostDirEntry *ents = (HostDirEntry *)malloc(RF_FILES * sizeof(HostDirEntry));
    bool ok = false;
    int nm = media && ents ? env.list("/", media, RF_MEDIA) : -1;
    bool homed = false;
    for (int m = 0; m < nm && !ok; m++) {
        if (!media[m].dir || !strcasecmp(media[m].name, "flash")) {
            continue;
        }
        for (int pass = 0; pass < 3 && !ok; pass++) {
            char dir[SETLOC_PATH_MAX];
            if (pass == 0) {                                            // T383: the MultiCore folder's txu, once
                char home[SETLOC_PATH_MAX];
                if (homed || !setloc_home(home, sizeof(home)) || snprintf(dir, sizeof(dir), "%s/txu", home) >= (int)sizeof(dir)) {
                    continue;
                }
                homed = true;
            } else {
                snprintf(dir, sizeof(dir), pass == 2 ? "/%s" : "/%s/txu", media[m].name);
            }
            int n = env.txu_files(dir, ents, RF_FILES);
            for (int i = 0; i < n && !ok; i++) {
                if (ents[i].dir || !txu_is_name(ents[i].name)) {
                    continue;
                }
                char path[SETLOC_PATH_MAX + 80];
                snprintf(path, sizeof(path), "%s/%s", dir, ents[i].name);
                ok = try_txu(k, env, path) == 1;
            }
        }
    }
    if (!ok) {
        char l[160];
        snprintf(l, sizeof(l), nm < 0 ? "%s: the media cannot be listed" : "%s: no .txu in a txu folder or a medium's root carries this host's %s", k.tag, k.noun);
        env.log(l);
    }
    free(media);
    free(ents);
    return ok;
}

}  // namespace

bool regfix_fits(CorSource &src, const TxuInfo &ci, const char *host_version, const char **why) { return fits(K_REG, src, ci, host_version, why); }
bool regfix_fits_netdrives(CorSource &src, const TxuInfo &ci, const char *host_version, const char **why) { return fits(K_NDL, src, ci, host_version, why); }
bool regfix_run(RegFixEnv &env) { return run(K_REG, env); }
bool regfix_run_netdrives(RegFixEnv &env) { return run(K_NDL, env); }
