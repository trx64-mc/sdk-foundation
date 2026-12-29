// The kernel's side of the block web (T377, issue #515): the server on port 80 with the core's web page, REST and the WebSockets (restsrv.cc, webpage.cc). A core whose record has `no_network` is built
// without the block: the table is not there and the core opens no port.
#ifndef COREAPP_WEBAPI_H
#define COREAPP_WEBAPI_H

#include <stdint.h>
#include "ctx.h"

#define WEB_API_NAME "web"

struct WebApi {
    uint32_t size;                                                       // sizeof(WebApi), the table's first word (libslot.h)
    void (*start)(CoreCtx *c, bool (*net_up)(char *buf, int len));       // restsrv.h restsrv_start
};

// The table, or null when the application has not the block.
const WebApi *web_api();

#endif
