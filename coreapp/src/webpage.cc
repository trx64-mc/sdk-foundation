#include "webpage.h"
#include <stdio.h>
#include <string.h>

struct WebPkgFile {
    const char *name, *type;
    const unsigned char *data;
    int packed, plain;
};
#include "webpage_pkg.inc"

int webpage_size() { return webpkg_files[0].packed; }

int webpage_head(char *out, int cap)
{
    // no-store: the host answers at the same address with a page of its own
    const int n = snprintf(out, cap,
                           "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Encoding: gzip\r\nContent-Length: %d\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
                           "Referrer-Policy: no-referrer\r\nContent-Security-Policy: %s\r\nConnection: close\r\n\r\n",
                           webpkg_files[0].type, webpage_size(), WEBUI_PKG_CSP);
    return n < 0 || n >= cap ? -1 : n;
}

int webpage_read(int *at, char *out, int cap)
{
    int n = webpage_size() - *at;
    n = n < cap ? n : cap;
    memcpy(out, webpkg_files[0].data + *at, n);
    *at += n;
    return n;
}

static volatile uint32_t g_epoch[2];                    // the page, the terminal

void webpage_claim(WebPageClaim *p, bool terminal)
{
    p->terminal = terminal;
    p->epoch = g_epoch[terminal] = g_epoch[terminal] + 1;
    p->told = false;
}

int webpage_next(WebPageClaim *p, char *out, int cap)
{
    static const char m[] = "{\"t\":\"taken\"}";
    if (p->told || p->epoch == g_epoch[p->terminal] || cap < (int)sizeof(m)) {
        return 0;
    }
    memcpy(out, m, sizeof(m) - 1);
    p->told = true;
    return (int)sizeof(m) - 1;
}
