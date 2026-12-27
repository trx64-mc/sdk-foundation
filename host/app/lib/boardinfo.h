// T53 8.1 D3, D4: what the host knows of the board it runs on - the FPGA part, the flash chip, and the two identifiers of the chips (the FPGA's device DNA, the flash's
// unique ID). Pure: the board's reads are boardinfo_board.cc (the DNA registers of host/dna.v, the JEDEC ID and the unique ID of the flash), the texts are made here
// and benched in tests/hostapp/test_boardinfo.cc.
//
// Privacy (Alex, 2026-12-25): the two identifiers are shown on F8 System status, tab 1 ("Host menu"), and in the web page's copy of that box (T360 D14: GET /v1/web/settings,
// behind the token): boardinfo_text() is the only place that formats them, and boardinfo_report_line() - the line of /v1/report and the bug report - has neither. No log line
// or report takes them.
#ifndef HOST_BOARDINFO_H
#define HOST_BOARDINFO_H

#include <stdint.h>

struct BoardRaw {
    uint32_t caps;              // the capability word of the running gateware (fw_host_caps(): bits 29:28 the FPGA part)
    bool jedec_ok;              // the flash answered the JEDEC ID (not 00 00 00, not FF FF FF)
    uint8_t jedec[3];           // manufacturer, memory type, capacity code
    bool serial_ok;             // the flash gave a unique ID (not all 00, not all FF)
    uint8_t serial[8];
    bool dna_ok;                // the gateware has the DNA reader (host/dna.v: ID byte 0xD4) and it has read the DNA (valid bit)
    uint8_t dna[8];             // the DNA as a 64-bit number, little endian: 57 bits
};

struct BoardText {
    char fpga[32];              // "XC7A50T", "XC7A100T"
    char fpga_id[40];           // the DNA, 15 hex digits, or "not available"
    char flash[64];             // "Winbond W25Q128, 16 MB"; an unknown chip: its JEDEC ID in hex
    char flash_id[40];          // the unique ID, 16 hex digits, or "not available"
    bool fpga_id_ok, flash_id_ok;
};

void boardinfo_text(const BoardRaw &r, BoardText *t);

// The one line of /v1/report and of the bug report: the part, the flash chip (no identifier) and the flash addresses of the part in use (flashregion.h).
int boardinfo_report_line(const BoardRaw &r, char *out, int cap);

// The board's reads (boardinfo_board.cc; a test brings its own). One call fills everything the board can say; what it cannot read stays not ok.
void boardinfo_read(BoardRaw *r);

#endif
