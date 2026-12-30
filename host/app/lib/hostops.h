// T389: the operations of the host application, by name: one register (coreapp/src/ops.h) with its description (svc.h). They are called through one door, a UD_OP intent
// (hostdomain.cc do_op); the board's screen, the page, a terminal and POST /v1/ops/<name> all go in there. The handlers run on the UI task.
#ifndef HOST_HOSTOPS_H
#define HOST_HOSTOPS_H

#include "ops.h"
#include "uic.h"

void hostops_init(void);                    // makes the register, the description, the states and the lists; before the service and the web server start
CoreCtx *hostops_ctx(void);                 // what svc.h's calls take: a context that holds the register and nothing else
// A key or a row of the board calls an operation, its arguments as text in the order of its description. The board has asked its question already, in the screen's own way, and shows
// the result itself: `msg` is the operation's sentence (null: not wanted). Returns the OpErr.
int hostops_board(const char *op, char *msg = 0, int n = 0, const char *a = 0, const char *b = 0, const char *c = 0, const char *d = 0);
int hostops_board_entry(const char *op, int i, char *msg = 0, int n = 0, const char *b = 0, const char *c = 0, const char *d = 0);     // the first argument is entry i of the boot menu
void hoststates_add(OpRegistry &r);         // hoststates.cc

// An operation's code and the service's word for it. A question and a job are done as far as the call goes.
static inline int hostops_ur(int ope)
{
    return ope == OPE_OK ? UR_TAKEN : ope == OPE_ARG ? UR_BAD : ope == OPE_NOT_FOUND ? UR_GONE : ope == OPE_BUSY ? UR_BUSY : UR_REFUSED;
}
static inline int hostops_ope(int ur)
{
    return ur == UR_TAKEN || ur == UR_ASKED ? OPE_OK : ur == UR_BAD ? OPE_ARG : ur == UR_GONE ? OPE_NOT_FOUND : ur == UR_BUSY || ur == UR_BLOCKED || ur == UR_HELD ? OPE_BUSY : OPE_FAILED;
}

#endif
