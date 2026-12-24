// T347 (review): the boot menu's list on the flash drive, Flash:/trx/menu.cfg, written so that a power cut or a full drive never leaves the person without a list.
// Over a FoFs (the board's, gated by the flash lock; the benches' RAM disk). No hardware, no FreeRTOS.
//
// The files: menu.cfg (the list), menu.new (the next list while it is written), menu.bak (the list before an installer's lines or a damaged file replaced it).
// A list is WHOLE when its last line is `end=<n>` and it has n core= lines (bootcfg_list_complete); a file cut short is not.
#ifndef HOST_MENULIST_H
#define HOST_MENULIST_H

#include "fileops.h"

// The list the host takes, into buf (cap + 1 bytes; the text is terminated): menu.cfg when it is whole, else menu.new when that is whole (a cut between the removal of
// menu.cfg and the rename), else, when neither is whole, the one that holds more entries (the host reads what is there and writes nothing over it). Returns the length;
// -1 when a file is there (or the drive does not answer) and cannot be read - nothing is known, the caller waits; -2 when neither file is certainly there (the drive lists
// its root and has no such file).
int menulist_load(FoFs *fs, char *buf, int cap);

// Replaces the list by text (n bytes, a whole list). Order: menu.new written and read back; menu.cfg removed; menu.new renamed to menu.cfg. A cut or an error before the
// removal leaves menu.cfg as it was (false); after it menu.new holds the whole new list and menulist_load takes it. A menu.new that a cut left is settled first: the one that
// is whole stays the list.
bool menulist_save(FoFs *fs, const char *text, int n);

// Copies the list as it is now (menu.cfg, or menu.new when there is no menu.cfg) to menu.bak, replacing the earlier copy. True when there was nothing to keep or the copy is made.
bool menulist_keep(FoFs *fs);

#endif
