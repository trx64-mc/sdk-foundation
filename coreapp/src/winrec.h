// The record of the window-slot media kind (T354 step 2, the media block): what the core's description says about its floppy windows (desc.toml [window_media], record section 15).
// The kernel reads it (descrec.cc, desc_check.cc, the menu); the engine that serves it, its state and its operations are the media block's (winslot.h).
#ifndef COREAPP_WINREC_H
#define COREAPP_WINREC_H

#include <stdint.h>

#define WIN_SLOTS_MAX 4
#define WIN_TRACKS_MAX 160

struct WindowMediaSpec {
    const char *prefix;                   // "DF": the slot is named DF0, DF1 ... in the messages
    uint8_t nslots;                       // 1..WIN_SLOTS_MAX
    uint32_t base, stride;                // slot n starts at DDR2 window offset base + n * stride
    uint32_t max_image;                   // the largest file that is a disk (901,120 for an ADF)
    uint16_t mount_reg, mount_step;       // slot n's MOUNT register: mount_reg + n * mount_step (b0 present)
    uint32_t track_bytes;                 // a log entry names one of these
    uint16_t ntracks;                     // 1..WIN_TRACKS_MAX
    uint16_t dlog_status;                 // b0 not empty, b1 overflow (write b1 to clear)
    uint16_t dlog_track, dlog_drive;      // the head of the log
    uint16_t dlog_pop;                    // any write moves the head on
    uint16_t idle_flush_ms, max_dirty_ms; // 1000, 5000
};

#endif
