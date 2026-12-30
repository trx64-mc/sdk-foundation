// T324 D4: what a client says to the applications, declared once for a core and the host: the operations `app.open` and `app.close`, their descriptions and the list `apps`.
#ifndef COREAPP_APPOPS_H
#define COREAPP_APPOPS_H

#include "ops.h"
#include "svc.h"

void ops_register_apps(OpRegistry &r);       // app.open and app.close, under the contributor that is set

extern const OpDesc app_op_descs[2];         // for svc_describe

// The list `apps` of the service (svc.h SvcList).
int svc_list_apps(CoreCtx *c, const char *query, int from, char *out, int cap, int *status);

// The running core has the cartridge port: the list leaves out an application that needs it where this is false (AppIndex::set_cart_port has the same value).
extern bool core_lists_cart_port;

#endif
