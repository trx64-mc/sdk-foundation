// netdrives.u2a (T352 D1): the entry the base runs once when it loads the file, and the table it hands over (netlib.h NdApp). The host's table NdHost arrives as the
// address in ctx->file; the library refuses a host of another stamp or with a smaller table before it calls anything of it.
#include "netlib.h"
#include "nfs3.h"
#include "smb2_backend.h"
#include "libapi.h"
#include <stdlib.h>

const NdHost *g_nd_host;

extern "C" {
uint32_t nd_now_ms(void) { return g_nd_host->now_ms(); }
bool nd_net_up(void) { return g_nd_host->net_up(); }
void nd_log(const char *line) { g_nd_host->log(line); }
}

namespace {

netshare::Backend *t_make(const netshare::Config *cfg)
{
    if (cfg->type == netshare::TYPE_NFS) {
        return netshare::nfs3_new(*cfg);
    }
    if (cfg->type == netshare::TYPE_SMB) {
        return netshare::smb2_new(*cfg);
    }
    return 0;
}

void t_drop(netshare::Backend *b)
{
    delete b;
}

const NdApp g_app = { sizeof(NdApp), NDAPP_MAJOR, NDAPP_ABI, sizeof(netshare::Config), t_make, t_drop };

void reply(AppCtx *ctx, const char *text)
{
    int n = 0;
    while (text[n] && n < ctx->reply_len - 1) {
        ctx->reply[n] = text[n];
        n++;
    }
    ctx->reply[n] = 0;
}

}  // namespace

extern "C" int app_main(const LibApi *api, AppCtx *ctx)
{
    (void)api;
    uint32_t a = 0;
    int digits = 0;
    for (const char *p = ctx->file; p && *p && digits < 8; p++, digits++) {
        char c = *p;
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;   // the board's snprintf prints %x in capitals
        if (v < 0) {
            break;
        }
        a = (a << 4) | (uint32_t)v;
    }
    const NdHost *h = digits == 8 ? (const NdHost *)(uintptr_t)a : 0;
    if (!h || h->size < 2 * sizeof(uint32_t)) {
        reply(ctx, "the host's table is missing");
        return 1;
    }
    if (h->abi != NDAPP_ABI || h->size < sizeof(NdHost)) {
        reply(ctx, "the host was built with other boundary headers than this library (its stamp differs)");
        return 1;
    }
    g_nd_host = h;
    h->attach(&g_app);
    return 0;
}
