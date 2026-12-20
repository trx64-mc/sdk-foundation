// T290 D3: the header of a stock firmware's bitstream, patched in RAM before it is written to the flash copy: dual SPI (BSPI register,
// read opcode 0x3B) and the faster configuration clock (OSCFSEL in COR0), with the configuration CRC made right again. The vendor file is
// never changed; this works on the copy in RAM that legacy.cc compares with, and writes to, the flash drive. Pure code.
//
// The CRC is the 7-series configuration CRC (UG470): CRC-32C (0x1EDC6F41, reflected 0x82F63B78) over every register write after the
// last CMD RCRC, each write as its 32 data bits then its 5 register address bits, least significant bit first. A write to the CRC
// register is the check word; the register is reset by CMD RCRC and by a passed check. The rules were checked against the
// check words of real bitstreams (an uncompressed 50T firmware and our own compressed one: every check word reproduced).
// Nothing is patched unless the stream's own check words reproduce first: a stream this walk does not understand stays as it is.
#ifndef HOST_BITPATCH_H
#define HOST_BITPATCH_H

#include <stdint.h>

#define BP_REG_CRC   0x00u
#define BP_REG_CMD   0x04u
#define BP_REG_COR0  0x09u
#define BP_REG_BSPI  0x1Fu
#define BP_CMD_RCRC  0x07u
#define BP_CMD_DESYNC 0x0Du

// BSPI_READ register: [7:0] read opcode, [9:8] bus width (0 x1, 1 x2, 2 x4). Fast read dual output: opcode 0x3B, width x2.
#define BP_BSPI_X2          0x0000013Bu
// COR0 [22:17] OSCFSEL, the configuration clock. Measured on real bitstreams: CONFIGRATE 3 = 0x00, 16 = 0x11, 33 = 0x21.
#define BP_COR0_OSC_SHIFT   17u
#define BP_COR0_OSC_MASK    (0x3Fu << BP_COR0_OSC_SHIFT)
#define BP_OSC_33MHZ        0x21u

enum bp_result_t {
    BP_PATCHED = 0,     // the header was changed and the check words rewritten
    BP_ALREADY,         // BSPI and COR0 already say it (nothing changed)
    BP_NO_SYNC,         // no sync word in the first 1 KiB
    BP_NO_BSPI,         // no BSPI write in the stream (before the DESYNC)
    BP_NO_COR0,         // no COR0 write
    BP_BAD_STREAM,      // a packet the walk does not know, or the stream ends early
    BP_CRC_MISMATCH,    // a check word of the stream does not reproduce: unpatched stream, nothing changed
    BP_NO_CHECK         // the stream has no CRC check word after the COR0 write: nothing to make right, nothing changed (a bitstream with CRC disabled)
};

const char *bitpatch_result_str(bp_result_t r);

// Patches bit[0..len) in place. oscfsel: the OSCFSEL to put into COR0 (BP_OSC_33MHZ). On any result but BP_PATCHED the bytes are as they were.
bp_result_t bitpatch_fast(uint8_t *bit, uint32_t len, uint32_t oscfsel = BP_OSC_33MHZ);

// One step of the configuration CRC: the register write (word, reg) folded into crc. Exported for the test.
uint32_t bitpatch_crc_step(uint32_t crc, uint32_t word, uint32_t reg);

#endif
