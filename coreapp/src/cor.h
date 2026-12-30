// The .cor core bundle, read side (T84 D5, T115 large cores). Format: tools/cor_pack.py (its docstring is the spec).
// Pure code: the bytes come through a CorSource, so the same parser runs on the host in
// tests/hostapp/test_cor.cc and on the board over FileManager files (cor_file.cc).
#ifndef HOST_COR_H
#define HOST_COR_H

#include <stdint.h>

#define COR_MANIFEST_MAX  2048
#define COR_REC_MAX       32         // a file with more records than this is refused (records skipped for an unknown type count)
#define COR_REC_KNOWN     12         // the highest record type this reader knows; a higher one is skipped

// COR_PART_FULL: record 5, the full bitstream of a LARGE core (manifest "kind":"large", T115 section 7); it replaces the partial.
// COR_PART_DESC, COR_PART_LIBS: records 6 and 7, the menu description and the libraries of the core (T104.1 D9, D12); either kind of core may
// carry them, a bundle without them has size 0 for both and is read as it always was.
// COR_PART_PRE, COR_PART_POST: records 9 and 10, the pre and the post install hook, each a TOML text (T239.4 D12; the manifest's pre_size/pre_sha256, post_size/post_sha256).
// COR_PART_SUMS: record 11, the checksums of the known dumps of the core's ROMs (T378, romsum.h; the manifest's sums_size/sums_sha256). A reader before T378 skips it.
// COR_PART_UI: record 12, the status panels and the descriptions of the core's operations (T389 D10, panels.h; the manifest's ui_size/ui_sha256). A reader before T389 skips it.
// A record type above COR_REC_KNOWN (12) is skipped by cor_probe when its place in the layout is valid (T239.4.4 P1).
// COR_PART_FILES: record 8, the files the core installs on the SD (tools/cor_pack.py, the application's coreapp/src/instfiles.cc reads it).
enum { COR_PART_PARTIAL = 0, COR_PART_APP = 1, COR_PART_ICON = 2, COR_PART_FULL = 3, COR_PART_DESC = 4, COR_PART_LIBS = 5, COR_PART_FILES = 6, COR_PART_PRE = 7, COR_PART_POST = 8, COR_PART_SUMS = 9, COR_PART_UI = 10, COR_PARTS = 11 };

typedef enum {
    COR_OK = 0,
    COR_ERR_IO,        // cannot read the file
    COR_ERR_FORMAT,    // not a bundle, truncated, manifest and records disagree
    COR_ERR_HASH,      // a part does not match its SHA-256
    COR_ERR_RANGE,     // application load address/size outside what the host may overwrite
    COR_ERR_PARTIAL,   // T284 S3: a partial core of 0.3.x (a manifest without kind "large"): well formed enough to name itself, never started or added
    COR_ERR_LARGE      // a LARGE core (full bitstream): well formed, ci is filled; the host starts it through legacy_stage
} cor_result_t;

const char *cor_result_str(cor_result_t r);

class CorSource {
public:
    virtual ~CorSource() { }
    virtual uint32_t size() = 0;
    virtual bool read(uint32_t off, void *buf, uint32_t len) = 0;
};

struct CorInfo {
    char name[48];
    char shortn[8];                    // T209 D15: the text tile's short name (manifest "short", optional; "" = none)
    char version[24];
    char fpga[16];
    uint32_t contract;
    uint32_t host_key;                 // manifest "host_key" of a 0.3.x partial (T284: no host checks it any more)
    uint32_t app_load, app_entry;
    uint32_t size[COR_PARTS];          // 0 = part absent
    uint32_t off[COR_PARTS];          // file offset of the part's bytes
    char sha[COR_PARTS][65];          // lower-case hex from the manifest
    uint32_t file_size;
    uint32_t hdr_digest;               // FNV-1a of the file header and the manifest, never 0 (the start check compares it, T101 S10)
    bool large;                        // manifest "kind":"large": size[COR_PART_FULL] is the bitstream, size[COR_PART_PARTIAL] is 0
    uint32_t idcode;                   // large: the FPGA the bitstream is for (manifest "idcode")
    char map[12];                      // large: "identity" or "gideon_bl4" (manifest "map")
    char id[24];                       // large: the core's id
    int origin;                        // large (T137 D1): COR_ORIGIN_*; a manifest without "origin" is ours
    uint32_t flash_bit, flash_app;     // large, a backup (D2): where its bitstream and application lay in the SPI flash
    char flash_id[40];                 // large, a backup: the flash chip they were read from (Flash::get_type_string)
};

enum { COR_ORIGIN_TRX = 0, COR_ORIGIN_FOREIGN = 1, COR_ORIGIN_BACKUP = 2 };

// Reads header, manifest and record layout (no part bytes). A large core (T115) returns COR_ERR_LARGE with ci filled; a 0.3.x
// partial returns COR_ERR_PARTIAL with its name and version filled (T284 S3: no host starts it).
cor_result_t cor_probe(CorSource &src, CorInfo &ci);

// Streams part `part` into dst (size ci.size[part]) in chunks, hashing as it goes, and compares
// with the manifest. progress(done, total, ctx) is called per chunk; may be NULL.
typedef void (*cor_progress_t)(uint32_t done, uint32_t total, void *ctx);
// verify=false only reads (the caller trusts the manifest hash from an earlier check).
cor_result_t cor_read_part(CorSource &src, const CorInfo &ci, int part, uint8_t *dst,
                           cor_progress_t progress, void *ctx, bool verify = true);

// The SHA-256 of one part against the manifest, streamed (the part is not kept). COR_ERR_HASH on a mismatch.
cor_result_t cor_verify_part(CorSource &src, const CorInfo &ci, int part, cor_progress_t progress = 0, void *ctx = 0);

// Large core: the SHA-256 of the parts in its manifest (application, icon, bitstream) against the file, streamed. The check that
// runs when the entry is added. *why is set on failure (static text).
bool cor_large_verify(CorSource &src, const CorInfo &ci, const char **why, cor_progress_t progress = 0, void *ctx = 0);

// Optional clock (cycles at any rate) for the timing counters below; NULL = not measured.
extern uint32_t (*cor_clock)(void);
extern bool cor_abort;                       // set by a progress callback: cor_read_part stops after the current chunk (COR_ERR_IO)
extern uint32_t cor_t_read, cor_t_hash;     // clock units spent reading / hashing since the last reset

// Value of "key" in the flat manifest JSON: string values are copied (escapes \" \\ \/ decoded, \uXXXX
// becomes '?'), numbers as their digits. False if the key is missing or the value does not fit.
bool cor_json_get(const char *json, const char *key, char *out, int outlen);

#endif
