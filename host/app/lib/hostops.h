// T389: the operations of the host application, by name: one register (coreapp/src/ops.h) with its description (svc.h). They are called through one door, a UD_OP intent
// (hostdomain.cc do_op); the board's screen, the page, a terminal and POST /v1/ops/<name> all go in there. The handlers run on the UI task.
#ifndef HOST_HOSTOPS_H
#define HOST_HOSTOPS_H

#include "ops.h"
#include "hostkeys.h"
#include "uic.h"

void hostops_init(void);                    // makes the register, the description, the states and the lists; before the service and the web server start
CoreCtx *hostops_ctx(void);                 // what svc.h's calls take: a context that holds the register and nothing else
bool hostops_from_board(bool on);           // whether the calls that follow come from a key of the board; returns what it was (the dispatcher clears it for a call from outside)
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
