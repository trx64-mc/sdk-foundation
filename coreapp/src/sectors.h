// The sector-server media kind (T104 5.1, 5.2 `media_slot: sectors`): the core has a hard disk it does not hold in memory. It posts one
// request at a time into a mailbox (unit, read or write, LBA) and the base answers with 512 bytes through a staging sector in the DDR2
// window. Nothing of the file is parsed or loaded: an HDF of any size is served by offset, so offsets and sizes are 64 bit (an exFAT
// image can be larger than 4 GiB, T104.1 D16). The Amiga's HD0, HD1 and HD2 are three of these.
//
// The size is announced to the core in a register that holds sectors when the core's FEATURES bit says so and bytes otherwise: the
// encoding is read from the core at mount, never written in the record (the Amiga core of run 35 counts bytes, the later ones sectors).
// An image the register cannot hold in the core's encoding is refused with the reason. Pure: CoreIo and CoreFs only.
#ifndef COREAPP_SECTORS_H
#define COREAPP_SECTORS_H

#include "ctx.h"
#include "secrec.h"
#include "winslot.h"                  // one block: a library that includes one of the two headers has the other, as it had them through engines.h

struct SecUnit {
    CoreFile *file;
    bool mounted, writable, unsynced;
    bool folder;                          // file is a FolderDisk (folderhd.h, T128): not closed through CoreFs, folded back at idle
    uint64_t size;                        // bytes
    uint32_t last_write_ms;
    char name[64];
    char spec[200];                       // what the .cfg and a media set say about it: the image's path, or "folder <path>, <GB> GB" (T180 D2, D5)
};

struct SecState {
    SecUnit unit[SEC_UNITS_MAX];
};

// The state of the units of this run: the block owns it (T354 step 2; it was Engines::sec). One object for the application's one core, zero before the first mount, no constructor.
SecState &sec_all(void);

struct FolderHdApi;
// The folder disk library gives the engine its table (folderhd_exports.cc, the library's bind entry). Without one, mounting a folder is refused with a reason (T239.3 P3-1).
void sec_set_folderhd(const FolderHdApi *api);
// A disk with a Rigid Disk Block can say in its rdb_Flags that no disk comes after it (RDBFF_LAST, RDBFF_LASTTID): the machine then stops looking and never finds the units behind it. With this on, the
// machine reads that block of a unit with a mounted unit behind it with the two flags off and the checksum right; the image is not changed. Off until a core asks for it.
#define SEC_RDB_CHAIN 1
void sec_set_rdb_chain(bool on);
int sec_mount(CoreCtx *c, int u, const char *path, char *msg, int msglen);
// T128: a folder as a hard disk. `spec` is what the menu hands over: "<folder>/<size in GB>" (the size is the last path component, empty: the default).
int sec_mount_folder(CoreCtx *c, int u, const char *spec, char *msg, int msglen);
// The size the menu suggests for the folder the person chose (c->media_dir): 1 GB, less when the medium or the core cannot back that, as text ("" none).
const char *sec_folder_offer(CoreCtx *c);
// Writes everything pending for the unit back first (a folder disk: the full fold-back), then tells the core and closes it. A write-back that fails keeps
// the unit mounted: 5 and the reason in msg (T180 D4).
int sec_eject(CoreCtx *c, int u, char *msg, int msglen);
// Writes back every unit (a folder disk completely); true when all are on their medium, else false with the first unit's reason in msg.
bool sec_sync_all(CoreCtx *c, char *msg = 0, int msglen = 0);
bool sec_pending(CoreCtx *c);
void sec_reannounce(CoreCtx *c);
// Answers requests until the mailbox is empty or `max` were served; returns how many. The poll asks to be called again at once when it
// served any (sector after sector is how a disk is read).
int sec_service(CoreCtx *c, int max);
// The idle sync of the policy.
void sec_idle(CoreCtx *c);
const char *sec_name(CoreCtx *c, int u);

template <int N> const char *sec_state(CoreCtx *c) { return sec_name(c, N); }

#endif
