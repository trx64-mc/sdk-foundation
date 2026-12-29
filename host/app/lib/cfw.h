// The .cfw firmware image, read side (T115 D1, D3). A .cfw carries a complete firmware: a pre-header, an updater
// image with one or more Xilinx .bit files (one per FPGA size) and, after the LAST .bit, one application record
// {load, length, start} followed by the application. The host starts such a firmware by loading the .bit for the
// FPGA it runs on through the ICAP (IPROG) and handing the application over in DDR2.
// Pure code: the bytes come through a CorSource, so the same parser runs in tests/hostapp/test_cfw.cc and on the
// board over a file. docs/specs/T115-full-bitstream-cores.md is the description; the code is the check.
#ifndef HOST_CFW_H
#define HOST_CFW_H

#include <stdint.h>
#include "cor.h"

#define CFW_APP_ADDR      0x00030000u   // load and start the boot ROM of the full firmware expects (D1, D4)
#define CFW_UPDATER_ADDR  0x03000000u   // where the vendor's updater image (the record in front of a .ue2) loads and starts
#define CFW_APP_MAX       0x00400000u   // the largest application the staging area takes
#define CFW_BIT_MAX       0x00800000u   // the largest .bit file the staging area takes
#define CFW_SCAN_MAX      0x00400000u   // the first .bit is looked for in this many bytes from the start
// The parts a host can run on (T239.4.4 P3). The running gateware reports its part in bits 29:28 of the capability word (host/top.v
// FPGA_TYPE, host-app itu.h CAPAB_FPGA_TYPE): 2 = XC7A50T, 3 = XC7A100T; 0 and 1 are no supported part. IDCODEs are compared without the
// 4-bit version in the top nibble.
#define CFW_IDCODE_XC7A50T  0x0362C093u
#define CFW_IDCODE_XC7A100T 0x03631093u
#define CFW_IDCODE_MASK     0x0FFFFFFFu
#define CFW_CAPS_FPGA_TYPE  0x30000000u
#define CFW_CAPS_TYPE_SHIFT 28
#define CFW_BOOT_JUMP_ADDR  0x0000FFF8u // the boot ROM jumps to the word here ...
#define CFW_BOOT_MAGIC_ADDR 0x0000FFFCu // ... when the word here holds CFW_BOOT_MAGIC
#define CFW_BOOT_MAGIC      0x1571BABEu
#define CFW_IPROG_LEN     36

typedef enum {
    CFW_OK = 0,
    CFW_ERR_IO,         // cannot read the file
    CFW_ERR_FORMAT,     // not a .cfw (pre-header)
    CFW_ERR_TRUNCATED,  // a .bit or the application reaches past the end of the file
    CFW_ERR_NO_BIT,     // no .bit file in the image
    CFW_ERR_NO_50T,     // .bit files, but none for this FPGA (by the IDCODE inside, not by the text)
    CFW_ERR_NO_APP,     // no application record after the last .bit
    CFW_ERR_LOAD,       // the application record does not load and start at 0x30000
    CFW_ERR_RANGE,      // a .bit or the application is larger than the staging areas
    CFW_ERR_HASH,       // a large .cor: a part does not match the SHA-256 of its manifest
    CFW_ERR_HAS_BIT,    // cfw_probe_app_only: the file carries a bitstream
    CFW_ERR_NO_PART     // the running gateware reports no supported FPGA part (capability bits 29:28 are 0 or 1): no bitstream is accepted
} cfw_result_t;

const char *cfw_result_str(cfw_result_t r);

// The IDCODE of the FPGA part for a capability word (bits 29:28 through the part table in cfw.cc); 0 = no supported part.
uint32_t cfw_part_idcode(uint32_t caps);
// The name of that part ("XC7A50T", "XC7A100T"); "none" for 0.
const char *cfw_part_name(uint32_t idcode);
// Where the capability word comes from. The host application sets it once, first thing (getFpgaCapabilities); the host tests set a stub.
// Not set: the XC7A50T (the part of every host test that does not care).
void cfw_set_caps_source(uint32_t (*fn)(void));
// The IDCODE of the running part, read through the source above; 0 = no supported part. The one value every probe is given.
uint32_t cfw_host_idcode(void);

// The DDR2 address map the application is staged under (D3).
enum { CFW_MAP_GIDEON_BL4 = 0, CFW_MAP_IDENTITY = 1 };

struct CfwInfo {
    char name[48];          // "<design> <date> <time>" from the .bit header's fields a, c and d
    char part[16];          // the .bit header's field b (a name only; the IDCODE decides)
    char id[24];            // a large .cor: the manifest's core id (core.toml id): the T135 scratch file's stamp, and what the hand-over carries for the shared-ID pick (T115 7); empty for a .cfw
    uint32_t idcode;        // of the chosen .bit
    int map;                // CFW_MAP_*: identity when the .bit writes the AXSS register, else gideon_bl4
    uint32_t bit_off, bit_len;   // the chosen .bit file inside the .cfw, header included
    uint32_t app_off;       // offset of the application record; its bytes follow after 12 (a large .cor has no record: app_data == app_off)
    uint32_t app_data;      // offset of the application's bytes
    uint32_t app_len, app_load, app_entry;
    uint32_t file_size;
    bool from_cor;          // a large .cor (T115 section 7): name and part are the manifest's, the SHA-256 values below are set
    int cor_origin;         // a large .cor: the manifest's origin (cor.h COR_ORIGIN_*); 0 for a .cfw
    char bit_sha[65], app_sha[65];
    char self_name[48];     // T254: the name the firmware gives itself ("Commodore 1.2.1"), set by cfw_read_self; "" when not read or not said
    char self_ver[24];      // T254: its version ("1.2.1"), same source; `name` stays the .bit header's (the icon kind reads it)
};

// T290: a firmware this project did not build as a core, so it needs the keyboard board's announce itself: every .cfw and every .ue2 (!from_cor), and a
// large .cor whose manifest says origin foreign or backup (a converted or backed-up stock firmware). Our own large cores set the board bit in their gateware.
// T304 D4: the same starts write the config store of the flash: the settings seesaw takes every start this names.
bool cfw_vendor(const CfwInfo &ci);

// True for a file name ending in .cfw or .ue2 (any case).
bool cfw_is_name(const char *name);

// T254: the name and version a foreign firmware gives itself, by the rule of the backup (update_trx.cc, fw_version): the line
// "Software version:   <version>" of the version report in its application, and the vendor from the version's first digit (1 Commodore,
// 3 Gideon, any other "Firmware"); the text "TRX64 Ultimate" names TRX64-Ultimate. Only the application's last 512 KiB are read (app_data,
// app_len of cfw_probe; the measured distances are in cfw.cc): a .cfw's updater can hold both texts (TRX64-Ultimate's does), and a key with
// no version after it is passed over. A TRX64 build (the design "top") without the TRX64 text is not named (its line is the Gideon base's). Sets ci.self_name and
// ci.self_ver and returns true when the application says its version; false leaves them empty (cannot read, no such line in the part read, or that TRX64 case).
bool cfw_read_self(CorSource &src, CfwInfo &ci);

// T382: the board family a stock firmware is made for, from the version line it gives itself (cfw_read_self: Commodore's 1.x is the C64U's, Gideon's 3.x the U64's); "" when that is not said.
const char *cfw_family(const CfwInfo &ci);
// Both give themselves the same name (the version left out) and a is older than b. False whenever that cannot be told: no version, other names, a suffix with "-" or a form that does not compare.
bool cfw_older(const CfwInfo &a, const CfwInfo &b);

// What a person reads as the firmware's name: the name it gives itself (T254), else the .bit header's "<design> <date> <time>".
const char *cfw_title(const CfwInfo &ci);

// Reads and checks the image. running_idcode: the IDCODE of the FPGA the host runs on. A file that starts with the .cor magic is read
// as a large core: the manifest, its IDCODE against running_idcode AND against the IDCODE inside the bitstream, the map against the AXSS
// write inside it; the bitstream is the record as it lies in the file (bit_off, bit_len), the application its raw image. A layer-2 .cor
// is CFW_ERR_FORMAT here. No hashes are computed (the File Browser's add runs cor_large_verify; a registry install has the whole file's SHA-256, T331 P2).
cfw_result_t cfw_probe(CorSource &src, uint32_t running_idcode, CfwInfo &ci);

// T292 P2 (#292): a .cfw/.ue2 with no bitstream at all (cfw_probe says CFW_ERR_NO_BIT) holds an application only: a patch for a vendor bitstream. Finds its application
// record {0x30000, length, 0x30000} (4-byte aligned, behind the updater of a .ue2 or the pre-header of a .cfw) and fills ci.app_off, app_data, app_len, app_load, app_entry and
// file_size. CFW_OK, or CFW_ERR_FORMAT (not a firmware image), CFW_ERR_HAS_BIT (it does carry a bitstream: a full firmware), CFW_ERR_NO_APP, CFW_ERR_IO, CFW_ERR_RANGE (the record names more than CFW_APP_MAX) or CFW_ERR_TRUNCATED (the
// application reaches past the end of the file). Only the first CFW_SCAN_MAX bytes are searched, for the bitstream and for the record alike (the browse cursor runs this).
cfw_result_t cfw_probe_app_only(CorSource &src, CfwInfo &ci);

// The IDCODE the configuration packets of the bitstream (`len` bytes at `off`) write; false when there is none (T152: the .txu check).
bool cfw_bit_idcode(CorSource &src, uint32_t off, uint32_t len, uint32_t *idcode);

// Where the byte at application offset `off` is staged, for a map (D3): stage[cfw_map_off(k, off)] = app[off].
// Only address bits 6:3 move, so every 128-byte block stays where it is.
uint32_t cfw_map_off(int kind, uint32_t off);
uint32_t cfw_unmap_off(int kind, uint32_t off);

// Copies n bytes of the application, which start at application offset `off`, into the staging area `dst` (128-byte
// aligned, holding the whole image rounded up to 128) under map `kind`. off and n are multiples of 128, src and dst
// are 4-byte aligned; pad the last chunk with zeros to 128.
void cfw_stage_copy(int kind, void *dst, uint32_t off, const void *src, uint32_t n);

// The hand-over page of a legacy start (T112 Q1), staged under the application's map: `page` (HANDOVER_PAGE_BYTES, 4-byte aligned) is what
// gets copied to HANDOVER_ADDR. A large .cor (ci.from_cor) carries its path as the host opened it, the manifest's name and its id (the application
// picks among descriptors that share an ID word by the id first, the name second, start.cc); the version stays empty, the host key and the
// video word are 0. A .cfw gets a wiped page, so a
// block of an earlier start cannot be taken for its own.
#define CFW_HANDOVER_BYTES 4096u
// T191 S9: `ymdhms` (year, month, day, hour, minute, second; 0 = the host has no valid clock) goes into the block of a .cor start, so a
// large core's application (the A1200) gets the board's time.
void cfw_handover_page(const CfwInfo &ci, const char *path, uint8_t *page, const int *ymdhms = 0);

// The bytes the ICAP gets for IPROG with WBSTAR = faddr, in bitstream (file) order (D4).
void cfw_iprog_seq(uint32_t faddr, uint8_t out[CFW_IPROG_LEN]);

#endif
