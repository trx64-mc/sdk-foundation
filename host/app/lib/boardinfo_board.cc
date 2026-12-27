// T53 8.1 D4: the board's side of boardinfo.h - the device DNA registers of host/dna.v (0x10060930, region r_dna of ultimate_sys.vhd), the flash's JEDEC ID and its
// unique ID. None of them changes while the board is on, so the first complete read is kept (the web snapshot and the F8 page ask often): only the DNA is asked again
// until the gateware says it has it, and the flash is asked again until it answers.
#include "boardinfo.h"
#include "flashregion.h"
#include "flash.h"
#include "w25q_flash.h"
#include "FreeRTOS.h"
#include <string.h>

#define DNA_REG(o) (*(volatile uint8_t *)(0x10060930 + (o)))

static bool all_same(const uint8_t *b, int n)
{
    for (int i = 1; i < n; i++) {
        if (b[i] != b[0]) {
            return false;
        }
    }
    return true;
}

static BoardRaw g_have;
static bool g_have_jedec, g_have_serial;

void boardinfo_read(BoardRaw *out)
{
    BoardRaw *r = &g_have;
    r->caps = fw_host_caps();
    // an older host gateware leaves the region at 0 (ultimate_sys answers every undecoded byte with 0): the ID byte tells
    if (!r->dna_ok && DNA_REG(0) == 0xD4 && (DNA_REG(2) & 1)) {
        for (int i = 0; i < 8; i++) {
            r->dna[i] = DNA_REG(4 + i);
        }
        r->dna_ok = true;
    }
    if (!g_have_jedec) {
        portENTER_CRITICAL();                                   // the command and its answer in one piece, as w25q_flash.cc does
        SPI_FLASH_CTRL = SPI_FORCE_SS | SPI_LEVEL_SS;
        SPI_FLASH_DATA = 0xFF;
        SPI_FLASH_CTRL = SPI_FORCE_SS;
        SPI_FLASH_DATA = W25Q_JEDEC_ID;
        for (int i = 0; i < 3; i++) {
            r->jedec[i] = SPI_FLASH_DATA;
        }
        SPI_FLASH_CTRL = SPI_FORCE_SS | SPI_LEVEL_SS;
        portEXIT_CRITICAL();
        r->jedec_ok = !(all_same(r->jedec, 3) && (r->jedec[0] == 0x00 || r->jedec[0] == 0xFF));
        g_have_jedec = r->jedec_ok;
    }
    Flash *fl = g_have_serial ? 0 : get_flash();
    if (fl) {
        fl->read_serial(r->serial);                             // W25Q_Flash::read_serial: command 0x4B, four dummy bytes, eight bytes
        r->serial_ok = !(all_same(r->serial, 8) && (r->serial[0] == 0x00 || r->serial[0] == 0xFF));
        g_have_serial = r->serial_ok;
    }
    *out = *r;
}
