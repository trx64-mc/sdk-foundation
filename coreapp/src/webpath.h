// The three small things a path and a query of the HTTP routes need, the host's page (webapi.cc) and the file transfer of host and core (webfile.cc) alike. Header only.
#ifndef COREAPP_WEBPATH_H
#define COREAPP_WEBPATH_H

#include <stdlib.h>
#include <string.h>

// A path of the page (a drive and folders, "/SD/cores"): no "..", no "//", no control byte, at most 200 bytes, one leading slash. `out` is the same path without a trailing slash ("/" stays).
inline bool webapi_path_ok(const char *path, char *out, int max)
{
    int n = (int)strlen(path);
    if (n < 1 || n > 200 || path[0] != '/' || n >= max) {
        return false;
    }
    for (int i = 0; i < n; i++) {
        if ((unsigned char)path[i] < 0x20 || path[i] == 0x7F || path[i] == '\\') {
            return false;
        }
        if (path[i] == '/' && i + 1 < n && path[i + 1] == '/') {
            return false;
        }
    }
    for (const char *p = path; *p; ) {                          // a segment of dots is no name
        const char *e = strchr(p + 1, '/');
        int len = (int)((e ? e : path + n) - p) - 1;
        if (len == 1 && p[1] == '.') return false;
        if (len == 2 && p[1] == '.' && p[2] == '.') return false;
        if (!e) break;
        p = e;
    }
    memcpy(out, path, n + 1);
    if (n > 1 && out[n - 1] == '/') {
        out[n - 1] = 0;
    }
    return true;
}

// The value of `key` in a query string, percent-decoded ('+' is a space); false when the key is not there.
inline bool webapi_qfield(const char *q, const char *key, char *out, int max)
{
    int kl = (int)strlen(key);
    for (const char *p = q; p && *p;) {
        const char *amp = strchr(p, '&');
        if (!strncmp(p, key, kl) && p[kl] == '=') {
            const char *v = p + kl + 1;
            int len = (int)((amp ? amp : v + strlen(v)) - v), o = 0;
            for (int i = 0; i < len && o < max - 1; i++) {
                if (v[i] == '%' && i + 2 < len) {
                    char h[3] = { v[i + 1], v[i + 2], 0 };
                    long c = strtol(h, 0, 16);
                    if (c == 0) {
                        return false;                       // %00 would cut the value short; no name or path holds a NUL
                    }
                    out[o++] = (char)c;
                    i += 2;
                } else {
                    out[o++] = v[i] == '+' ? ' ' : v[i];
                }
            }
            out[o] = 0;
            return true;
        }
        p = amp ? amp + 1 : 0;
    }
    return false;
}

// A 64-bit number as decimal text: the board's printf has no %llu (it prints the characters), so every size goes through here.
inline void webapi_u64(char *out, unsigned long long v)
{
    char t[24];
    int n = 0;
    do {
        t[n++] = (char)('0' + (int)(v % 10));
        v /= 10;
    } while (v);
    int i = 0;
    while (n) {
        out[i++] = t[--n];
    }
    out[i] = 0;
}

#endif
