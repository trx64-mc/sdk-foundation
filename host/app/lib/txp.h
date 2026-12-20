// The .txp app patch, read side (T271 D3, D7, D8, D10, D13) and the writer for a patch made on the board (T292 P2). A .txp carries the patched application of a vendor firmware and names the bitstream it runs on by
// SHA-256, never carries one. Format: tools/txp_pack.py (its docstring) and the spec's "The file as decided". Pure code: the bytes come through a CorSource, so the
// same reader runs in tests/hostapp/test_txp.cc and on the board over a file.
#ifndef HOST_TXP_H
#define HOST_TXP_H

#include <stdint.h>
#include "cor.h"

#define TXP_MANIFEST_MAX 4096        // the host reads at most this many bytes of the manifest
#define TXP_FORMAT       1
#define TXP_APP_ADDR     0x30000u    // app_load and app_entry: the vendor application is linked for it
#define TXP_APP_MAX      0x400000u   // the staging area (coreboot.h STAGE_APP_MAX)
#define TXP_BITS_MAX     4
#define TXP_TEXT         64          // a text field: 1 to 63 printable ASCII characters

typedef enum {
    TXP_OK = 0,
    TXP_ERR_IO,          // cannot read the file
    TXP_ERR_MAGIC,       // not a .txp
    TXP_ERR_LENGTH,      // the length field or a record does not fit the file
    TXP_ERR_RECORDS,     // the records are not exactly manifest, application
    TXP_ERR_MANIFEST,    // the manifest is not JSON, or lacks or mis-writes a field
    TXP_ERR_FORMAT,      // a manifest format this host does not know
    TXP_ERR_NO_BITS,     // no `bits` entry: it names no bitstream
    TXP_ERR_LOAD,        // app_load / app_entry are not 0x30000
    TXP_ERR_SIZE,        // app_size is not the application record's length (or it is empty or over 4 MiB)
    TXP_ERR_ESP,         // esp_version is not <major>.<minor>
    TXP_ERR_HASH         // the application does not match app_sha256
} txp_result_t;

const char *txp_result_str(txp_result_t r);

struct TxpBit {
    uint32_t idcode;
    char sha[65];                    // SHA-256 of the whole .bit file, lower-case hex
};

struct TxpInfo {
    char name[TXP_TEXT], version[TXP_TEXT], author[TXP_TEXT];
    char base_product[TXP_TEXT], base_version[TXP_TEXT];        // the vendor firmware it is built on (D10)
    char esp_version[TXP_TEXT], esp_tested[TXP_TEXT];           // "1.14"
    char app_commit[TXP_TEXT];
    int nbits;
    TxpBit bits[TXP_BITS_MAX];
    uint32_t app_off, app_size;                                 // where the application's bytes lie in the file
    char app_sha[65];
    uint32_t file_size;
};

// Reads header, both records' layout and the manifest, and checks everything but the application's hash (txp_verify_app does that).
txp_result_t txp_probe(CorSource &src, TxpInfo &ti);

// Streams the application and compares its SHA-256 with app_sha256. progress(done, total, ctx) per chunk, may be NULL; a non-zero return stops (TXP_ERR_IO).
typedef int (*txp_progress_t)(uint32_t done, uint32_t total, void *ctx);
txp_result_t txp_verify_app(CorSource &src, const TxpInfo &ti, txp_progress_t progress = 0, void *ctx = 0);

// SHA-256 of `len` bytes at `off` (a .bit file inside a firmware image), lower-case hex. False when the source cannot be read.
bool txp_sha_range(CorSource &src, uint32_t off, uint32_t len, char out[65], txp_progress_t progress = 0, void *ctx = 0);

// T292 P2: a .txp made from `app_len` bytes at `app_off` of `src` (the application of a firmware file WITHOUT its 12-byte record header, D13) and the fields of `ti`:
// name, version, author, base_product, base_version, esp_version (esp_tested and app_commit when set) and bits[0..nbits). The file goes to "<dst>.part", is read back and compared,
// and replaces `dst` only then (an existing `dst` is removed after the check). progress as above; a non-zero return stops with TXW_ERR_CANCEL and leaves nothing behind.
typedef enum { TXW_OK = 0, TXW_ERR_FIELD, TXW_ERR_READ, TXW_ERR_WRITE, TXW_ERR_ROOM, TXW_ERR_VERIFY, TXW_ERR_CANCEL } txp_write_t;
struct FoFs;
txp_write_t txp_write(FoFs &fs, CorSource &src, uint32_t app_off, uint32_t app_len, const TxpInfo &ti, const char *dst, txp_progress_t progress = 0, void *ctx = 0);
const char *txp_write_str(txp_write_t r);
bool txp_text_ok(const char *s);                  // a text field: 1 to 63 printable ASCII characters

// A core entry fits when the SHA-256 of its bitstream is one of the patch's `bits` (the IDCODE is information only, D7).
bool txp_fits(const TxpInfo &ti, const char *bit_sha);

// "1.14" or "V1.14": major and minor as numbers (the module reports them so; 1.30 is newer than 1.14).
bool txp_ver_parse(const char *s, uint16_t *major, uint16_t *minor);
enum TxpEsp { TXP_ESP_OK = 0, TXP_ESP_OLDER, TXP_ESP_UNKNOWN };
// D2: the module's version the same or newer than the patch needs: OK; older: OLDER; `known` false (not read): UNKNOWN.
TxpEsp txp_esp_check(const TxpInfo &ti, bool known, uint16_t major, uint16_t minor);

#endif
