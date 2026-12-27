// T53 8.4 P2: the flash regions of the FPGA part the host runs on. One table, header-only (no link dependency: the update flow, the guard, the recovery program and
// the tests all read it). The running gateware reports its part in bits 29:28 of the capability word (host/top.v FPGA_TYPE, host-app itu.h CAPAB_FPGA_TYPE):
// 2 = XC7A50T, 3 = XC7A100T. Any other type is no supported part: fw_regions_for_caps() gives 0, fw_reg() gives an all-zero table and fw_flash_check() (flashfw.cc)
// refuses every write.
//
// The numbers are Gideon's flash tables (host-app/software/io/flash/w25q_flash.cc: BOOTFPGA, APPL, FLASHDRIVE, CONFIG) and, for the two slots below the
// application, the boot ROM's distances (host/bootrom/bootrom.c RECOVERY_BELOW 0x40000, RECORD_BELOW 0x1000). The boot ROM selects by the same type bits.
//
//                     50T         100T
//   bitstream         0x000000    0x000000   host bitstream: bit_slot bytes; a whole stock firmware may take bit_slot_full (T137)
//   recovery program  0x1E0000    0x380000   FWR_RECOVERY_SLOT bytes (the same on both), application - 0x40000
//   guard record      0x21F000    0x3BF000   one sector, application - 0x1000
//   application       0x220000    0x3C0000   app_slot bytes, the 12-byte record included
//   flash drive       0x400000    0x580000
//   settings          0xFE8000    0xFE8000   (flashfw.h FW_CONFIG_ADDR)
#ifndef HOST_FLASHREGION_H
#define HOST_FLASHREGION_H

#include <stdint.h>

#define FWR_TYPE_SHIFT   28
#define FWR_TYPE_MASK    0x3u
#define FWR_TYPE_50T     2u
#define FWR_TYPE_100T    3u
// the largest of each over the parts: for buffers that must hold either
#define FWR_BIT_SLOT_FULL_MAX  0x3C0000u
#define FWR_APP_SLOT_MAX       0x1E0000u
#define FWR_RECOVERY_SLOT      0x3F000u        // the recovery program's slot, the same size on both parts: it ends one sector below the application, where the record is

struct FwRegions {
    uint32_t type;              // 0 = no supported part (every other field 0)
    uint32_t bit_slot;          // the host bitstream's slot (T265 D2); the recovery program starts right behind it
    uint32_t bit_slot_full;     // a whole stock firmware's bitstream (a restore, T137): may run over the recovery slot and the record
    uint32_t recovery_addr;
    uint32_t record_addr;       // the guard's record sector (the fast-start record lies in its second half)
    uint32_t app_addr;
    uint32_t app_slot;          // 12-byte record included
    uint32_t drive_addr;        // the flash drive
};

// (`inline`, not `static inline`: the capability source below is one object for every translation unit.)
// The table, by capability word; 0 for no supported part.
inline const FwRegions *fw_regions_for_caps(uint32_t caps)
{
    static const FwRegions t50 = { FWR_TYPE_50T, 0x1E0000u, 0x220000u, 0x1E0000u, 0x21F000u, 0x220000u, 0x1E0000u, 0x400000u };
    static const FwRegions t100 = { FWR_TYPE_100T, 0x380000u, 0x3C0000u, 0x380000u, 0x3BF000u, 0x3C0000u, 0x1C0000u, 0x580000u };
    switch ((caps >> FWR_TYPE_SHIFT) & FWR_TYPE_MASK) {
    case FWR_TYPE_50T: return &t50;
    case FWR_TYPE_100T: return &t100;
    }
    return 0;
}

// Where the capability word of the running part comes from: one source for the whole host (cfw.h cfw_set_caps_source sets it, the host application first thing
// from getFpgaCapabilities, the recovery program from its own start). Not set: no part (type 0), so nothing is written; a test sets its source itself.
typedef uint32_t (*FwCapsSource)(void);
inline FwCapsSource &fw_caps_source_ref(void)
{
    static FwCapsSource src;
    return src;
}
inline uint32_t fw_host_caps(void)
{
    FwCapsSource s = fw_caps_source_ref();
    return s ? s() : 0u;
}

// The regions of the running part; the all-zero table (type 0) when the part is none we know: nothing fits it, and the writers refuse before an erase.
inline const FwRegions &fw_reg(void)
{
    static const FwRegions none = { 0, 0, 0, 0, 0, 0, 0, 0 };
    const FwRegions *r = fw_regions_for_caps(fw_host_caps());
    return r ? *r : none;
}

#endif
