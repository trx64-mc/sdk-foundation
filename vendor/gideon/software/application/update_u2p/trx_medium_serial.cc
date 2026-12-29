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

// The file manager has the drive's root mounted as one volume, whatever its boot sector looks like (the host's FileDevice::volume_mounted).
bool fm_updater_drive_mounted(const char *drive)
{
    CachedTreeNode *root = FileManager::getFileManager()->root;
    for (int i = 0; root && i < root->children.get_elements(); i++) {
        CachedTreeNode *n = root->children[i];
        if (n && !strcasecmp(n->get_name(), drive)) {
            FileDevice *d = (FileDevice *)n;
            return d->is_ready() && d->initialized && d->info.fs != NULL;
        }
    }
    return false;
}

// T351 D13: the name the medium gives itself ("SanDisk Ultra"), cut to n - 1; "" when there is none.
void fm_updater_drive_label(const char *drive, char *out, int n)
{
    out[0] = 0;
    CachedTreeNode *root = FileManager::getFileManager()->root;
    for (int i = 0; root && i < root->children.get_elements(); i++) {
        CachedTreeNode *c = root->children[i];
        if (c && !strcasecmp(c->get_name(), drive)) {
            const char *d = ((FileDevice *)c)->display_name;
            int k = 0;
            for (; d && *d && k < n - 1; d++) {
                if (*d != ' ' || (k > 0 && out[k - 1] != ' ')) {      // vendor and product are padded with spaces: one between the words is enough
                    out[k++] = *d;
                }
            }
            while (k > 0 && out[k - 1] == ' ') {
                k--;
            }
            out[k] = 0;
        }
    }
}
