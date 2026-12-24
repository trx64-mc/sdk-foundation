// The record of the sector-server media kind (T354 step 2, the media block): what the core's description says about its hard disks (desc.toml [sector_media], record section 16).
// The kernel reads it (descrec.cc, desc_check.cc, the menu); the engine that serves it, its state and its operations are the media block's (sectors.h).
#ifndef COREAPP_SECREC_H
#define COREAPP_SECREC_H

#include <stdint.h>

#define SEC_UNITS_MAX 3
#define SEC_BYTES 512

struct SectorMediaSpec {
    const char *prefix;                   // "HD"
    uint8_t nunits;                       // 1..SEC_UNITS_MAX
    uint16_t mount_reg, mount_step;       // unit u: mount_reg + u * mount_step (b0 present); the size register is 4 bytes above it
    uint16_t feat_reg;                    // FEATURES
    uint8_t feat_sectors;                 // its bit: the size register is in sectors
    uint16_t mbox_status;                 // b0 pending, b1 write, b2 unit (b3:2 when the core has more than 2 units: T295, three Amiga hard disks; with up to 2 units the unit is b2 only and b3 is not read; it is echoed back to the core through done_tag_mask like the other bits that mask keeps)
    uint16_t mbox_lba;                    // 4 bytes, little endian
    uint16_t mbox_done;                   // any write answers the request
    uint32_t stage_off;                   // the staging sector: DDR2 window offset
    uint16_t idle_sync_ms;                // 1000: a written file is synced after this long without a write
    uint8_t done_tag_mask;                // the bits of the status that identify the request (a counter the core bumps with every request): the DONE write carries them back,
                                          // so that the answer to a request that was given up meanwhile does not answer the one that replaced it. 0: DONE is any write
};

#endif
