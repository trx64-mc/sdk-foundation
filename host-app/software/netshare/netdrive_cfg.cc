#include "netdrive_cfg.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

using namespace netshare;

namespace {

void put(char *dst, size_t n, const char *s)
{
    snprintf(dst, n, "%s", s);
}

}   // namespace

// F11: the names of the local devices, whether or not that device is there now (a stick may come later, the card may be out): SD, Flash, Temp, USB and USB with the stick's number,
// in any case. Also refused: a separator of either kind, a colon, a wildcard, a bracket, a control character, a leading dot ("." and ".." included).
bool ndcfg_name_ok(const char *s)
{
    if (!*s || *s == '.') {
        return false;
    }
    for (const char *c = s; *c; c++) {
        if (strchr("/\\:*?[]", *c) || (unsigned char)*c < 32 || (unsigned char)*c == 127) {
            return false;
        }
    }
    if (!strcasecmp(s, "SD") || !strcasecmp(s, "Flash") || !strcasecmp(s, "Temp")) {
        return false;
    }
    if (!strncasecmp(s, "USB", 3)) {
        const char *d = s + 3;
        while (*d >= '0' && *d <= '9') {
            d++;
        }
        if (!*d) {
            return false;
        }
    }
    return true;
}

namespace {
bool nameok(const char *s) { return ndcfg_name_ok(s); }

// the passwords are kept as hex: no escape, no newline, no '=' can break the line
void hex_enc(const char *s, char *out)
{
    static const char H[] = "0123456789abcdef";
    for (; *s; s++) {
        *out++ = H[(unsigned char)*s >> 4];
        *out++ = H[*s & 15];
    }
    *out = 0;
}

int nib(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

bool hex_dec(const char *s, char *out, size_t n)
{
    size_t o = 0;
    while (s[0] && s[1]) {
        int a = nib(s[0]), b = nib(s[1]);
        if (a < 0 || b < 0 || o + 1 >= n) {
            return false;
        }
        out[o++] = (char)((a << 4) | b);
        s += 2;
    }
    out[o] = 0;
    return true;
}

}   // namespace

int ndcfg_parse(const char *cfg, const char *pw, NetDriveCfg *out, int max)
{
    int n = 0;
    NetDriveCfg *cur = 0;
    const char *p = cfg ? cfg : "";
    while (*p) {
        const char *e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        char line[256];
        size_t l = len < sizeof(line) - 1 ? len : sizeof(line) - 1;
        memcpy(line, p, l);
        line[l] = 0;
        while (l && (line[l - 1] == '\r' || line[l - 1] == ' ')) {
            line[--l] = 0;
        }
        p = e ? e + 1 : p + len;
        if (!line[0] || line[0] == '#') {
            continue;
        }
        if (line[0] == '[') {
            cur = 0;
            char *close = strchr(line, ']');
            if (!close || n >= max) {
                continue;
            }
            *close = 0;
            if (!nameok(line + 1) || strlen(line + 1) >= sizeof(cur->c.name)) {
                continue;
            }
            bool dup = false;
            for (int i = 0; i < n; i++) {
                dup |= !strcasecmp(out[i].c.name, line + 1);
            }
            if (dup) {
                continue;
            }
            cur = &out[n++];
            memset(cur, 0, sizeof(*cur));
            put(cur->c.name, sizeof(cur->c.name), line + 1);
            cur->c.read_only = true;            // D4: reading only until the person turns writing on
            continue;
        }
        char *eq = strchr(line, '=');
        if (!cur || !eq) {
            continue;
        }
        *eq = 0;
        const char *k = line, *v = eq + 1;
        Config &c = cur->c;
        if (!strcmp(k, "type")) {
            c.type = !strcasecmp(v, "nfs") ? TYPE_NFS : !strcasecmp(v, "smb") ? TYPE_SMB : 0;
        } else if (!strcmp(k, "server")) {
            put(c.server, sizeof(c.server), v);
        } else if (!strcmp(k, "path")) {
            put(c.path, sizeof(c.path), v);
        } else if (!strcmp(k, "user")) {
            put(c.user, sizeof(c.user), v);
        } else if (!strcmp(k, "domain")) {
            put(c.domain, sizeof(c.domain), v);
        } else if (!strcmp(k, "mode")) {
            c.read_only = strcasecmp(v, "rw") != 0;
        } else if (!strcmp(k, "start")) {
            cur->connect_at_start = atoi(v) != 0;
        } else if (!strcmp(k, "uid")) {
            c.uid = (uint32_t)strtoul(v, 0, 10);
        } else if (!strcmp(k, "gid")) {
            c.gid = (uint32_t)strtoul(v, 0, 10);
        } else if (!strcmp(k, "password")) {
            cur->has_password = !strcmp(v, "set");
        }
    }
    // drop the blocks without a kind
    int k = 0;
    for (int i = 0; i < n; i++) {
        if (out[i].c.type) {
            if (k != i) {
                out[k] = out[i];
            }
            k++;
        }
    }
    n = k;
    // the passwords
    p = pw ? pw : "";
    while (*p) {
        const char *e = strchr(p, '\n');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        char line[256];
        size_t l = len < sizeof(line) - 1 ? len : sizeof(line) - 1;
        memcpy(line, p, l);
        line[l] = 0;
        while (l && line[l - 1] == '\r') {
            line[--l] = 0;
        }
        p = e ? e + 1 : p + len;
        char *tab = strchr(line, '\t');
        if (!tab) {
            continue;
        }
        *tab = 0;
        for (int i = 0; i < n; i++) {
            if (!strcasecmp(out[i].c.name, line) && out[i].has_password) {
                if (!hex_dec(tab + 1, out[i].c.password, sizeof(out[i].c.password))) {
                    out[i].c.password[0] = 0;
                }
            }
        }
    }
    return n;
}

bool ndcfg_format_cfg(const NetDriveCfg *d, int n, char *buf, int cap)
{
    int o = snprintf(buf, cap, "# TRX64 network drives (no passwords here)\n");
    for (int i = 0; i < n && o < cap; i++) {
        const Config &c = d[i].c;
        o += snprintf(buf + o, cap - o, "\n[%s]\ntype=%s\nserver=%s\npath=%s\nuser=%s\ndomain=%s\nmode=%s\nstart=%d\nuid=%u\ngid=%u\npassword=%s\n", c.name,
                      c.type == TYPE_NFS ? "nfs" : "smb", c.server, c.path, c.user, c.domain, c.read_only ? "ro" : "rw", d[i].connect_at_start ? 1 : 0, (unsigned)c.uid,
                      (unsigned)c.gid, c.password[0] || d[i].has_password ? "set" : "none");
    }
    return o < cap;
}

bool ndcfg_format_pw(const NetDriveCfg *d, int n, char *buf, int cap)
{
    int o = 0;
    for (int i = 0; i < n; i++) {
        if (!d[i].c.password[0]) {
            continue;
        }
        char hx[2 * sizeof(d[i].c.password) + 1];
        hex_enc(d[i].c.password, hx);
        o += snprintf(buf + o, cap - o, "%s\t%s\n", d[i].c.name, hx);
        if (o >= cap) {
            return false;
        }
    }
    buf[o < cap ? o : cap - 1] = 0;
    return true;
}
