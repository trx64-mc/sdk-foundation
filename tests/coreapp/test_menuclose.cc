// T354 step 0: the close of the menu over a started machine is the open's mirror: the muted volume comes back with or without a freeze block, and the closing key is waited out.
#include "check.h"
#include "menuclose.h"

int main()
{
    {   // a freeze block holds the machine: today's order (volume back, release), nothing else
        MenuClosePlan p = menu_close_plan(true, true);
        CHECK(p.volume_back && p.release && !p.hide && !p.wait_keys);
    }
    {   // no block, the menu was opened over a started core: the volume comes back, the layer is given back, the closing key is waited out
        MenuClosePlan p = menu_close_plan(true, false);
        CHECK(p.volume_back && !p.release && p.hide && p.wait_keys);
    }
    {   // the core was not running when the menu opened: nothing was muted, nothing to wait for
        MenuClosePlan p = menu_close_plan(false, false);
        CHECK(!p.volume_back && !p.release && p.hide && !p.wait_keys);
    }
    DONE("test_menuclose");
}
