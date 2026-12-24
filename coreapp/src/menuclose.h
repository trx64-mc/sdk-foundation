// What closing the menu over a started machine does, by what opening it did (T354 step 0): the volume that the open muted always comes back, whether or not a block held the machine; a block that held it
// gives the machine back itself (it waits for the closing key and runs it last); with none, the closing key is waited out here before the application goes on. Kernel.
#ifndef COREAPP_MENUCLOSE_H
#define COREAPP_MENUCLOSE_H

struct MenuClosePlan {
    bool volume_back;      // volume_freeze(false): the stored Volume into the register
    bool release;          // the holding block's release (layer to the core, closing key waited out, the machine runs)
    bool hide;             // no block held the machine: the service gives the layer back
    bool wait_keys;        // no block held the machine: the closing key must be up before the application goes on
};

// opened_over_core: the menu was opened with the machine started (run.cc open_menu); held: a block holds the machine (libtab_frozen)
inline MenuClosePlan menu_close_plan(bool opened_over_core, bool held)
{
    MenuClosePlan p;
    p.volume_back = opened_over_core || held;
    p.release = held;
    p.hide = !held;
    p.wait_keys = opened_over_core && !held;
    return p;
}

#endif
