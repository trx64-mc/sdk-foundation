// T389 D5: a key or a row of the board calls an operation of the host by its name. Alone in a header, for the host core's files that know nothing of the service.
#ifndef HOST_HOSTKEYS_H
#define HOST_HOSTKEYS_H

#include "ops.h"

// The arguments as text in the order of the operation's description. The board has asked its question already, in the screen's own way, and shows the result itself: `msg` is the
// operation's sentence (null: not wanted). Returns the OpErr.
int hostops_board(const char *op, char *msg = 0, int n = 0, const char *a = 0, const char *b = 0, const char *c = 0, const char *d = 0);
int hostops_board_entry(const char *op, int i, char *msg = 0, int n = 0, const char *b = 0, const char *c = 0, const char *d = 0);     // the first argument is entry i of the boot menu

#endif
