#ifndef BOARD_INFO_H
#define BOARD_INFO_H
// The boards the applications run on, one line each. The bitstream says which one it was built for (ITU_BOARD_TYPE, g_board_type of
// blocks/host-platform/gideon-io-misc/itu.vhd; every host and core bitstream has that unit at the same address); everything else is in the table here.
// A bitstream without the register reads 0, the C64 Ultimate; an unknown type and a native build (the tests on the Mac) are taken as that too.
#include <stdint.h>

#define BOARD_TYPE_C64U     0           // C64 Ultimate and Ultimate 64 Elite II (XC7A50T, XC7A100T)
#define BOARD_TYPE_U64      1           // Ultimate 64 and Ultimate 64 Elite (Cyclone V)

#define BOARD_PART_SGTL5000 0x01        // the sound chip is an SGTL5000 on the 1.8 V bus, not the NAU8822
#define BOARD_PART_NO_PLL   0x02        // no clock synthesizer: the gateware makes the video clocks itself
#define BOARD_PART_NO_KBEXP 0x04        // no keyboard and port expander on I2C

typedef struct {
    uint32_t clock_hz;                  // the application's processor and everything that divides its clock: timer, UART, SD card, the drive's bit timer
    uint16_t picture_rows;              // the rows of the gateware's picture table (family * 6 + resolution) the board can put out
    uint16_t width_480p;                // pixels of a line in 480p60: 640 (25.2 MHz), or 720 where the board has the 27 MHz clock only
    uint8_t  parts;                     // BOARD_PART_*
    const char *product;                // the machine's name; 0 = product.cc reads it from the board (C64 Ultimate or Elite II)
} BoardInfo;

#ifdef RISCV
#include "itu.h"
static inline uint8_t board_type(void) { return ioRead8(ITU_BOARD_TYPE); }
#else
static inline uint8_t board_type(void) { return BOARD_TYPE_C64U; }
#endif

static inline const BoardInfo *board_info(void)
{
    static const BoardInfo boards[] = {
        /* BOARD_TYPE_C64U */ { 100000000u, 0xFFFF, 640, 0, 0 },
        /* BOARD_TYPE_U64  */ {  60000000u, 0x0041, 720, BOARD_PART_SGTL5000 | BOARD_PART_NO_PLL | BOARD_PART_NO_KBEXP, "Ultimate 64" },     // 576p50 and 480p60
    };
    const uint8_t t = board_type();
    return &boards[t < sizeof(boards) / sizeof(boards[0]) ? t : BOARD_TYPE_C64U];
}

static inline uint8_t  board_parts(void)        { return board_info()->parts; }
static inline uint32_t board_clock_hz(void)     { return board_info()->clock_hz; }
static inline uint16_t board_picture_rows(void) { return board_info()->picture_rows; }
#endif
