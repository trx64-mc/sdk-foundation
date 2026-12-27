// The MultiCore update package, .txu (T152 D3/D5): our own host and/or host app, packaged by tools/txu_pack.py (the writer; this file is the reader and
// the checks). Pure code over CorSource and the flash layer (flashfw.h), so tests/hostapp/test_txu.cc runs it against packages from the real writer and a
// fake flash. It knows nothing of Gideon's or Commodore's firmware: a .cfw/.ue2 is never a .txu (D3, S4), and installing those is T137's.
//
// Layout (little endian, tools/txu_pack.py is the same table):
//    0  "TXU1"
//    4  u32 hdr_len            80 + 48 * nparts (the CRC-32 below included)
//    8  u32 flags              0
//   12  u32 host_key           the AXSS stamp of the host part (txu_stage checks the part against it); 0 without a host part
//   16  u32 iface_provided     the host-app interface version the host part provides; 0 without a host part
//   20  u32 iface_needed       the host-app interface version the app part needs; 0 without an app part
//   24  u32 nparts            1 or 2
//   28  char origin[8]         "trx"
//   36  char version[24]       e.g. "main-1a2b3c4d"
//   60  char commit[16]        the git commit (15 characters at most)
//   76  nparts x { u32 kind (1 host, 2 app); u32 off; u32 size; u32 flash_addr; u8 sha256[32] }
//  hdr_len-4  u32 CRC-32 of the bytes before it
// The parts follow, 4-aligned; the file ends with the last of them. host part = the .bit as written at flash 0x000000; app part = the record and its
// data as written at 0x220000. Cores are never in a .txu (Q1).
//
// T239.4.2 D9: one member may lie between the header and the first part, a file for the flash drive (registry.u2a). Every released host (0.3.4 and older)
// passes over those bytes: it checks only that the first part starts at or behind the header, and no CRC covers them. The member, little endian:
//    0  "TXM1"
//    4  u32 mhdr_len           80 (this block, its CRC included)
//    8  u32 size               the member's bytes, which follow this block (1 .. TXU_MEMBER_MAX)
//   12  char name[32]          its file name in TXU_MEMBER_DIR, NUL-terminated, no folder
//   44  u8 sha256[32]          of the bytes
//   76  u32 CRC-32 of the 76 bytes before it
// Then the bytes, then zeros up to the next multiple of 4. The first part starts there: nothing else lies before it.
// T352 D1: a second member (netdrives.u2a, the library of the network drives) in the same form lies between the two parts. A host up to 0.3.7 takes exactly one member before the first
// part and passes over the bytes between the parts: it can read the package, writes registry.u2a, and the new host fetches netdrives.u2a from the .txu when it needs it (regaccess_board.cc).
#ifndef HOST_TXU_H
#define HOST_TXU_H

#include <stdint.h>
#include "cor.h"
#include "fileops.h"
#include "flashfw.h"

#define TXU_HDR_FIXED    80u
#define TXU_PART_BYTES   48u
#define TXU_KIND_HOST    1u
#define TXU_KIND_APP     2u
#include "setloc_paths.h"
#define TXU_MEMBER_MAGIC "TXM1"
#define TXU_MEMBER_HDR   80u
#define TXU_MEMBER_NAME  32
#define TXU_MEMBER_MAX   0x100000u
#define TXU_MEMBER_DIR      SETLOC_FLASH_TRX      // where a member is written (regapp.h REGAPP_FILE is TXU_MEMBER_DIR "/" TXU_MEMBER_REGISTRY)
#define TXU_MEMBER_REGISTRY "registry.u2a"       // the members this host takes: the registry app ...
#define TXU_MEMBER_NETDRIVES "netdrives.u2a"     // ... and the library of the network drives (netshare/netlib.h NDAPP_FILE)

// The host-app interface (D5): what the host gateware offers the app and what the app expects of it. The running host app is built for ONE host; the
// number moves whenever the interface between them changes in a way an old app or host cannot live with. A package's app and host must agree on it,
// and so must a package's single part with the part that stays in the flash.
#define TXU_IFACE_PROVIDED 1u     // what the host this app was built together with offers
#define TXU_IFACE_NEEDED   1u     // what this app expects of the host

typedef enum {
    TXU_OK = 0,
    TXU_ERR_IO,
    TXU_ERR_NOT_TXU,       // the magic is not TXU1
    TXU_ERR_FORMAT,        // truncated, header and parts disagree, a field out of range
    TXU_ERR_CRC,           // the header does not match its CRC-32
    TXU_ERR_ORIGIN,        // the origin is not "trx"
    TXU_ERR_PART           // a part is made for the other FPGA (the application at the other part's address, a bitstream beyond this part's slot): nothing is written
} txu_result_t;

const char *txu_result_str(txu_result_t r);
bool txu_is_name(const char *name);                     // ends in .txu (any case)

struct TxuPart {
    uint32_t kind, off, size, addr;
    uint8_t sha[32];
};

struct TxuMember {
    char name[TXU_MEMBER_NAME + 1];
    uint32_t off, size;            // its bytes in the file
    uint8_t sha[32];
};

struct TxuInfo {
    char origin[9], version[25], commit[17];
    uint32_t host_key, iface_provided, iface_needed;
    int nparts;
    TxuPart part[2];
    uint32_t file_size;
    bool has_member, has_member2;
    TxuMember member, member2;      // the registry app; the network drive library (T352 D1)
    const TxuPart *host() const { for (int i = 0; i < nparts; i++) if (part[i].kind == TXU_KIND_HOST) return &part[i]; return 0; }
    const TxuPart *app() const { for (int i = 0; i < nparts; i++) if (part[i].kind == TXU_KIND_APP) return &part[i]; return 0; }
};

// T221 D19: the bundle version the host runs ("" until the host app sets it), what an update file is compared with
extern char txu_running_version[32];
// Reads and checks the header and the member's block (no part bytes, no member bytes). *ci is filled as far as it got.
txu_result_t txu_probe(CorSource &src, TxuInfo *ci);

// What the running system is, for the checks that come before the first erase.
struct TxuRunning {
    uint32_t iface_provided;     // TXU_IFACE_PROVIDED of the running app
    uint32_t iface_needed;       // TXU_IFACE_NEEDED of the running app
};

struct TxuCheck {
    bool ok;
    char why[160];               // the reason in words when !ok
    bool has_host, has_app;
};

// S3: does this package fit? Nothing is read or written. The app must agree with the host that is there afterwards (the package's own, else the running
// one), and a host part must agree with the app that is there afterwards.
void txu_check(const TxuInfo &ci, const TxuRunning &run, TxuCheck *out);

struct TxuStaged {
    bool ok;
    const char *why;
    char host_sha[65], app_sha[65];
    uint32_t host_axss;
    uint32_t host_len, app_len;
};

// Reads the parts into bit_dst (at least FW_BIT_SLOT bytes of room) and app_dst (FW_APP_SLOT), compares each with the SHA-256 of the header, checks the
// host part (a .bit whose header length matches the part, the IDCODE of this FPGA, the stamp = host_key) and seals the image (flashfw.h: the
// application's record is checked there). The member's bytes are read through and compared with its SHA-256 too (T239.4.2 D9): a package whose member is
// damaged is refused before the first erase. Nothing is written anywhere. `abort` (may be NULL) is polled per chunk.
bool txu_stage(CorSource &src, const TxuInfo &ci, uint8_t *bit_dst, uint8_t *app_dst, FwStageProgress cb, void *ctx, bool (*abort)(void *), TxuStaged *o,
               FwImage *img);

// T239.4.2 D9: the member onto the flash drive. Its bytes go from src to dir/<stem>.new, are read back and compared by SHA-256 with the member's, then the
// old file goes and the new one gets its name: a cut leaves the old file, or none, under the name, never a wrong one. When the drive has no room for the new
// file beside the old one, the old one goes first (it belongs to another host application: nothing else uses it).
enum { TXU_MEMBER_FAILED = -1, TXU_MEMBER_SAME = 0, TXU_MEMBER_WRITTEN = 1 };
// TXU_MEMBER_SAME: dir/<name> holds these bytes already, nothing written. TXU_MEMBER_FAILED: *why says what, in words that follow "it ...".
int txu_member_write(FoFs &fs, CorSource &src, const TxuMember &m, const char *dir, const char **why);
// The update's step after the parts are written, or when the flash holds them already (host_core_flow.cc UpdateJob): the member goes to TXU_MEMBER_DIR when
// it is TXU_MEMBER_REGISTRY or TXU_MEMBER_NETDRIVES (both members, T352 D1). 1: written (one at least), `line` says so; -1: it failed, `line` says it for the result page; 0: nothing to do (no member, a member this host does
// not take, no file layer (fs null: a bench without the board's glue), or the file is there already). One log line ("[host] update: ...") either way.
int txu_member_apply(FoFs *fs, CorSource &src, const TxuInfo &ci, char *line, int n, void (*log)(void *ctx, const char *line), void *ctx);

// The cores on the media, as far as a host update concerns them (D1, T284): no core is bound to the host's key any more; a partial core of 0.3.x is not started by any host of 0.4.x, a large core is never affected.
struct TxuSurvey {
    int partial;                 // partial cores of 0.3.x found (COR_ERR_PARTIAL)
    int large;                   // large cores: never affected
};
// One .cor, as cor_probe described it.
void txu_survey_add(TxuSurvey *s, cor_result_t r);

#endif
