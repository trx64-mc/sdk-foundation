// T239.4.2 D9: regfix.h - registry.u2a from a .txu's member when F5 finds it missing or not matching this host.
#include "regfix.h"
#include "regapp.h"
#include "libfmt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define RF_MEDIA 8                    // media in "/"
#define RF_FILES 64                   // .txu files of one folder that are looked at

bool regfix_fits(CorSource &src, const TxuInfo &ci, const char *host_version, const char **why)
{
    if (!ci.has_member || strcmp(ci.member.name, TXU_MEMBER_REGISTRY)) {
        *why = "it carries no registry app";
        return false;
    }
    if (!host_version || !host_version[0] || strcmp(ci.version, host_version)) {
        *why = "it is the update of another host version";
        return false;
    }
    U2a3Header h;
    if (ci.member.size < sizeof(h) || !src.read(ci.member.off, &h, sizeof(h)) || h.magic != U2A3_MAGIC || h.header_size != U2A3_HEADER_SIZE ||
        strncmp(h.name, REGAPP_NAME, sizeof(h.name))) {
        *why = "its member is not the registry app";
        return false;
    }
    if ((h.version >> 16) != REGAPP_MAJOR) {
        *why = "its registry app is of another major";
        return false;
    }
    if (h.needs_count > U2A3_NEEDS_MAX || h.needs_offset > ci.member.size || ci.member.size - h.needs_offset < (uint32_t)h.needs_count * U2A3_NEED_SIZE) {
        *why = "its registry app is damaged";
        return false;
    }
    for (int i = 0; i < h.needs_count; i++) {
        U2a3Need nd;
        if (!src.read(ci.member.off + h.needs_offset + (uint32_t)i * U2A3_NEED_SIZE, &nd, sizeof(nd))) {
            *why = "the file cannot be read";
            return false;
        }
        if (!strncmp(nd.name, REGHOST_EXPORT, sizeof(nd.name))) {
            if ((nd.min_version >> 16) == REGHOST_MAJOR) {
                return true;
            }
            *why = "its registry app needs another major of this host's reghost";
            return false;
        }
    }
    *why = "its registry app does not need reghost";
    return false;
}

// One .txu: 1 written, 0 not this one.
static int try_txu(RegFixEnv &env, const char *path)
{
    CorSource *s = env.open(path);
    if (!s) {
        return 0;
    }
    char l[240];
    TxuInfo ci;
    txu_result_t r = txu_probe(*s, &ci);
    const char *why = "";
    int done = 0;
    if (r != TXU_OK) {
        snprintf(l, sizeof(l), "registry: %s: %s", path, txu_result_str(r));
    } else if (!regfix_fits(*s, ci, env.host_version(), &why)) {
        snprintf(l, sizeof(l), "registry: %s: %s", path, why);
    } else {
        int w = txu_member_write(env.fs(), *s, ci.member, TXU_MEMBER_DIR, &why);
        if (w == TXU_MEMBER_WRITTEN) {
            snprintf(l, sizeof(l), "registry: " REGAPP_FILE " written from %s, %u bytes, read back", path, (unsigned)ci.member.size);
            done = 1;
        } else if (w == TXU_MEMBER_SAME) {
            snprintf(l, sizeof(l), "registry: %s carries what " REGAPP_FILE " holds already", path);
        } else {
            snprintf(l, sizeof(l), "registry: " REGAPP_FILE " from %s NOT written: %s", path, why);
        }
    }
    delete s;
    env.log(l);
    return done;
}

bool regfix_run(RegFixEnv &env)
{
    HostDirEntry *media = (HostDirEntry *)malloc(RF_MEDIA * sizeof(HostDirEntry));
    HostDirEntry *ents = (HostDirEntry *)malloc(RF_FILES * sizeof(HostDirEntry));
    bool ok = false;
    int nm = media && ents ? env.list("/", media, RF_MEDIA) : -1;
    for (int m = 0; m < nm && !ok; m++) {
        if (!media[m].dir || !strcasecmp(media[m].name, "flash")) {
            continue;
        }
        for (int pass = 0; pass < 2 && !ok; pass++) {
            char dir[80];
            snprintf(dir, sizeof(dir), pass ? "/%s" : "/%s/txu", media[m].name);
            int n = env.txu_files(dir, ents, RF_FILES);
            for (int i = 0; i < n && !ok; i++) {
                if (ents[i].dir || !txu_is_name(ents[i].name)) {
                    continue;
                }
                char path[160];
                snprintf(path, sizeof(path), "%s/%s", dir, ents[i].name);
                ok = try_txu(env, path) == 1;
            }
        }
    }
    if (!ok) {
        env.log(nm < 0 ? "registry: the media cannot be listed" : "registry: no .txu in <medium>/txu or a medium's root carries this host's registry app");
    }
    free(media);
    free(ents);
    return ok;
}
