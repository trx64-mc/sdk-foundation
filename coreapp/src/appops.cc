// T324 D4: the applications a client sees (appops.h). Its own file, so that the host links it without the core's other lists.
#include "appops.h"
#include "ops_glue.h"
#include <stdio.h>

// T104.3 D6: a menu entry of an application (a file action on its type, a node in a tab) opens it by name: the application, the action it is opened with
// (its manifest's word: "write", "dump") and the file the entry was on, empty for a node. It does not wait for the application: the host (apphost.cc) loads
// it on the menu task, and what it says goes to the status line.
static int op_app_open(CoreCtx *c, const OpArgs &a, OpOut &o)
{
    if (!c->app_open) {
        snprintf(o.msg, o.msglen, "This build has no applications.");
        return OPE_UNSUPPORTED;
    }
    return c->app_open(c, a.s(0), a.s(1), a.s(2), o.msg, o.msglen);
}
static const ArgSpec app_open_args[] = { ARG_STRING("app", 15), ARG_STRING("action", 31), ARG_STRING("file", FS_PATH_MAX - 1) };

// T324 D4, D6: closes the application that is open.
static int op_app_close(CoreCtx *c, const OpArgs &, OpOut &o)
{
    if (!c->app_close) {
        snprintf(o.msg, o.msglen, "This build has no applications.");
        return OPE_UNSUPPORTED;
    }
    return c->app_close(c, o.msg, o.msglen);
}

void ops_register_apps(OpRegistry &r)
{
    r.add_op("app.open", app_open_args, 3, op_app_open);
    r.add_op("app.close", 0, 0, op_app_close);
}

const OpDesc app_op_descs[2] = {
    { "app.open", "Open an application", "Opens an application by its name, with an action and a file if it takes them.", "/app", 2, 0 },
    { "app.close", "Close the application", "Closes the application that is open.", "/closeapp", 0, 0 },
};
