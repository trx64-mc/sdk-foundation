// T327 D10: F8 > Format flash drive, the board half (flashfmt.h).
#include "flashfmt.h"
#include "mediaglue.h"
#include "file_device.h"
#include "filemanager.h"
#include <stdio.h>

void reformat_flash_disk(void);                        // the base's (host-app/software/filesystem/blockdev_flash.h): detach, format as Gideon's updater does, attach, probe

static void say(char *why, int n, const char *s)
{
    if (why && n > 0) {
        snprintf(why, n, "%s", s);
    }
}

// The host lets go of the internal drive as the format of a medium does (mediaglue.cc op_detach: open files closed, mount points dropped, the volume
// unmounted and its drive slot freed; reformat_flash_disk alone would leave the old volume mounted), then the base writes the new volume and mounts it,
// and the observers hear that /Flash changed. Nothing on the drive is kept.
bool media_reformat_flash(char *why, int whylen)
{
    FileDevice *d = FileDevice::find("Flash");
    if (!d || !d->is_ready()) {
        say(why, whylen, "there is no flash drive");
        return false;
    }
    FileManager::getFileManager()->invalidate(d);
    d->release_volume();
    reformat_flash_disk();
    FileManager::getFileManager()->sendEventToObservers(eNodeUpdated, "/", d->get_name());
    uint64_t b = 0;
    if (!media_free_bytes("Flash", &b)) {
        say(why, whylen, "the flash drive does not answer after the format");
        return false;
    }
    printf("[host] flash drive: formatted, %u KiB free\n", (unsigned)(b >> 10));
    return true;
}
