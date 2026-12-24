// T358 D17: erase the flash in 64 KiB blocks (0xD8) and 32 KiB blocks (0x52) where a whole aligned block belongs to what a write replaces, 4 KiB sectors (0x20) at its edges.
// Pure code over FlashSpi (flashlock.h) and a hook for the port; flasherase_board.cc is the port on the board, tests/hostapp/test_flasherase.cc runs the sequence against a model of
// the chip.
//
// W25Q128JV data sheet, Rev. F (2018-03-27), 9.6 AC Characteristics (the numbers the times below follow):
//   tPP  page program        typ 0.4 ms    max 3 ms
//   tSE  sector erase 4 KB   typ 45 ms     max 400 ms
//   tBE1 block erase 32 KB   typ 120 ms    max 1,600 ms
//   tBE2 block erase 64 KB   typ 150 ms    max 2,000 ms
// 8.2.15-8.2.17: the erase starts when /CS goes high after the address; BUSY (SR1 bit 0) is 1 until it ends; while it is 1 the chip ignores every instruction but Read Status
// Register and Erase/Program Suspend; WEL is cleared by the end of the cycle; an erase of a protected block is not executed. The data sheet says nothing about the content of an erase
// that lost its power: it is not guaranteed to be 0xFF or the old data (the tests treat the whole block as garbage).
#ifndef HOST_FLASHERASE_H
#define HOST_FLASHERASE_H

#include <stdint.h>
#include <string.h>
#include "flashlock.h"
#include "flash.h"

#define FE_SECTOR  4096u
#define FE_BLOCK32 32768u
#define FE_BLOCK64 65536u

// The time out of a wait for BUSY to end: the data sheet's maximum of the erase plus a tenth (the poll's own time).
#define FE_MS_SECTOR  440
#define FE_MS_BLOCK32 1760
#define FE_MS_BLOCK64 2200

// Header only, so that every unit that links the flash layer (flashfw.cc, flashhealth_board.cc) has it without a file of its own.
//
// WREN, the erase command with its 24-bit address, wait for BUSY, WRDI. bytes: 4096, 32768 or 65536; addr aligned to bytes. false: not aligned, other size, or BUSY did not end in time
// (the chip may still be erasing then: the caller touches the chip no more). Whoever calls it keeps every other user of the chip off for its whole time (flasherase_board.cc).
inline bool fe_w25q_erase(FlashSpi &spi, uint32_t addr, uint32_t bytes)
{
    uint8_t op;
    int ms;
    if (bytes == FE_SECTOR) {
        op = 0x20; ms = FE_MS_SECTOR;
    } else if (bytes == FE_BLOCK32) {
        op = 0x52; ms = FE_MS_BLOCK32;
    } else if (bytes == FE_BLOCK64) {
        op = 0xD8; ms = FE_MS_BLOCK64;
    } else {
        return false;
    }
    if ((addr % bytes) || addr > 0xFFFFFFu) {
        return false;
    }
    spi.begin();
    spi.send(0x06);                                            // write enable (the non-volatile one: 0x50 is for the status registers only)
    spi.end();
    spi.begin();
    spi.send(op);
    spi.send((uint8_t)(addr >> 16));
    spi.send((uint8_t)(addr >> 8));
    spi.send((uint8_t)addr);
    spi.end();                                                 // /CS high: the erase starts
    const bool ok = spi.wait_idle(ms);
    spi.begin();
    spi.send(0x04);                                            // write disable
    spi.end();
    return ok;
}

// The port's block erase (flasherase_board.cc sets it; null where there is none: the tests that do not model it, an emulator without it). false: it did not finish.
typedef bool (*fe_block_fn)(uint32_t chip_addr, uint32_t bytes);
inline fe_block_fn &fe_block_hook() { static fe_block_fn f = 0; return f; }

// Does this flash take block erases? The W25Q128 of the C64U (JEDEC EF 40 18: the driver's tester accepts only memory type 0x40 and the type string says capacity 0x18), 256-byte pages,
// 4 KiB sectors, a hook. Every other chip, and the 100T's when it is another one, keeps the sector erase.
inline bool fe_fast(Flash *fl)
{
    return fe_block_hook() && fl && !strcmp(fl->get_type_string(), "Winbond W25Q128") && fl->get_page_size() == 256 && fl->get_sector_size(0) == (int)FE_SECTOR && fl->need_erase();
}

// The largest erase that starts at chip_addr (4 KiB aligned) and stays inside `remaining` bytes (a multiple of 4096): 65536, 32768 or 4096 (alignment against the chip's address,
// not the volume's).
inline uint32_t fe_unit(Flash *fl, uint32_t chip_addr, uint32_t remaining)
{
    if (!fe_fast(fl) || (chip_addr % FE_SECTOR)) {
        return FE_SECTOR;
    }
    if (!(chip_addr % FE_BLOCK64) && remaining >= FE_BLOCK64) {
        return FE_BLOCK64;
    }
    if (!(chip_addr % FE_BLOCK32) && remaining >= FE_BLOCK32) {
        return FE_BLOCK32;
    }
    return FE_SECTOR;
}

// Erases `bytes` (a value fe_unit returned) at chip_addr: the driver's sector erase for 4096, the block erase of the port above.
inline bool fe_erase(Flash *fl, uint32_t chip_addr, uint32_t bytes)
{
    if (bytes == FE_SECTOR) {
        return fl->erase_sector(fl->page_to_sector((int)(chip_addr / 256)));
    }
    return fe_fast(fl) && !(chip_addr % bytes) && fe_block_hook()(chip_addr, bytes);
}

#endif
