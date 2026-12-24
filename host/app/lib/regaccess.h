// T239.4.2 D9: the one way the host's screens (F5 Download, F8 tab 4 Registries) reach the registry client. On the board the client is the
// app registry.u2a, loaded from the flash when F5 opens (regaccess_board.cc); the screens call only the public methods of regclient.h.
#ifndef HOST_REGACCESS_H
#define HOST_REGACCESS_H

#include "regclient.h"

RegClient *reg_open(char *why, int whylen);   // null when the client cannot be had (the app is missing or does not match): why says so in one line
void reg_close(void);                         // the screen is left: what reg_open took goes back

// T352 D1: the network drives' library netdrives.u2a is written again from a .txu on the media when a drive finds it missing or not matching (regfix.h)
void netdrives_repair_install(void);

#endif
