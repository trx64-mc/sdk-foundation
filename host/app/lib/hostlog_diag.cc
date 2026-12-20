// The firmware-only half of the host app's bug report on the SDK's base (T239.6 D11): the board's name and the log's tail. The ring and the wrapped outbyte are the base's
// (coreapp/src/diag.cc), the same log as the host app had in hostlog.cc.
#include "hostreport_live.h"
#include "diag.h"
#include "product.h"

const char *hostreport_board(void)
{
    return getProductString();
}

int hostlog_tail(char *out, int max)
{
    return diag_log_tail(out, max);
}
