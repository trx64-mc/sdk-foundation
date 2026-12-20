// T327 D10: F8 > Format flash drive. The board half is flashfmt_board.cc; the render bench (tests/hostapp/host_rig.h) counts the calls.
#ifndef HOST_FLASHFMT_H
#define HOST_FLASHFMT_H

// The internal flash drive /Flash formatted; nothing on it is kept. why: the failure in words.
bool media_reformat_flash(char *why, int whylen);

#endif
