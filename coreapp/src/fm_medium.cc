#include "fm_fs.h"
#include "fsif.h"
#include "file_device.h"
#include "mediasniff.h"
#include "mediaui.h"
#include "netdrive.h"
#include "FreeRTOS.h"
#include "task.h"
#include <stdio.h>
#include <string.h>

// May `path` be written: not a place CoreFs refuses (fsif.h) and not on a medium whose block device is write protected (FW file_system.cc:5-17: the file system is writable).
bool fm_path_writable(const char *path)
{
    if (!path || fs_write_refused(path)) {
        return false;
    }
    char name[24];
    const char *s = path[0] == '/' ? path + 1 : path;
    size_t n = strcspn(s, "/");
    if (n == 0 || n >= sizeof(name)) {
        return n == 0 ? false : true;
    }
    memcpy(name, s, n);
    name[n] = 0;
    if (netdrive_find(name, 0)) {
        return !netdrive_read_only(name);        // a network drive is read only until its owner turns writing on (T352 D4)
    }
    FileDevice *d = FileDevice::find(name);
    return !d || !(d->get_block_device()->status() & STA_PROTECT);
}

// The media level of the Library: what the medium is, as the host's File Browser says it (T111 words: size and file system). The sectors that tell are read once per
// medium and ten seconds; a medium that comes or goes is seen at once (ready, sector count).
bool fm_medium_info(const char *name, MediumInfo *out)
{
    NetDriveInfo ni;
    if (netdrive_find(name, &ni)) {                // a network drive (T352): no sectors, the words say what it is and how it stands
        memset(out, 0, sizeof(*out));
        out->ready = !ni.tried || ni.status == 0;
        out->writable = !ni.read_only;
        snprintf(out->size, sizeof(out->size), "network");
        snprintf(out->contents, sizeof(out->contents), "%s share%s", ni.type == 2 ? "SMB" : "NFS", out->ready ? "" : " not reachable");
        return true;
    }
    FileDevice *d = FileDevice::find(name);
    if (!d) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    BlockDevice *b = d->get_block_device();
    out->ready = d->is_ready() && !(b->status() & (STA_NODISK | STA_NOINIT));
    if (!out->ready) {
        snprintf(out->contents, sizeof(out->contents), "no medium");
        return true;
    }
    char probe[40];
    snprintf(probe, sizeof(probe), "/%s/.", name);                 // the flash medium is as writable as CoreFs lets a write through (fsif.h: fs_write_refused), not what its block device reports
    out->writable = !(b->status() & STA_PROTECT) && !fs_write_refused(probe);
    uint32_t ss = 512, cnt = 0;
    b->ioctl(GET_SECTOR_SIZE, &ss);
    if (b->ioctl(GET_SECTOR_COUNT, &cnt) != RES_OK) {
        cnt = 0;
    }
    struct Cache { char name[24]; uint32_t sectors, at; MediumInfo mi; };
    static Cache cache[6];
    uint32_t now = (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
    Cache *c = 0, *free_slot = 0;
    for (int i = 0; i < 6; i++) {
        if (!strcmp(cache[i].name, name)) {
            c = &cache[i];
        } else if (!cache[i].name[0] && !free_slot) {
            free_slot = &cache[i];
        }
    }
    if (c && c->sectors == cnt && now - c->at < 10000) {
        *out = c->mi;
        return true;
    }
    if (!c) {
        c = free_slot ? free_slot : &cache[0];
    }
    MediaSniff sn;
    media_sniff([](void *ctx, uint32_t lba, uint8_t *buf) { return ((BlockDevice *)ctx)->read(buf, lba, 1) == RES_OK; }, b, cnt, ss, &sn);
    ui_size_text(out->size, sizeof(out->size), (uint64_t)cnt * ss);
    ui_fs_text(out->contents, sizeof(out->contents), &sn);
    snprintf(c->name, sizeof(c->name), "%s", name);
    c->sectors = cnt;
    c->at = now;
    c->mi = *out;
    return true;
}
