// T367: a file of a network drive through netdrive.cc itself (the FileManager, the drive, the Share, a fake server), with the calls the FTP server makes (vfs.cc): the end of the file is
// the only place where an upload continues, and a file whose size the server does not tell is not opened for that.
#include "filemanager.h"           // before fake_backend.h, which opens the namespace with the other File
#include "file_device.h"
#include "vfs.h"
#include "netdrive.h"
#include "netlib_board.h"
#include "netshare_board.h"
#include "netshare_posix.h"
#include "fake_backend.h"
#include <stdio.h>

static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static FakeBackend *g_fb;
namespace netshare {
Os *board_os() { return posix_os(); }
Backend *netlib_backend(const Config &) { return g_fb = new FakeBackend; }
void netlib_delete(Backend *b) { delete (FakeBackend *)b; }
}
bool ndcfg_name_ok(const char *) { return true; }
FileDevice *FileDevice::find(const char *) { return 0; }

int main()
{
    Config c; memset(&c, 0, sizeof(c));
    snprintf(c.name, sizeof(c.name), "NAS"); c.type = TYPE_NFS;
    snprintf(c.server, sizeof(c.server), "fake"); snprintf(c.path, sizeof(c.path), "/x");
    c.op_ms = 1500; c.net_ms = 1000; c.block = 65536; c.dir_ttl_ms = 600;
    const char *why = "";
    CHECK(netdrive_add(c, &why));
    g_fb->add_file("/f", 1000);
    vfs_t *v = vfs_openfs();
    CHECK(vfs_chdir(v, "/NAS") == 0);

    vfs_file_t *f = vfs_open(v, "f", "r+b");
    CHECK(f && vfs_size(f) == 1000);
    if (f) {
        CHECK(vfs_seek(f, 400) == 0 && vfs_truncate(f) != 0);       // a share cannot shorten a file
        CHECK(vfs_seek(f, 1001) == 0 && vfs_truncate(f) != 0);      // and beyond the end is a hole, not a cut
        CHECK(vfs_seek(f, 1000) == 0 && vfs_truncate(f) == 0);
        CHECK(vfs_write("abc", 3, 1, f) == 3 && vfs_sync(f) == 0 && vfs_close(f) == 0);
    }
    CHECK(g_fb->fs["/f"].data.size() == 1003);
    f = vfs_open(v, "n", "ab");
    CHECK(f && vfs_size(f) == 0); if (f) CHECK(vfs_close(f) == 0);

    CHECK(vfs_open_elsewhere(v, "f") == 0);
    ::File *x = 0;
    CHECK(FileManager::getFileManager()->fopen("/NAS/f", FA_WRITE, &x) == FR_OK);
    CHECK(vfs_open_elsewhere(v, "F") == 1 && !vfs_open(v, "f", "wb") && g_fb->fs["/f"].data.size() == 1003);
    if (x) FileManager::getFileManager()->fclose(x);
    vfs_closefs(v);
    netdrive_remove("NAS");
    printf("test_netdrive: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
