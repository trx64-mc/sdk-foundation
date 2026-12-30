#include "power.h"
#include "engines.h"
#include "wbwhy.h"
#include "board.h"
#include "ops_glue.h"
#include <stdio.h>

static PowerRpc g_rpc;

void power_attach(PowerRpc rpc)
{
    g_rpc = rpc;
}

static int power_cmd(CoreCtx *c, uint8_t cmd, const char *what, OpOut &o)
{
    if (!g_rpc) {
        snprintf(o.msg, o.msglen, "This board has no ESP32 control module to ask");
        return OPE_UNSUPPORTED;
    }
    uint8_t id[48];                                                // the command itself is sent blind (timeout 0): the module answers CMD_IDENTIFY first, as the host's wifi_detect asks
    const int n = g_rpc(POWER_ESP_IDENTIFY, 0, 0, id, sizeof(id), POWER_IDENTIFY_MS);
    if (n == -3) {
        snprintf(o.msg, o.msglen, "%s not sent: the link to the ESP32 control module is busy, try again", what);
        return OPE_FAILED;
    }
    if (n < POWER_IDENTIFY_MIN) {
        snprintf(o.msg, o.msglen, "%s not sent: the ESP32 control module did not answer", what);
        return OPE_FAILED;
    }
    if (media_writeback(c, WB_WHY_POWER, o.msg, o.msglen)) {
        return OPE_FAILED;                                         // the medium stays, the board stays on; msg says why
    }
    if (g_rpc(cmd, 0, 0, 0, 0, 0) < 0) {
        snprintf(o.msg, o.msglen, "The ESP32 control module is not there (no link)");
        return OPE_FAILED;
    }
    printf("[core] %s sent to the control module\n", what);
    snprintf(o.msg, o.msglen, "%s sent to the control module", what);
    return OPE_OK;
}

static int op_power_cycle(CoreCtx *c, const OpArgs &, OpOut &o) { return power_cmd(c, POWER_ESP_REBOOT, "Power cycle", o); }
static int op_power_off(CoreCtx *c, const OpArgs &, OpOut &o) { return power_cmd(c, POWER_ESP_OFF, "Power off", o); }

// T389 C9: the fixed row "Return to host menu" (menutree.cc EK_RETURN_HOST) by name: the media first, one that cannot be written back keeps the core (T180 D4). The board leaves
// a moment later, from the menu's task (uiapp.cc), so the caller gets this answer; a success does not come back.
static int op_to_host(CoreCtx *c, const OpArgs &, OpOut &o)
{
    if (!c->to_host || (c->board && !c->board->can_return_host)) {
        snprintf(o.msg, o.msglen, "This core has no way back to the host: power cycle the board");
        return OPE_UNSUPPORTED;
    }
    OpResult r;
    if (ops_of(c)->find_op("media.flush_for_core") && ops_call_direct(c, "media.flush_for_core", 0, 0, &r) != OPE_OK) {
        snprintf(o.msg, o.msglen, "%s", r.msg);
        return OPE_FAILED;
    }
    c->want_host = true;
    snprintf(o.msg, o.msglen, "Back to the host menu");
    return OPE_OK;
}

void power_register(OpRegistry &r)
{
    r.add_op("machine.to_host", 0, 0, op_to_host);
    r.add_op(POWER_OP_CYCLE, 0, 0, op_power_cycle);
    r.add_op(POWER_OP_OFF, 0, 0, op_power_off);
}
