// T354 point 2: a core without the hotkeys block still writes the host's hotkey mask registers at its start - the zero set, as hk_apply wrote it for a map
// with no key - so a mask a previous core left in the registers is cleared. The unit links keysin.cc and no hotkeys_block.cc.
#include "check.h"
#include "fakes.h"
#include "hkapi.h"

int main()
{
    CoreCtx c;
    memset(&c, 0, sizeof(c));
    FakeIo io;
    memset(io.hk_regs_now, 0xA5, sizeof(io.hk_regs_now));       // what an earlier core left in the registers
    c.io = &io;
    CHECK(!hotkeys_api());                                      // no block in this build
    int before = io.hk_writes;
    hkx_apply(&c);
    CHECK_EQ(io.hk_writes, before + 1);
    for (int i = 0; i < 11; i++) {
        CHECK_EQ((int)io.hk_regs_now[i], 0);
    }
    c.io = 0;
    hkx_apply(&c);                                              // no io: nothing to write, nothing to fault
    DONE("hkabsent");
}
