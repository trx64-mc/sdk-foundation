// T352: a network share as a drive of the FileManager. See netdrive.h.
#include "netdrive.h"
#include "netdrive_cfg.h"
#include "netshare_board.h"
#include "netlib_board.h"
#include "file_system.h"
#include "filemanager.h"
#include "cached_tree_node.h"
#include "pattern.h"
#include "file_device.h"
#include "FreeRTOS.h"
#include "task.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>

using namespace netshare;

namespace {

// ---- time: seconds since 1970 as the FAT date and time the browsers show (UTC: a share has no zone of its own)
void fat_time(uint32_t t, uint16_t *date, uint16_t *time)
{
    if (!t) {
        *date = 0;
        *time = 0;
        return;
    }
    uint32_t days = t / 86400, sec = t % 86400;
    // civil from days (Howard Hinnant)
    int32_t z = (int32_t)days + 719468;
    int32_t era = z / 146097;
    uint32_t doe = (uint32_t)(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int32_t y = (int32_t)yoe + era * 400;
    uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    uint32_t mp = (5 * doy + 2) / 153;
    uint32_t d = doy - (153 * mp + 2) / 5 + 1;
    uint32_t m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) {
        y++;
    }
    if (y < 1980) {
        *date = (1 << 5) | 1;
        *time = 0;
        return;
    }
    *date = (uint16_t)(((y - 1980) << 9) | (m << 5) | d);
    *time = (uint16_t)(((sec / 3600) << 11) | (((sec / 60) % 60) << 5) | ((sec % 60) / 2));
}

FRESULT fr_of(Status s, bool for_dir = false)
{
    switch (s) {
    case ST_OK: return FR_OK;
    case ST_NO_NETWORK:
    case ST_NO_SERVER:
    case ST_LOGIN:
    case ST_NO_SHARE: return FR_NOT_READY;
    case ST_READ_ONLY: return FR_WRITE_PROTECTED;
    case ST_NOT_FOUND: return for_dir ? FR_NO_PATH : FR_NO_FILE;
    case ST_EXISTS: return FR_EXIST;
    case ST_NOT_EMPTY: return FR_DIR_NOT_EMPTY;
    case ST_TIMEOUT: return FR_TIMEOUT;
    case ST_NOMEM: return FR_NO_MEMORY;
    case ST_FULL: return FR_DISK_FULL;
    case ST_NAME: return FR_INVALID_NAME;
    case ST_DENIED: return FR_DENIED;
    default: return FR_DISK_ERR;
    }
}

class NetFs;

class NetFile : public ::File {
    netshare::File *f;
    NetFs *fsys;
    uint64_t pos;
    uint64_t size;
public:
    NetFile(NetFs *fs, netshare::File *nf, bool append);
    FRESULT close(void);
    FRESULT sync(void);
    FRESULT read(void *buffer, uint32_t len, uint32_t *transferred);
    FRESULT write(const void *buffer, uint32_t len, uint32_t *transferred);
    FRESULT seek(uint64_t p) { pos = p; return FR_OK; }
    FRESULT truncate(void) { return pos >= size ? FR_OK : FR_NOT_ENABLED; }       // T367: a share has no call that shortens a file (an upload continues at the end of it, not before)
    uint64_t get_size(void) { return size; }
};

class NetFs : public FileSystem {
    Share *share;
    volatile int refs;
    volatile int last;      // Status of the last failure seen through this file system
    volatile bool tried;
    volatile int lastlist;  // Status of the last folder listing
public:
    NetFs(Share *s) : FileSystem(0), share(s), refs(0), last(ST_OK), tried(false), lastlist(ST_OK) { }
    void note_list(Status s) { lastlist = s; note(s); }
    int last_list() { return lastlist; }
    Share *sh() { return share; }
    int in_use() { return refs; }
    int last_status() { return last; }
    bool was_tried() { return tried; }
    void note(Status s) { tried = true; if (s != ST_OK && s != ST_NOT_FOUND && s != ST_EXISTS) { last = s; } else if (s == ST_OK) { last = ST_OK; } }

    bool is_writable() { return !share->config().read_only; }
    bool is_remote() { return true; }
    void acquire() { taskENTER_CRITICAL(); refs++; taskEXIT_CRITICAL(); }
    void release() { taskENTER_CRITICAL(); refs--; taskEXIT_CRITICAL(); }

    PathStatus_t walk_path(PathInfo &pi);
    FRESULT dir_open(const char *path, Directory **dir);
    FRESULT dir_create(const char *path);
    FRESULT file_open(const char *filename, uint8_t flags, ::File **file);
    FRESULT file_rename(const char *from, const char *to);
    FRESULT file_delete(const char *path);
    FRESULT get_free(uint32_t *e, uint32_t *cs);
    FRESULT sync() { return FR_OK; }
    bool needs_sorting() { return true; }
};

void fill_info(NetFs *fs, FileInfo *inf, const Entry &e)
{
    inf->fs = fs;
    inf->cluster = 0;
    inf->size = e.dir ? 0 : e.size;
    fat_time(e.mtime, &inf->date, &inf->time);
    inf->attrib = (e.dir ? AM_DIR : 0) | (fs->is_writable() ? 0 : AM_RDO);
    inf->name_format = NAME_FORMAT_DIRECT;
    inf->extension[0] = 0;
    if (inf->lfsize) {
        snprintf(inf->lfname, inf->lfsize, "%s", e.name);
    }
    if (!e.dir) {
        get_extension(inf->lfname, inf->extension, true);
    }
}

class NetDir : public Directory {
    NetFs *fs;
    DirList *list;
    int idx;
public:
    NetDir(NetFs *f, DirList *l) : fs(f), list(l), idx(0) { }
    ~NetDir() { delete list; }
    FRESULT get_entry(FileInfo &info)
    {
        Entry e;
        if (!list->get(idx, &e)) {
            return FR_NO_FILE;
        }
        idx++;
        fill_info(fs, &info, e);
        return FR_OK;
    }
};

PathStatus_t NetFs::walk_path(PathInfo &pi)
{
    pi.enterFileSystem(this);
    while (pi.hasMore()) {
        const char *want = pi.workPath.getElement(pi.index);
        const char *dirpath = pi.getPathFromLastFS();        // the folder that holds it (the components before the index)
        char full[520];
        snprintf(full, sizeof(full), "%s/%s", dirpath, want);
        Entry e;
        bool found = false;
        Attr a;
        Status st = share->stat(full, &a);
        if (st == ST_OK) {
            snprintf(e.name, sizeof(e.name), "%s", want);
            e.dir = a.dir;
            e.size = a.size;
            e.mtime = a.mtime;
            found = true;
        } else if (st == ST_NOT_FOUND) {
            // the name may differ in case (FAT does not care, a NAS does)
            DirList *l = 0;
            Status ls = share->list_all(dirpath, &l);
            note(ls);
            if (ls == ST_OK) {
                for (int i = 0; i < l->count() && !found; i++) {
                    Entry c;
                    if (l->get(i, &c) && !strcasecmp(c.name, want)) {
                        e = c;
                        found = true;
                    }
                }
                delete l;
            } else {
                st = ls;
            }
        }
        if (!found) {
            note(st);
            pi.index++;
            if (st != ST_OK && st != ST_NOT_FOUND) {
                return e_DirNotFound;           // the server is the problem, not the name: the caller asks last_status() for words
            }
            return pi.hasMore() ? e_DirNotFound : e_EntryNotFound;
        }
        note(ST_OK);
        pi.replace(e.name);
        pi.index++;
        FileInfo *ninf = pi.getNewInfoPointer();
        fill_info(this, ninf, e);
        if (!e.dir) {
            return pi.hasMore() ? e_TerminatedOnFile : e_EntryFound;
        }
    }
    return e_EntryFound;
}

FRESULT NetFs::dir_open(const char *path, Directory **dir)
{
    DirList *l = 0;
    Status st = share->list_all(path ? path : "/", &l);
    note_list(st);
    if (st != ST_OK) {
        return fr_of(st, true);
    }
    *dir = new NetDir(this, l);
    return FR_OK;
}

FRESULT NetFs::dir_create(const char *path)
{
    Status st = share->mkdir(path);
    note(st);
    return fr_of(st, true);
}

FRESULT NetFs::file_open(const char *filename, uint8_t flags, ::File **file)
{
    bool create = (flags & (FA_CREATE_NEW | FA_CREATE_ALWAYS | FA_OPEN_ALWAYS)) != 0;
    bool trunc = (flags & FA_CREATE_ALWAYS) != 0;
    bool write = (flags & (FA_WRITE | FA_ANY_WRITE_FLAG | FA_OPEN_ALWAYS)) != 0 || create || trunc;      // F7: create and truncate are writes whatever flag comes with them
    bool append = (flags & 0x20) != 0 && (flags & FA_OPEN_ALWAYS);
    netshare::File *nf = 0;
    Status st = share->open(filename, write, create, trunc, &nf);
    note(st);
    if (st != ST_OK) {
        return fr_of(st);
    }
    *file = new NetFile(this, nf, append);
    return FR_OK;
}

FRESULT NetFs::file_rename(const char *from, const char *to)
{
    Status st = share->rename(from, to);
    note(st);
    return fr_of(st);
}

FRESULT NetFs::file_delete(const char *path)
{
    Status st = share->remove(path);
    note(st);
    return fr_of(st);
}

FRESULT NetFs::get_free(uint32_t *e, uint32_t *cs)
{
    uint64_t total = 0, avail = 0;
    Status st = share->statfs(&total, &avail);
    note(st);
    if (st != ST_OK) {
        return fr_of(st);
    }
    *cs = 4096;
    uint64_t n = avail / 4096;
    *e = n > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)n;
    return FR_OK;
}

NetFile::NetFile(NetFs *fs, netshare::File *nf, bool append) : ::File(fs), f(nf), fsys(fs), pos(0), size(nf->size())
{
    fs->acquire();          // the drive outlives its open files
    if (append) {
        pos = size;
    }
}

FRESULT NetFile::read(void *buffer, uint32_t len, uint32_t *transferred)
{
    uint32_t got = 0;
    Status st = f->read(pos, buffer, len, &got);
    fsys->note(st);
    pos += got;
    *transferred = got;
    return fr_of(st);
}

FRESULT NetFile::write(const void *buffer, uint32_t len, uint32_t *transferred)
{
    Status st = f->write(pos, buffer, len);
    fsys->note(st);
    if (st != ST_OK) {
        *transferred = 0;
        return fr_of(st);
    }
    pos += len;
    if (pos > size) {
        size = pos;
    }
    *transferred = len;
    return FR_OK;
}

FRESULT NetFile::sync(void)
{
    Status st = f->sync();
    fsys->note(st);
    return fr_of(st);
}

FRESULT NetFile::close(void)
{
    Status st = f->close();
    fsys->note(st);
    NetFs *fs = fsys;
    delete this;
    fs->release();
    return fr_of(st);
}

// ---- the drive as a root entry

class NetNode : public CachedTreeNode {
    NetFs *fs;
public:
    NetNode(const char *name, NetFs *f) : CachedTreeNode(NULL, name), fs(f)
    {
        info.fs = f;
        info.cluster = 0;
        info.attrib = AM_DIR;
        info.name_format = NAME_FORMAT_DIRECT;
    }
    ~NetNode() { }
    bool is_ready(void) { return true; }          // the error, if any, comes with the first folder (and says what to do)
    int probe(void) { return 1; }
    void get_display_string(char *buffer, int width)
    {
        const char *state = !fs->was_tried() ? "Idle" : (fs->last_status() == ST_OK ? "Ready" : "Offline");
        sprintf(buffer, "%8s%#s \e\x0d%s", get_name(), width - 18, fs->sh()->config().type == TYPE_SMB ? "Network drive (SMB)" : "Network drive (NFS)", state);
    }
    NetFs *netfs() { return fs; }
};

struct Drive {
    bool used;
    Config cfg;
    Backend *be;
    Share *share;
    NetFs *fs;
    NetNode *node;
};

Drive g_drives[NETDRIVE_MAX];

// A back end that loads netdrives.u2a when it connects (coreapp/src/netlib_board.cc); nothing is loaded here.
Backend *make_backend(const Config &cfg, const char **why)
{
    if (cfg.type != TYPE_NFS && cfg.type != TYPE_SMB) {
        *why = "Unknown kind of network drive";
        return 0;
    }
    return netlib_backend(cfg);
}

void free_backend(Backend *b) { netlib_delete(b); }

Drive *find_drive(const char *name)
{
    for (int i = 0; i < NETDRIVE_MAX; i++) {
        if (g_drives[i].used && !strcasecmp(g_drives[i].cfg.name, name)) {
            return &g_drives[i];
        }
    }
    return 0;
}

}   // namespace

bool netdrive_name_ok(const char *name, const char **why)
{
    if (!ndcfg_name_ok(name) || strlen(name) >= sizeof(((Config *)0)->name)) {
        *why = "A network drive needs another name: not SD, Flash, Temp, USB, and no slash, colon or wildcard";
        return false;
    }
    if (find_drive(name) || FileDevice::find(name)) {
        *why = "This name is taken by another drive";
        return false;
    }
    return true;
}

bool netdrive_add(const Config &cfg, const char **why)
{
    static const char *dummy;
    if (!why) {
        why = &dummy;
    }
    *why = "";
    if (!netdrive_name_ok(cfg.name, why)) {
        return false;
    }
    Drive *d = 0;
    for (int i = 0; i < NETDRIVE_MAX && !d; i++) {
        if (!g_drives[i].used) {
            d = &g_drives[i];
        }
    }
    if (!d) {
        *why = "Too many network drives";
        return false;
    }
    Backend *be = make_backend(cfg, why);
    if (!be) {
        if (!(*why)[0]) {
            *why = "Out of memory";
        }
        return false;
    }
    Share *sh = new Share(be, board_os(), cfg);
    sh->adopt(free_backend);       // the Share owns it from here: it goes with the worker, never before
    NetFs *fs = new NetFs(sh);
    NetNode *node = new NetNode(cfg.name, fs);
    d->cfg = cfg;
    d->be = be;
    d->share = sh;
    d->fs = fs;
    d->node = node;
    d->used = true;
    FileManager::getFileManager()->add_root_entry(node);
    return true;
}

void netdrive_remove(const char *name)
{
    Drive *d = find_drive(name);
    if (!d) {
        return;
    }
    d->share->shutdown();       // F10: every call of this drive fails at once from here on, so the invalidation below (it closes the open files under the FileManager's lock) does not wait for a dead server
    FileManager::getFileManager()->remove_root_entry(d->node);      // invalidates open files and mounts, then the node is out of the tree
    d->used = false;
    // a task that is in a call of this drive (the lock was off) or a file that is still open holds it: wait, at most 15 s
    for (int i = 0; i < 150 && d->fs->in_use() > 0; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (d->fs->in_use() > 0) {
        printf("[NET] drive '%s' still in use: left standing\n", d->cfg.name);
        memset(&d->cfg, 0, sizeof(d->cfg));
        d->cfg.name[0] = 0;
        return;                 // leaked on purpose: freeing it under a running call is worse
    }
    delete d->node;             // also deletes nothing of the file system: the node does not own it
    delete d->fs;
    delete d->share;            // stops the worker, then the back end goes (or later, by the worker itself, when it is stuck in the back end)
    memset(&d->cfg, 0, sizeof(d->cfg));
    d->be = 0;
    d->share = 0;
    d->fs = 0;
    d->node = 0;
}

int netdrive_count()
{
    int n = 0;
    for (int i = 0; i < NETDRIVE_MAX; i++) {
        n += g_drives[i].used ? 1 : 0;
    }
    return n;
}

static void info_of(Drive *d, NetDriveInfo *o)
{
    memset(o, 0, sizeof(*o));
    snprintf(o->name, sizeof(o->name), "%s", d->cfg.name);
    o->type = d->cfg.type;
    o->read_only = d->cfg.read_only;
    o->tried = d->fs->was_tried();
    o->status = d->fs->last_status();
}

bool netdrive_info(int i, NetDriveInfo *out)
{
    int n = 0;
    for (int k = 0; k < NETDRIVE_MAX; k++) {
        if (g_drives[k].used && n++ == i) {
            info_of(&g_drives[k], out);
            return true;
        }
    }
    return false;
}

bool netdrive_find(const char *name, NetDriveInfo *out)
{
    Drive *d = find_drive(name);
    if (!d) {
        return false;
    }
    if (out) {
        info_of(d, out);
    }
    return true;
}

Status netdrive_test(const Config &cfg)
{
    const char *why = "";
    Backend *be = make_backend(cfg, &why);
    if (!be) {
        return ST_NOMEM;
    }
    Share *sh = new Share(be, board_os(), cfg);
    sh->adopt(free_backend);
    Status st = sh->connect();
    delete sh;                  // a worker that is still in the back end (a name server that answers late) finishes first and then frees the back end and gives the library back
    return st;
}

void netdrive_note_test(const char *name, int status)
{
    Drive *d = find_drive(name);
    if (d) {
        d->fs->note((Status)status);
    }
}

void netdrive_refresh(const char *name)
{
    Drive *d = find_drive(name);
    if (d) {
        d->share->drop_cache();
    }
}

bool netdrive_read_only(const char *name)
{
    Drive *d = find_drive(name);
    return d && d->cfg.read_only;
}

bool netdrive_config(const char *name, Config *out)
{
    Drive *d = find_drive(name);
    if (!d) {
        return false;
    }
    *out = d->cfg;
    return true;
}

void netdrive_connect(const char *name)
{
    Drive *d = find_drive(name);
    if (!d) {
        return;
    }
    d->fs->acquire();
    Status st = d->share->connect();
    d->fs->note(st);
    printf("[NET] drive '%s': %s\n", name, st == ST_OK ? "connected" : status_text(st));   // never the address or the user
    d->fs->release();
}

const char *netdrive_status_text(const char *name)
{
    Drive *d = find_drive(name);
    if (!d || !d->fs->was_tried() || d->fs->last_status() == ST_OK) {
        return "";
    }
    return status_text((Status)d->fs->last_status());
}

bool netdrive_why(const char *path, bool write, char *out, int n)
{
    out[0] = 0;
    char nm[24];
    const char *s = path && path[0] == '/' ? path + 1 : "";
    size_t l = strcspn(s, "/");
    Drive *d = 0;
    if (l && l < sizeof(nm)) {
        memcpy(nm, s, l);
        nm[l] = 0;
        d = find_drive(nm);
    }
    if (!d) {
        return false;
    }
    if (write && d->cfg.read_only) {
        snprintf(out, (size_t)n, "%s is read only: set read and write in F8 tab 5.", nm);
    } else if (d->fs->was_tried() && d->fs->last_status() != ST_OK) {
        snprintf(out, (size_t)n, "%s: %s", nm, status_text(d->fs->last_status()));
    }
    return out[0] != 0;
}

const char *netdrive_list_error(const char *name)
{
    Drive *d = find_drive(name);
    return !d ? "" : d->fs->last_list() == ST_OK ? "This folder cannot be listed" : status_text((Status)d->fs->last_list());
}
