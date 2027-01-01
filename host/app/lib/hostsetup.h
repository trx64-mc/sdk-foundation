// T294 D6, D7: the host's setup state in host.cfg and the items the setup wizard reads and sets there. The board side is hostsetup_board.cc (a ConfigStore
// [Setup], as hostvideo_board.cc keeps [Video]); the render bench and the menu simulator bring their own (tests/hostapp/host_rig.h).
#ifndef HOST_HOSTSETUP_H
#define HOST_HOSTSETUP_H

#include <stdint.h>

// D6, D9, D20: true while host.cfg says [Setup] Wizard = new - written by the boot that made the file (a new installation, any kind of boot) - or, T299 S2,
// update; kept until hs_wizard_mark lands. A host.cfg without [Setup] reads none until the boot's version check (T299 D15.1, hostsetup_board.cc) has made it update. The updater writes update (T299 D15: hs_wizard_mark_update after a .txu, and
// update_trx.cc after an update package).
bool hs_wizard_due(void);
// T299 P1: the occasion that is due (tour.h TO_NEW, TO_UPDATE), 0 none; read it before hs_wizard_mark.
int hs_wizard_occasion(void);
// Writes the mark ([Setup] Wizard = none): the wizard does not come by itself again. False when the write did not land (host.cfg full, or the write
// failed): the caller then takes no first start, else the wizard would replace the auto core at every power-on (review S1).
bool hs_wizard_mark(void);
// T299 D15: writes [Setup] Wizard = update: the next start plays the update flow once. The host's .txu install calls it after the write was verified. False when
// the write did not land.
bool hs_wizard_mark_update(void);

// T358 D19: host.cfg [Setup] Settings question - whether the host still has to ask once if the settings move from the flash to the MultiCore folder. An update opens it (hostsetup_board.cc,
// where the update flow gets due), a new installation is never asked, an answer or a move of the settings in F8 closes it for good. False when host.cfg could not be read.
bool hs_move_ask_due(void);
// The question is answered. False when the write did not land: the caller tries again, else the next start asks again.
bool hs_move_ask_done(void);

// D7: the label of the item `item` of the host's store `section` (host.cfg [section]), as the file shows it; false when the host has no such choice item.
bool hs_item_get(const char *section, const char *item, char *out, int cap);
// Sets it to the value labelled `label` and writes host.cfg; false when the host has no such item or the item no such value.
bool hs_item_set(const char *section, const char *item, const char *label);

// T297 D16: host.cfg [Start] Core program - where an own large core's application is started from. False: "SD card" (the default; 0.3.1's way: the first start of a core
// writes only its bitstream to the flash, the start hands over from here). True: "Flash" (the application goes into the flash too and the start goes through the one-shot
// record and the power cycle). A stock firmware takes the flash way whatever this says (T290).
bool hs_app_flash(void);
// Sets it and writes host.cfg; false when the write did not land.
bool hs_app_flash_set(bool flash);
// T297 D17: host.cfg [Start] Check the core copy - Off (the default) or On: every start of a large core reads the core from its medium against its SHA-256 and compares the copy in the flash.
bool hs_core_check(void);
bool hs_core_check_set(bool on);

// T287 D1, D2: host.cfg [Input] Joystick in menus - Off (the default, also a host.cfg without [Input]) or On. On lets a joystick or paddle in a control port move the host menu
// and, through the hand-over page and the start file, the menus of the cores. Off keeps every menu keyboard-only (the native matrix, P7 and USB).
bool hs_joystick_menu(void);
// Sets it and writes host.cfg; false when the write did not land (the value stays as it was).
bool hs_joystick_menu_set(bool on);

// T385 D1, D2, D6: host.cfg [LED] "LED 1" .. "LED 3" (n = 0..2), the value as ledshare.h numbers them (0 = Auto, the default, also a host.cfg without [LED]).
// The host's own case LEDs follow at once (the registers are written at the host's start and at every saved change); a core reads them at its start.
int hs_led(int n);
// Sets it, writes host.cfg and then the register; false when the write did not land (value and register stay as they were).
bool hs_led_set(int n, int value);

// T403 D4: host.cfg [File Browser] Home directory - the folder the host's File Browser opens in; "" (the default, also a host.cfg without the section) = the list of media.
// No core reads this section.
#define HS_HOME_MAX 159                       // the longest path that is stored; a longer one is refused, never cut
const char *hs_home(void);
// Sets it ("" clears) and writes host.cfg; false when the path is longer than HS_HOME_MAX or the write did not land (the value stays as it was).
bool hs_home_set(const char *path);

// T414 D7: host.cfg [ROMs] Folder - the folder the ROM import reads and that is searched before a core starts without a ROM it needs; "" (the default) = none. No core reads this section.
const char *hs_romdir(void);
// Sets it ("" clears) and writes host.cfg; false when the path is longer than HS_HOME_MAX or the write did not land (the value stays as it was).
bool hs_romdir_set(const char *path);

// T327 D6, S7: host.cfg [Flash] Application slot - the clusters of the application slot /Flash/legacy/fullcore.app, 256 .. 1024 in steps of 64 (default 512, also a
// host.cfg without [Flash]). hostui.cc hands it to fh_board_set_app_clusters before the direct start (which writes the slot) and before the guard's boot check.
uint32_t hs_app_slot(void);
// Sets it and writes host.cfg; false when the write did not land (the value stays as it was).
bool hs_app_slot_set(uint32_t clusters);

#endif
