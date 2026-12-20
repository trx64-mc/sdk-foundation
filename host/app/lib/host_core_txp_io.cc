// The board's side of the patches' platform (host_core_txp.h): the version the ESP32 module reports and the file of the remembered pairs (D2, D16) in the host's own
// folder /Flash/trx (D11, D15). The render bench and the menu simulator link the same file over their stubs of hostfs and the module.
#include "host_core_txp.h"
#include "hostfs.h"
#include "espreboot.h"

static bool txp_esp_version(uint16_t *major, uint16_t *minor) { return esp_module_version(major, minor); }
static int txp_ack_load(char *buf, int cap) { return hostfs_load(HC_TXP_ACK_DIR "/" HC_TXP_ACK_FILE, buf, cap); }
static bool txp_ack_save(const char *text, int n) { return hostfs_save(HC_TXP_ACK_DIR, HC_TXP_ACK_FILE, text, n); }

const HcTxpIo *hc_txp_board_io(void)
{
    static const HcTxpIo io = { txp_esp_version, txp_ack_load, txp_ack_save };
    return &io;
}
