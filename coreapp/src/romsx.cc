// The kernel's side of the ROM block (romapi.h): the table "roms" and the five functions that several places ask. A core whose record names no ROM has nothing to find, put or choose; a core that names ROMs and was
// built without the block cannot be started right (the build takes the block for a record with [[rom]] or [romset], or a source that includes its header): boot.cc says so at its start.
#include "romapi.h"
#include <stdio.h>
#include <string.h>

const RomsApi *roms_api(void)
{
    const RomsApi *a = (const RomsApi *)libtab_export(ROMS_API_NAME, 1);
    return a && a->size >= sizeof(RomsApi) ? a : 0;
}

RomStatus rx_scan_chosen(CoreCtx *c, RomResult *res, char *msg, int msglen)
{
    const RomsApi *a = roms_api();
    if (a) {
        return a->scan_chosen(c, res, msg, msglen);
    }
    snprintf(msg, msglen, "this application was built without the ROM block");
    return ROM_MISSING;
}

const char *rx_note(const CoreDesc *d, const Setting &s)
{
    const RomsApi *a = roms_api();
    return a ? a->note(d, s) : "";
}

bool rx_warning(const CoreDesc *d, char *out, int n)
{
    const RomsApi *a = roms_api();
    if (a) {
        return a->warning(d, out, n);
    }
    out[0] = 0;
    return false;
}

const char *rx_list(CoreCtx *c, int setting, bool fresh)
{
    const RomsApi *a = roms_api();
    return a ? a->list(c, setting, fresh) : "";
}

const char *rx_version(const CoreDesc *d, const Setting *s)
{
    const RomsApi *a = roms_api();
    return a ? a->version(d, s) : "";
}

bool rx_set_row(const CoreCtx *c, const Setting &s, const char *value, char *right, int rn, char *sub, int sn)
{
    const RomsApi *a = roms_api();
    return a && a->set_row(c, s, value, right, rn, sub, sn);
}

uint32_t rx_generation(void)
{
    const RomsApi *a = roms_api();
    return a ? a->generation() : 0;
}
