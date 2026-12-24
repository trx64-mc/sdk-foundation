// T297: is a large core in the flash drive already? Pure code (no board, no SD card): the identity text of a copy (the decision and the record are corerec.h),
// benched natively (tests/hostapp/test_legacystamp.cc, test_legacyhave.cc).
#ifndef HOST_LEGACYHAVE_H
#define HOST_LEGACYHAVE_H

#include <stdint.h>
#include "cfw.h"
#include "corerec.h"      // the record, its identity text and the decision (T358)

// The identity text a staged core gets (what the stamp's first line(s) say): "cor4|<core id>|<bitstream length>|<its SHA-256>|<application SHA-256>\n" for a large .cor (vendor firmware's
// patched copy; "cor4o" for our own), "cfw4|<file size>|<mtime>|<bitstream offset>|<length>\n" for a .cfw. patch_sha (a .txp's application SHA-256, 64 hex digits)
// adds the line "patch|<sha>\n": the application in the flash is the patch's. bit_only (T297 D16, an own core whose application is started from the SD card):
// "cor4b|<core id>|<bitstream length>|<its SHA-256>\n" - only the bitstream is in the flash, so a new application with the same bitstream is the same flash content.
// Returns the length or -1.
int legacy_stamp_text(const CfwInfo &ci, uint32_t file_mtime, char *out, int max, const char *patch_sha = 0, bool bit_only = false);

#endif
