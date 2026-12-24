/*
 * trx_medium_serial.cc: the updater's one hook into the volume list (T358 D13, D15; tools/patches/gideon-app). coreapp/src/fm_setio.cc builds the list of volumes ("SD", "USB1", "SD/Part2" ...)
 * the host and the cores build too, and asks for the block device of a drive. The host application's patched file_device finds it with FileDevice::find, which this unpatched tree has not;
 * here the root node's children are walked instead. The block device is a private member of FileDevice and the root a private member of FileManager, so this one file is compiled
 * without access control (target-specific flag in the Makefile): it reads, it never writes.
 */
#include "file_device.h"
#include "filemanager.h"
#include <strings.h>

BlockDevice *fm_updater_drive_block(const char *drive)
{
    CachedTreeNode *root = FileManager::getFileManager()->root;
    for (int i = 0; root && i < root->children.get_elements(); i++) {
        CachedTreeNode *n = root->children[i];
        if (n && !strcasecmp(n->get_name(), drive)) {
            FileDevice *d = (FileDevice *)n;
            return d->is_ready() ? d->blk : NULL;
        }
    }
    return NULL;
}
