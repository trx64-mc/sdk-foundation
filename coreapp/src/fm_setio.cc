#include "fm_setio.h"
#include "mediasniff.h"
#include "volist.h"
#ifndef TRX_UPDATER
#include "setloc_secrets.h"
#endif
#include "file_device.h"
#include "filemanager.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include <stdio.h>
#include <string.h>

static bool sniff_read(void *ctx, uint32_t lba, uint8_t *buf)
{
    return ((BlockDevice *)ctx)->read(buf, lba, 1) == RES_OK;
}

// The block device of a ready drive ("SD", "USB1"), or NULL. The host's and the core's file device finds it by name; the updater's vendor tree (unpatched) has no FileDevice::find, so it brings its own
// (update_u2p/trx_medium_serial.cc, TRX_UPDATER): the volume list below is the one implementation of all three.
#ifdef TRX_UPDATER
BlockDevice *fm_updater_drive_block(const char *drive);
bool fm_updater_drive_mounted(const char *drive);
static BlockDevice *drive_block(const char *drive) { return fm_updater_drive_block(drive); }
#else
static BlockDevice *drive_block(const char *drive)
{
    FileDevice *d = FileDevice::find(drive);
    return d && d->is_ready() ? d->get_block_device() : NULL;
}
#endif

namespace {

// The board's source of the volume list (volist.h): the drives by name, their block devices, the file manager's counter of attaches and detaches of a disk as the stamp of a medium.
class BoardVolSource : public VolSource {
public:
    int drives() override { return SETLOC_DRIVE_COUNT; }
    const char *name(int i) override { return setloc_drive_name(i); }
    bool drive(int i, VolDrive *d) override
    {
        BlockDevice *b = drive_block(setloc_drive_name(i));
        if (!b || (b->status() & (STA_NODISK | STA_NOINIT))) {
            return false;
        }
        d->ready = true;
#ifdef TRX_UPDATER
        d->cacheable = false;                // the updater's own (unpatched) file manager has no counter: the drive is read at every call, into the sniffer's own buffer
        d->stamp = 0;
        d->mounted = fm_updater_drive_mounted(setloc_drive_name(i));      // a GPT stick: the sniffer names no volume, the file manager has one (serial 0)
#else
        FileDevice *fd = FileDevice::find(setloc_drive_name(i));
        d->cacheable = fd != NULL;
        d->stamp = fd ? fd->generation() * 256u + (uint32_t)(b->status() & 0xFF) : 0;
        d->mounted = fd && fd->volume_mounted();
#endif
        return true;
    }
    bool geometry(int i, VolDrive *d) override
    {
        BlockDevice *b = drive_block(setloc_drive_name(i));
        if (!b) {
            return false;
        }
        uint32_t ss = 512, cnt = 0;
        b->ioctl(GET_SECTOR_SIZE, &ss);
        if (b->ioctl(GET_SECTOR_COUNT, &cnt) != RES_OK) {
            cnt = 0;
        }
        d->sector_size = ss;
        d->sectors = cnt;
        d->rd = sniff_read;
        d->ctx = b;
        return true;
    }
    // one lock for the list: made lazily inside a critical section (two first callers at once make one)
    SemaphoreHandle_t mutex()
    {
        if (!m) {
            taskENTER_CRITICAL();
            if (!m) {
                m = xSemaphoreCreateMutex();
            }
            taskEXIT_CRITICAL();
        }
        return m;
    }
    void lock() override { if (SemaphoreHandle_t h = mutex()) { xSemaphoreTake(h, portMAX_DELAY); } }
    void unlock() override { if (SemaphoreHandle_t h = mutex()) { xSemaphoreGive(h); } }
private:
    SemaphoreHandle_t m = NULL;
};

BoardVolSource g_vol_src;
VolList g_vol_list;

}

// D15: the volumes of all drives, in drive order (volist.h: made once per medium, kept until it changes, nothing shared between two callers).
int fm_volumes(SetVolume *v, int max)
{
    return vollist_get(g_vol_list, g_vol_src, v, max);
}

void fm_volumes_forget(void) { vollist_forget(g_vol_list); }

bool fm_medium_serial(const char *name, uint32_t *serial)
{
    SetVolume v[SETLOC_VOLS_MAX];
    const int n = fm_volumes(v, SETLOC_VOLS_MAX);
    for (int i = 0; i < n; i++) {
        if (!strcasecmp(v[i].name, name)) {
            *serial = v[i].serial;
            return true;
        }
    }
    return false;
}

namespace {

class FmSetIo : public SetIo {
public:
    int read(const char *path, char *buf, int max) override
    {
        FileManager *fm = FileManager::getFileManager();
        File *f = NULL;
        FRESULT r = fm->fopen(path, FA_READ, &f);
        if (r == FR_NO_FILE || r == FR_NO_PATH) {
            return -1;
        }
        if (r != FR_OK || !f) {
            return -2;
        }
        uint32_t got = 0;
        r = f->read(buf, (uint32_t)max, &got);
        fm->fclose(f);
        return r == FR_OK ? (int)got : -2;
    }
    int read_at(const char *path, uint32_t off, void *buf, int n) override
    {
        FileManager *fm = FileManager::getFileManager();
        File *f = NULL;
        if (fm->fopen(path, FA_READ, &f) != FR_OK || !f) {
            return -1;
        }
        uint32_t got = 0;
        bool ok = f->seek(off) == FR_OK && f->read(buf, (uint32_t)n, &got) == FR_OK && got == (uint32_t)n;
        fm->fclose(f);
        return ok ? n : -1;
    }
    // A write to /Flash needs the flash drive's lock (flashgate.h, the host's): the host writes its files through hostfs_save; this one is for a card or a stick.
    bool write(const char *dir, const char *name, const void *buf, int len) override
    {
        FileManager *fm = FileManager::getFileManager();
        fm->create_dir(dir);
        uint32_t tr = 0;
        return fm->save_file(true, dir, name, (const uint8_t *)buf, len, &tr) == FR_OK && (int)tr == len;
    }
    bool exists(const char *path) override
    {
        FileInfo info(INFO_SIZE);
        return FileManager::getFileManager()->fstat(path, info) == FR_OK;
    }
    bool remove(const char *path) override { return FileManager::getFileManager()->delete_file(path) == FR_OK; }
    bool rename(const char *from, const char *to) override { return FileManager::getFileManager()->rename(from, to) == FR_OK; }
    bool drive_ready(const char *drive, uint32_t *serial) override { return fm_medium_serial(drive, serial); }
    uint32_t drive_mib(const char *drive) override
    {
        SetVolume v[SETLOC_VOLS_MAX];
        const int n = fm_volumes(v, SETLOC_VOLS_MAX);
        for (int i = 0; i < n; i++) {
            if (!strcasecmp(v[i].name, drive)) {
                return v[i].mib;
            }
        }
        return 0;
    }
    int volumes(SetVolume *v, int max) override { return fm_volumes(v, max); }
    void wait_ms(uint32_t ms) override { vTaskDelay(pdMS_TO_TICKS(ms)); }
};

void (*g_usb_up)(void);
SetWaitUi *g_wait_ui;
bool g_done;

}

// T358 review F4, D5: the secret files of the settings block are private to the host's own code wherever they lie (setloc_secrets.h). Registered at start and again when the medium comes back (their paths are
// the settings block's, which a medium that is not there does not give). What cannot be registered is said in words: the file is then not used by the code that cannot protect it.
#ifdef TRX_UPDATER
void fm_setloc_protect_secrets(void) { }     // the updater serves no FTP, web page or REST and its (unpatched) file manager has no private files
#else
static_assert(FM_PRIVATE_PATH >= SETLOC_PATH_MAX, "a path of the settings block must fit the file manager's list of private files");
static_assert(FM_PRIVATE_MAX >= 3, "the three secret files must fit the list");
void fm_setloc_protect_secrets(void)
{
    const char *bad = "";
    if (setloc_protect_secrets(FileManager::getFileManager(), &bad)) {
        printf("[setloc] %s cannot be kept private (path too long or too many secrets): it is not read and not written\n", bad);
    }
}
#endif

SetIo &fm_setio(void)
{
    static FmSetIo io;
    return io;
}

void fm_setloc_set_usb_up(void (*usb_up)(void)) { g_usb_up = usb_up; setloc_volumes_fn() = fm_volumes; }
void fm_setloc_set_wait_ui(SetWaitUi *ui) { g_wait_ui = ui; }

SetState fm_setloc_ensure(void)
{
    setloc_volumes_fn() = fm_volumes;
    if (g_done) {
        return setloc_state();
    }
    g_done = true;
    const uint32_t t0 = (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
    SetIo &io = fm_setio();
    const SetMedium mc = setloc_start_pointer(io);
    const uint32_t t1 = (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
    if (mc == SETM_FLASH) {
        printf("[setloc] no pointer: settings in the flash (%u ms to find that out)\n", (unsigned)(t1 - t0));
        fm_setloc_protect_secrets();
        return setloc_state();
    }
    if (mc == SETM_USB && g_usb_up) {
        g_usb_up();                          // the stick enumerates only once the USB hardware is up
    }
    SetState st = setloc_start_wait_ui(io, g_wait_ui);
    fm_setloc_protect_secrets();
    printf("[setloc] pointer: %s, serial %08X, settings %s, folder '%s': %s on %s after %u ms\n", setloc_medium_name(mc), (unsigned)setloc_serial(),
           setloc_medium() == SETM_FLASH ? "in the flash" : "on it", setloc_folder(), st == SETS_THERE ? "there" : st == SETS_AMBIGUOUS ? "AMBIGUOUS" : "MISSING",
           setloc_root(mc), (unsigned)((uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS - t0));
    return st;
}

bool fm_setloc_poll(void)
{
    const bool back = setloc_poll(fm_setio());
    if (back) {
        fm_setloc_protect_secrets();
    }
    return back;
}
