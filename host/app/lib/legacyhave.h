// T297: is a large core in the flash drive already? Pure code (no board, no SD card): the stamp text and the decision over what the flash drive holds,
// benched natively (tests/hostapp/test_legacystamp.cc, test_legacyhave.cc). legacy.cc supplies the flash through LhIo.
#ifndef HOST_LEGACYHAVE_H
#define HOST_LEGACYHAVE_H

#include <stdint.h>
#include "cfw.h"

// The identity text a staged core gets (what the stamp's first line(s) say): "cor4|<core id>|<bitstream length>|<its SHA-256>|<application SHA-256>\n" for a large .cor (vendor firmware's
// patched copy; "cor4o" for our own), "cfw4|<file size>|<mtime>|<bitstream offset>|<length>\n" for a .cfw. patch_sha (a .txp's application SHA-256, 64 hex digits)
// adds the line "patch|<sha>\n": the application in the flash is the patch's. bit_only (T297 D16, an own core whose application is started from the SD card):
// "cor4b|<core id>|<bitstream length>|<its SHA-256>\n" - only the bitstream is in the flash, so a new application with the same bitstream is the same flash content.
// Returns the length or -1.
int legacy_stamp_text(const CfwInfo &ci, uint32_t file_mtime, char *out, int max, const char *patch_sha = 0, bool bit_only = false);

// The stamp file: the identity, then "app len N\n" (the staged application's length). T297 D14: the stamp alone says what the two flash files are; nothing reads them back.
int lh_stamp_build(const char *ident, uint32_t app_len, char *out, int max);
// true when text[0..n) is exactly that file for `ident`.
bool lh_stamp_parse(const char *text, uint32_t n, const char *ident, uint32_t *app_len);

struct LhIo {
    void *ctx;
    bool (*stamp_read)(void *ctx, char *buf, uint32_t max, uint32_t *n);               // the stamp file's bytes; false: no stamp
    bool (*file_info)(void *ctx, int which, uint32_t *size, uint32_t *first);          // which 0 = bitstream file, 1 = application file; false: missing
    int (*contiguous)(void *ctx, uint32_t first, uint32_t size, uint32_t *flash_addr); // 0: one run, *flash_addr set; 1: not one run; -1: read error
};

enum LhResult { LH_HAVE, LH_NO_STAMP, LH_STAMP_OTHER, LH_NO_BIT, LH_NO_APP, LH_BIT_RUN, LH_APP_RUN, LH_IO };
const char *lh_result_str(LhResult r);

struct LhFound {
    uint32_t bit_addr, app_addr;      // flash addresses of the two files (LH_HAVE)
};

// "In flash": the stamp names this identity and the application length stage_len, and the two files have the lengths bit_len and stage_len, each in one run of clusters.
// stage_len 0 (T297 D16, the application is started from the SD card): the stamp says "app len 0" and only the bitstream file is looked at.
// No file data is read (T297 D14). Anything else is a result that says what is missing; the caller copies then.
LhResult lh_decide(const LhIo &io, const char *ident, uint32_t bit_len, uint32_t stage_len, LhFound *out);

#endif
