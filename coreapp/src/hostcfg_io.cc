// T163 D5: the board's file access for hostcfg.cc - host.cfg (setloc.h) through the FileManager.
#include "hostcfg.h"
#include "setloc.h"
#include "fm_setio.h"
#include "filemanager.h"
#include <stdio.h>
#include <string.h>

// T358 D2, S8: the settings may lie on a card or a stick. Its pointer is read before the first settings file, here; a medium that is not there (or two that answer to the serial) is "cannot be read": hostcfg.cc then
// keeps the defaults, marks them as not saved and writes nothing, so there is no second host.cfg anywhere (the flash holds none unless the pointer says flash).
static bool medium_usable(void)
{
    fm_setloc_ensure();
    const bool ok = setloc_medium() == SETM_FLASH || setloc_state() == SETS_THERE;
    if (!ok) {
        printf("[setloc] host.cfg: its medium is not there (state %d): not read, nothing is written\n", (int)setloc_state());
    }
    return ok;
}

static int board_read(char *buf, int max)
{
    if (!medium_usable()) {
        return -2;
    }
    File *f = NULL;
    const SetPath where(SETF_HOST_CFG);
    FRESULT r = FileManager::getFileManager()->fopen(where.dir, where.name, FA_READ, &f);
    if (r == FR_NO_PATH) {                          // no folder yet (first start) or no volume: only a folder we can make says the volume is there
        FRESULT m = FileManager::getFileManager()->create_dir(where.dir);
        r = (m == FR_OK || m == FR_EXIST) ? FR_NO_FILE : m;
    }
    if (r == FR_NO_FILE) {
        return -1;                                  // not there: the first start
    }
    if (r != FR_OK || !f) {
        return -2;                                  // there may be a file, the disk says otherwise: do not take over, do not write
    }
    uint32_t got = 0;
    r = f->read(buf, (uint32_t)max, &got);
    FileManager::getFileManager()->fclose(f);
    return (r == FR_OK) ? (int)got : -2;
}

static bool (*gate_take)(void);
static void (*gate_give)(void);

void hostcfg_set_write_gate(bool (*take)(void), void (*give)(void))
{
    gate_take = take;
    gate_give = give;
}

static bool board_write_now(const char *buf, int len)
{
    FileManager *fm = FileManager::getFileManager();
    const SetPath where(SETF_HOST_CFG);
    fm->create_dir(where.dir);                      // exists or not: the open tells
    File *f = NULL;
    if (fm->fopen(where.dir, where.name, FA_CREATE_ALWAYS | FA_WRITE, &f) != FR_OK || !f) {
        return false;
    }
    uint32_t wr = 0;
    FRESULT r = f->write(buf, (uint32_t)len, &wr);
    return fm->fclose(f) == FR_OK && r == FR_OK && (int)wr == len;      // T352 F4: the close of a network drive flushes the last block
}

static bool board_write(const char *buf, int len)
{
    if (!medium_usable()) {
        return false;
    }
    if (gate_take && !gate_take()) {
        return false;
    }
    const bool ok = board_write_now(buf, len);
    if (gate_give) {
        gate_give();
    }
    return ok;
}

static const HostCfgIo board_io = { board_read, board_write };

void hostcfg_install_board(void)
{
    hostcfg_install(&board_io);
}
