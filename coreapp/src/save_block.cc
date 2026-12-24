// The saves block (T354 step 2): what a game writes to its cartridge or battery RAM goes back to the user's file (writeback.cc, writeback_crt.cc). The kernel names none of it: it lets a medium go at one place (media_writeback)
// and asks the table (libtab.h save_pending, save_flush), and the operations come at the place of the base's list (BS_SAVES). This file is the part of the block a native unit links as it is; the board's part (the service's port,
// its task) is save_hw.cc. No global object with a constructor.
#include "libtab.h"
#include "writeback.h"

void saves_base_ops(OpRegistry &r, int slot)
{
    if (slot == BS_SAVES) {
        wb_register_ops(r);
    }
}

bool saves_pending(void)
{
    return wb_pending();
}

int saves_flush(CoreCtx *c, int why, char *msg, int msglen)
{
    return wb_flush(c, (WbWhy)why, msg, msglen);
}
