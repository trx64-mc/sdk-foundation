#include "hostfs.h"
#include "cfgswap.h"
#include "hostpage.h"
#include "setloc.h"
#include "discover.h"
#include "filemanager.h"
#include "file_info.h"
#include "indexed_list.h"
#include "path.h"
#include "descrec.h"
#include "flashgate.h"
#include "guardnote.h"
#include "netdrive.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>

// The entries of `path`, folders first, then the files (only_bundles: only *.cor and *.cfw files); put(ctx, i, entry) for each of the first `max`. Returns how
// many were put, -1 when the folder cannot be read; *total (when not NULL) = every entry that matches. hostfs_list_n and the CmFs listing (T319: it needs the date) share it.
// files_end (hostfs_list_files): no folders, only the files whose names end in it (case ignored; "" = every file).
typedef void (*ListPut)(void *ctx, int i, FileInfo *f, bool dir);
static bool name_ends(const char *name, const char *end)
{
    size_t n = strlen(name), e = strlen(end);
    return n >= e && !strcasecmp(name + n - e, end);
}
// *cut: the folder could not be read to its end and what is put is what was read before (nothing read at all: -1). A caller that decides something by an entry that is missing has to ask for it.
static uint32_t (*g_list_ms)(void);
void hostfs_set_clock(uint32_t (*ms)(void)) { g_list_ms = ms; }

static int list_infos(const char *path, int max, bool only_bundles, int *total, ListPut put, void *ctx, const char *files_end = 0, bool *cut = 0)
{
    const uint32_t t0 = g_list_ms ? g_list_ms() : 0;
    Path p;
    p.cd(path);
    IndexedList<FileInfo *> infos(16, NULL);
    FileManager *fm = FileManager :: getFileManager();
    const bool part = fm->get_directory(&p, infos, NULL) != FR_OK;
    if (cut) {
        *cut = part;
    }
    if (part && !infos.get_elements()) {
        return -1;
    }
    int n = 0, all = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < infos.get_elements(); i++) {
            FileInfo *f = infos[i];
            bool dir = (f->attrib & AM_DIR) != 0;
            if ((pass == 0) != dir) {
                continue;
            }
            if (!dir && only_bundles && !discover_is_bundle(f->lfname)) {
                continue;
            }
            if (files_end && (dir || !name_ends(f->lfname, files_end))) {
                continue;
            }
            all++;
            if (n >= max) {
                continue;
            }
            put(ctx, n, f, dir);
            n++;
        }
    }
    const size_t pl = strlen(path);
    // the listing of a cores folder (setloc.h names the layouts) is timed
    const char *rest = pl > 1 ? path + 1 + setloc_volume_len(path + 1) : "";
    const int at = setloc_cores_prefix(rest);
    if (g_list_ms && at >= 0 && !rest[at + 6]) {
        printf("[host] listing %s: %d entries, %u ms\n", path, infos.get_elements(), (unsigned)(g_list_ms() - t0));
    }
    for (int i = 0; i < infos.get_elements(); i++) {
        delete infos[i];
    }
    if (total) {
        *total = all;
    }
    return n;
}

namespace {
void page_visit(void *c, FileInfo &f)
{
    const bool dir = (f.attrib & AM_DIR) != 0;
    const uint32_t m = ((uint32_t)f.date << 16) | f.time;            // as hostfs_stat
    hostpage_add((HostPage *)c, f.lfname, dir, f.size, dir ? 0 : (m ? m : 1));
}
}

static int page_of(const char *path, const char *after, bool after_dir, HostPageEntry *out, int n, int *total, bool all)
{
    Path p;
    p.cd(path);
    HostPage x = { after ? after : "", after_dir, out, n, 0, 0 };
    const bool part = FileManager::getFileManager()->walk_directory(&p, page_visit, &x, all) != FR_OK;
    if (total) {
        *total = x.total;
    }
    return part ? -1 - x.got : x.got;
}
int hostfs_page(const char *path, const char *after, bool after_dir, HostPageEntry *out, int n, int *total) { return page_of(path, after, after_dir, out, n, total, false); }
int hostfs_page_all(const char *path, const char *after, bool after_dir, HostPageEntry *out, int n, int *total) { return page_of(path, after, after_dir, out, n, total, true); }

bool hostfs_hold(const char *const *paths, int n)
{
    FileManager *fm = FileManager::getFileManager();
    bool ok = fm->hold_paths(paths, n);                       // first the hold, then the look: nobody opens a file for writing in between
    for (int i = 0; ok && i < n; i++) {
        char p[SETLOC_PATH_MAX + 2];
        snprintf(p, sizeof(p), "%s/", paths[i]);
        ok = fm->count_open_writes(p) == 0;
    }
    if (!ok) {
        fm->hold_paths(0, 0);
    }
    return ok;
}

static HostfsWhy g_why;
void hostfs_set_why(HostfsWhy f) { g_why = f; }
void hostfs_why(const char *path, char *out, int n)
{
    char drive[32];
    snprintf(drive, sizeof(drive), "%s", path + (path[0] == '/'));
    char *sl = strchr(drive, '/');
    if (sl) {
        *sl = 0;
    }
    const char *w = g_why && drive[0] ? g_why(drive) : "";
    snprintf(out, (size_t)n, "%s", w && w[0] ? w : "This folder cannot be read: check the card, stick or cable");
}

static void put_host(void *ctx, int i, FileInfo *f, bool dir)
{
    HostDirEntry &e = ((HostDirEntry *)ctx)[i];
    strncpy(e.name, f->lfname, sizeof(e.name) - 1);
    e.name[sizeof(e.name) - 1] = 0;
    e.cut = strlen(f->lfname) >= sizeof(e.name);
    e.dir = dir;
    e.size = f->size32();   // saturated: a file of 4 GiB or more reads as 0xFFFFFFFF, never as a small wrapped size
    e.size64 = f->size;     // the real size, for the File Browser's size column
}

// T358 D15: the media of the root listing as volumes. A drive that is one volume stays as it is; one with several partitions is replaced by "SD/Part2" for each usable one; a drive with none is dropped. Other entries
// (the flash, the network drives) stay. `out` holds n entries of the listing and has room for max.
template <class E> static int expand_media(E *out, int n, int max)
{
    E *orig = (E *)malloc((size_t)(n > 0 ? n : 1) * sizeof(E));
    if (!orig) {
        return n;
    }
    memcpy(orig, out, (size_t)n * sizeof(E));
    int k = 0;
    for (int i = 0; i < n; i++) {
        char v[4][SETLOC_VOL_MAX];
        const int nv = orig[i].dir ? setloc_root_volumes(orig[i].name, v, 4) : -1;
        if (nv < 0) {
            if (k < max) { out[k++] = orig[i]; }
            continue;
        }
        for (int j = 0; j < nv && k < max; j++) {
            out[k] = orig[i];
            snprintf(out[k].name, sizeof(out[k].name), "%s", v[j]);
            k++;
        }
    }
    free(orig);
    return k;
}

int hostfs_media(HostDirEntry *out, int max)
{
    int n = hostfs_list_n("/", out, max, false, NULL);
    return n > 0 ? expand_media(out, n, max) : n;
}

int hostfs_list(const char *path, HostDirEntry *out, int max, bool only_bundles) { return hostfs_list_n(path, out, max, only_bundles, NULL); }

int hostfs_list_n(const char *path, HostDirEntry *out, int max, bool only_bundles, int *total, bool *cut)
{
    return list_infos(path, max, only_bundles, total, put_host, out, 0, cut);
}

namespace {
struct Visit {
    void (*put)(void *ctx, const RcFile &f);
    void *ctx;
};
void put_visit(void *c, int, FileInfo *f, bool dir)
{
    Visit &v = *(Visit *)c;
    RcFile e;
    memset(&e, 0, sizeof(e));
    if (strlen(f->lfname) >= sizeof(e.name)) {
        return;                                              // a name that does not fit is no core's and no core folder's
    }
    snprintf(e.name, sizeof(e.name), "%s", f->lfname);
    e.dir = dir;
    e.size = f->size;
    const uint32_t m = ((uint32_t)f->date << 16) | f->time;  // as hostfs_stat
    e.mtime = dir ? 0 : (m ? m : 1);
    v.put(v.ctx, e);
}
}  // namespace

int hostfs_visit(const char *path, void (*put)(void *ctx, const RcFile &f), void *ctx)
{
    Visit v = { put, ctx };
    bool cut = false;
    const int n = list_infos(path, 0x7fffffff, false, NULL, put_visit, &v, 0, &cut);
    return n < 0 ? -1 : cut ? -2 : 0;
}

int hostfs_list_files(const char *path, HostDirEntry *out, int max, const char *suffix)
{
    return list_infos(path, max, false, NULL, put_host, out, suffix ? suffix : "");
}

// T358 review F4: a secret file (netdrives.pw, tls.sessions: registered with the file manager by fm_setloc_protect_secrets) is opened only the host's own way; every other caller of the file manager is refused it.
// T360 D17: ui.token is read by everybody and written only this way (FileManager::is_own_path: both kinds)
static FRESULT open_any(FileManager *fm, const char *path, uint8_t flags, File **f)
{
    return fm->is_own_path(path) ? fm->fopen_private(path, flags, f) : fm->fopen(path, flags, f);
}

int hostfs_load(const char *path, char *buf, int max)
{
    FileManager *fm = FileManager :: getFileManager();
    File *f = NULL;
    if (open_any(fm, path, FA_READ, &f) != FR_OK || !f) {
        return -1;
    }
    uint32_t got = 0;
    FRESULT r = f->read(buf, max, &got);
    fm->fclose(f);
    return (r == FR_OK) ? (int)got : -1;
}

int hostfs_load_sure(const char *path, char *buf, int max)
{
    const int n = hostfs_load(path, buf, max);
    return n >= 0 ? n : cfgswap_absent(hostfs_fo(), path) ? -1 : -2;
}

// T327 review 2, finding 2: a save to /Flash takes the drive's lock first (flashgate.h); refused while another task holds it, the caller's failure path says so
static bool save_now(const char *dir, const char *name, const void *buf, int len)
{
    uint32_t tr = 0;
    FileManager *fm = FileManager :: getFileManager();
    char full[200];
    snprintf(full, sizeof(full), "%s/%s", dir, name);
    FRESULT r;
    if (fm->is_own_path(full)) {                        // F4: save_file opens by the ordinary call, which refuses a secret
        File *pf = NULL;
        r = fm->fopen_private(full, FA_WRITE | FA_CREATE_ALWAYS, &pf);
        if (r == FR_OK && pf) {
            r = pf->write(buf, (uint32_t)len, &tr);
            const FRESULT cr = fm->fclose(pf);
            r = r == FR_OK ? cr : r;
        } else if (r == FR_OK) {
            r = FR_DENIED;
        }
    } else {
        r = fm->save_file(true, dir, name, (const uint8_t *)buf, len, &tr);
    }
    if (r != FR_OK || (int)tr != len) {
        return false;
    }
    // read back: a write the medium did not keep (a flash sector not erased before it was programmed) is a failed save, not a file that
    // differs silently from what the menu shows
    char path[200];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    File *f = NULL;
    if (open_any(fm, path, FA_READ, &f) != FR_OK || !f) {
        return false;
    }
    bool same = true;
    uint8_t chunk[256];
    const uint8_t *want = (const uint8_t *)buf;
    for (int off = 0; same && off < len; off += (int)sizeof(chunk)) {
        uint32_t n = len - off < (int)sizeof(chunk) ? (uint32_t)(len - off) : (uint32_t)sizeof(chunk), got = 0;
        same = f->read(chunk, n, &got) == FR_OK && got == n && !memcmp(chunk, want + off, n);
    }
    fm->fclose(f);
    return same;
}

bool hostfs_save(const char *dir, const char *name, const void *buf, int len)
{
    char path[200];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    bool held;
    if (!flashgate_enter(path, &held)) {
        return false;
    }
    const bool ok = save_now(dir, name, buf, len);
    if (held) {
        fdrive_give();
    }
    return ok;
}

bool fh_board_cache_save(const char *path, const void *buf, uint32_t len, uint32_t reserve);   // flashhealth_board.cc

bool hostfs_save_cache(const char *dir, const char *name, const void *buf, int len, int reserve)
{
    char path[200];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (!flashgate_on_flash(path)) {
        return hostfs_save(dir, name, buf, len);
    }
    bool held;
    if (len < 0 || reserve < 0 || !flashgate_enter(path, &held)) {
        return false;
    }
    const bool ok = fh_board_cache_save(path, buf, (uint32_t)len, (uint32_t)reserve);
    if (held) {
        fdrive_give();
    }
    return ok;
}

namespace {
// The settings block's own safe write of the pointer (setloc_write_pointer: settings.new, read back, renamed) over the host's flash writers: each takes the flash drive's lock itself (flashgate.h).
class HostPtrIo : public SetIo {
public:
    int read(const char *path, char *buf, int max) override
    {
        FileManager *fm = FileManager :: getFileManager();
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
        FileManager *fm = FileManager :: getFileManager();
        File *f = NULL;
        if (fm->fopen(path, FA_READ, &f) != FR_OK || !f) {
            return -1;
        }
        uint32_t got = 0;
        const bool ok = f->seek(off) == FR_OK && f->read(buf, (uint32_t)n, &got) == FR_OK && got == (uint32_t)n;
        fm->fclose(f);
        return ok ? n : -1;
    }
    bool write(const char *dir, const char *name, const void *buf, int len) override { return hostfs_save(dir, name, buf, len); }
    bool exists(const char *path) override { return hostfs_exists(path); }
    bool remove(const char *path) override { return hostfs_fo()->remove(path); }
    bool rename(const char *from, const char *to) override { return hostfs_fo()->rename(from, to); }
};
}

SetIo &hostfs_setio(void)
{
    static HostPtrIo io;
    return io;
}

// T358 review F5: `text` is the pointer's lines (setloc_format_pointer); the block adds its check line and writes it new, reads it back and renames it
bool hostfs_pointer_save(const char *text, int n)
{
    return setloc_write_pointer(hostfs_setio(), text, n);
}

void hostcfg_set_write_gate(bool (*take)(void), void (*give)(void));   // coreapp/src/hostcfg.h (not included: it pulls the whole config component)

// host.cfg's write (hostcfg.h's gate) is a write to /Flash like the others
static bool cfg_gate_take(void)
{
    bool held;
    return flashgate_enter(setloc_cpath(SETF_HOST_CFG), &held);   // the lock is held when this says yes; cfg_gate_give gives it
}
static void cfg_gate_give(void) { fdrive_give(); }

void hostfs_install_flash_gate(void) { hostcfg_set_write_gate(cfg_gate_take, cfg_gate_give); }

bool hostfs_exists(const char *path)
{
    FileInfo info(INFO_SIZE);
    return FileManager :: getFileManager()->fstat(path, info) == FR_OK;
}

bool hostfs_stat(const char *path, uint32_t *size, uint32_t *mtime)
{
    FileInfo info(INFO_SIZE);
    if (FileManager :: getFileManager()->fstat(path, info) != FR_OK || (info.attrib & AM_DIR)) {
        return false;
    }
    *size = info.size32();
    uint32_t m = ((uint32_t)info.date << 16) | info.time;
    *mtime = m ? m : 1;
    return true;
}

FileSource::FileSource(const char *path) : file(0), sz(0)
{
    FileManager *fm = FileManager :: getFileManager();
    File *f = NULL;
    if (fm->fopen(path, FA_READ, &f) == FR_OK && f) {
        file = f;
        sz = f->get_size32();   // saturated, see the listing above
    }
}

FileSource::~FileSource()
{
    if (file) {
        FileManager :: getFileManager()->fclose((File *)file);
    }
}

bool FileSource::read(uint32_t off, void *buf, uint32_t len)
{
    File *f = (File *)file;
    if (!f || off > sz || len > sz - off) {
        return false;
    }
    uint8_t *p = (uint8_t *)buf;
    while (len) {
        uint32_t n = (len > 32768) ? 32768 : len, got = 0;
        if (f->seek(off) != FR_OK || f->read(p, n, &got) != FR_OK || got != n) {
            return false;
        }
        off += n; p += n; len -= n;
    }
    return true;
}

File *fh_board_open_slot(const char *path, uint32_t len, uint32_t at);   // flashhealth_board.cc

// ---- T139: FoFs over the FileManager --------------------------------------------------------------------------------------------
namespace {
struct FoHandle {
    File *f;
    bool w;
    char root[26];                                          // "/<medium>": a network drive that fails in the middle of a copy is named from here
};

class HostFo : public FoFs {
    static FileManager *fm() { return FileManager :: getFileManager(); }
    char why_[128], said_[128];
    bool failed(const char *path, bool write)               // a refused or failed operation: say it if a network drive did it (the clean-up after a failed copy must not wipe it)
    {
        char t[128];
        if (netdrive_why(path, write, t, sizeof(t))) {
            snprintf(why_, sizeof(why_), "%s", t);
        }
        return false;
    }
public:
    const char *refuse_why()                                // taken once: the next failure starts clean
    {
        snprintf(said_, sizeof(said_), "%s", why_);
        why_[0] = 0;
        return said_[0] ? said_ : 0;
    }
    bool stat(const char *path, FoStat *st)
    {
        FileInfo info(INFO_SIZE);
        const bool priv = fm()->is_own_path(path);          // F4: a secret file is the host's own: seen only this way
        if ((priv ? fm()->fstat_private(path, info) : fm()->fstat(path, info)) != FR_OK) {
            return false;
        }
        st->dir = (info.attrib & AM_DIR) != 0;
        st->size = info.size;
        st->mtime = ((uint32_t)info.date << 16) | info.time;
        return true;
    }
    int dir_entries(const char *path)
    {
        HostPageEntry e;
        int total = 0;
        // T393: the hidden and the private files count: a folder that holds only those is not empty. A folder read in part says nothing about what is not in it (cfgswap_absent, a delete, a move)
        return hostfs_page_all(path, "", true, &e, 1, &total) < 0 ? -1 : total;
    }
    bool free_bytes(const char *path, uint64_t *bytes)
    {
        Path p;
        p.cd(path);
        uint32_t clusters = 0, cs = 0;
        if (fm()->get_free(&p, clusters, cs) != FR_OK) {
            return false;
        }
        *bytes = (uint64_t)clusters * cs;
        return true;
    }
    uint64_t max_file(const char *path)
    {
        SetVolume v[SETLOC_VOLS_MAX];
        const int n = setloc_volumes_fn() ? setloc_volumes_fn()(v, SETLOC_VOLS_MAX) : 0, l = setloc_volume_len(path + 1);
        for (int i = 0; i < n; i++) {
            if ((int)strlen(v[i].name) == l && !strncasecmp(v[i].name, path + 1, (size_t)l) && v[i].fat) {
                return 0xFFFFFFFFu;
            }
        }
        return ~(uint64_t)0;
    }
    bool same_volume(const char *a, const char *b)
    {
        const int la = setloc_volume_len(a + 1), lb = setloc_volume_len(b + 1);
        return la == lb && !strncasecmp(a, b, (size_t)la + 1);       // the volume: "SD", or "SD/Part2" on a card with several (T358 D15): a rename does not go from one partition to another
    }
    void *handle(File *f, bool w, const char *path)
    {
        FoHandle *h = new FoHandle;
        h->f = f;
        h->w = w;
        size_t l = strcspn(path + 1, "/");                      // by hand: the board's printf has no "%.*s" (it reads the length as the string's address)
        l = l < sizeof(h->root) - 2 ? l : sizeof(h->root) - 2;
        h->root[0] = '/';
        memcpy(h->root + 1, path + 1, l);
        h->root[l + 1] = 0;
        return h;
    }
    void *open_read(const char *path)
    {
        File *f = NULL;
        if (open_any(fm(), path, FA_READ, &f) != FR_OK || !f) {
            failed(path, false);
            return 0;
        }
        return handle(f, false, path);
    }
    void *open_write(const char *path)
    {
        File *f = NULL;
        const uint8_t fl = FA_WRITE | FA_CREATE_ALWAYS;     // T360: one writer per file: refused while something else on the machine writes it
        if ((fm()->is_own_path(path) ? fm()->fopen_private(path, fl, &f) : fm()->fopen_sole(path, fl, &f)) != FR_OK || !f) {
            failed(path, true);
            return 0;
        }
        return handle(f, true, path);
    }
    int read(void *hh, void *buf, uint32_t n)
    {
        uint32_t got = 0;
        FoHandle *h = (FoHandle *)hh;
        if (h->f->read(buf, n, &got) == FR_OK) {
            return (int)got;
        }
        failed(h->root, false);
        return -1;
    }
    bool write(void *hh, const void *buf, uint32_t n)
    {
        uint32_t tr = 0;
        FoHandle *h = (FoHandle *)hh;
        return (h->f->write(buf, n, &tr) == FR_OK && tr == n) || failed(h->root, true);
    }
    bool close(void *hh)
    {
        FoHandle *h = (FoHandle *)hh;
        bool ok = !h->w || h->f->sync() == FR_OK || failed(h->root, true);
        FRESULT cr = fm()->fclose(h->f);                                // F4: the last block of a write to a network drive is lost here, not earlier
        if (h->w && cr != FR_OK) {
            ok = failed(h->root, true);
        }
        delete h;
        return ok;
    }
    void *open_slot(const char *path, uint32_t len, uint32_t at)       // T327 D1 (flashhealth_board.cc): the recovery copy's slot, its clusters kept
    {
        File *f = fh_board_open_slot(path, len, at);
        if (!f) {
            return 0;
        }
        return handle(f, true, path);
    }
    bool remove(const char *path)
    {
        const FRESULT r = fm()->is_own_path(path) ? fm()->delete_private(path) : fm()->delete_file(path);
        return r == FR_OK || failed(path, true);
    }
    bool rename(const char *from, const char *to)
    {
        const bool own = fm()->is_own_path(from) && fm()->is_own_path(to);       // T360 D17: ui.new -> ui.token
        return (own ? fm()->rename_private(from, to) : fm()->rename(from, to)) == FR_OK || failed(to, true);
    }
    bool make_dir(const char *path)
    {
        FRESULT r = fm()->create_dir(path);
        return r == FR_OK || r == FR_EXIST;
    }
};
}

FoFs *hostfs_fo(void)
{
    static HostFo fo;
    static FoFs *gated = flashgate_wrap(&fo);       // T327 review 2, finding 2: every writer of /Flash through here takes the drive's lock
    return gated;
}

namespace {
class HostCm : public CmFs {
    static void put_cm(void *ctx, int i, FileInfo *f, bool dir)
    {
        CmEntry &e = ((CmEntry *)ctx)[i];
        snprintf(e.name, sizeof(e.name), "%s", f->lfname);
        e.dir = dir;
        e.size = f->size;
        uint32_t m = ((uint32_t)f->date << 16) | f->time;   // as hostfs_stat: the core table (T319) compares it with what core_read took
        e.mtime = dir ? 0 : (m ? m : 1);
    }
public:
    int list(const char *dir, CmEntry *out, int max)
    {
        const int n = list_infos(dir, max, false, NULL, put_cm, out, 0, &cut_);
        return n > 0 && !strcmp(dir, "/") ? expand_media(out, n, max) : n;       // the media of the root: volumes (T358 D15)
    }
    bool list_cut() { return cut_; }
    bool cut_ = false;
    bool core_name(const char *cor_path, char *name, int n)
    {
        FileSource src(cor_path);
        if (!src.ok()) {
            return false;
        }
        CorInfo ci;
        cor_result_t r = cor_probe(src, ci);               // a large core or a partial core of 0.3.x still names itself
        if (r != COR_ERR_LARGE && r != COR_ERR_PARTIAL) {
            return false;
        }
        snprintf(name, n, "%s", ci.name);
        return ci.name[0] != 0;
    }
    // Record 6 of the .cor, read whole (at most DESCREC_MAX_SIZE) into a buffer of malloc; null when there is none.
    static uint8_t *record(const char *cor_path, uint32_t *n)
    {
        FileSource src(cor_path);
        if (!src.ok()) {
            return 0;
        }
        CorInfo ci;
        cor_result_t r = cor_probe(src, ci);
        if ((r != COR_ERR_LARGE && r != COR_ERR_PARTIAL) || ci.size[COR_PART_DESC] == 0 || ci.size[COR_PART_DESC] > DESCREC_MAX_SIZE) {
            return 0;
        }
        uint8_t *rec = (uint8_t *)malloc(ci.size[COR_PART_DESC]);
        if (rec && !src.read(ci.off[COR_PART_DESC], rec, ci.size[COR_PART_DESC])) {
            free(rec);
            rec = 0;
        }
        *n = ci.size[COR_PART_DESC];
        return rec;
    }
    // ... handed to cm_rows_from_record; false when there is none.
    bool core_roms(const char *cor_path, CmRows *out)
    {
        uint32_t n = 0;
        uint8_t *rec = record(cor_path, &n);
        bool ok = rec && cm_rows_from_record(rec, n, out);
        free(rec);
        return ok;
    }
    bool core_folder(const char *cor_path, char *out, int len, bool *own_board)
    {
        uint32_t n = 0;
        uint8_t *rec = record(cor_path, &n);
        bool ok = rec && cm_folder_from_record(rec, n, out, len, own_board);
        free(rec);
        return ok;
    }
    // T378: record 11, checked against its SHA-256 as the manifest names it.
    int core_sums(const char *cor_path, RomSum *out, int max)
    {
        FileSource src(cor_path);
        CorInfo ci;
        if (!src.ok() || cor_probe(src, ci) != COR_ERR_LARGE || !ci.size[COR_PART_SUMS] || ci.size[COR_PART_SUMS] > ROMSUM_MAX_SIZE) {
            return 0;
        }
        uint8_t *b = (uint8_t *)malloc(ci.size[COR_PART_SUMS]);
        const int n = b && cor_read_part(src, ci, COR_PART_SUMS, b, 0, 0, true) == COR_OK ? romsum_parse(b, ci.size[COR_PART_SUMS], out, max) : 0;
        free(b);
        return n;
    }
    // T294 D2: ... handed to cm_setting_from_record.
    bool core_setting(const char *cor_path, const char *key, const char *value, char *store, int scap, char *def, int dcap)
    {
        uint32_t n = 0;
        uint8_t *rec = record(cor_path, &n);
        bool ok = rec && cm_setting_from_record(rec, n, key, value, store, scap, def, dcap);
        free(rec);
        return ok;
    }
    // T319: the three answers above out of one open of the .cor: the probe names it, record 6 is read once and parsed once (cm_read_record). The size and the date
    // are the directory entry's, as the listing gives them. True: the core table keeps the answers. False, nothing to keep: the file cannot be opened, its directory
    // entry cannot be read (the table could not tell a later change), a read failed (the probe's COR_ERR_IO, record 6), no memory for the record. A read that
    // fails after the probe keeps the probe's name in *out for this ask (the compiled table then answers the ROMs by that name, T318) and leaves the shared
    // settings to core_setting (shared false).
    bool core_same(const char *cor_path, uint32_t size, uint32_t mtime)
    {
        uint32_t s, m;
        return hostfs_stat(cor_path, &s, &m) && s == size && m == mtime;
    }
    bool core_read(const char *cor_path, CmCoreRead *out)
    {
        out->size = out->mtime = 0;
        out->named = out->roms = false;
        out->shared = false;
        out->name[0] = out->store[0] = 0;
        out->rows.n = 0;
        memset(out->share, 0, sizeof(out->share));
        FileSource src(cor_path);
        if (!src.ok()) {
            return false;
        }
        const bool dated = hostfs_stat(cor_path, &out->size, &out->mtime);
        out->large = false;
        out->version[0] = out->bits[0] = 0;
        CorInfo ci;
        cor_result_t r = cor_probe(src, ci);                 // as core_name and record
        if (r == COR_ERR_IO) {
            return false;
        }
        if (r != COR_ERR_LARGE && r != COR_ERR_PARTIAL) {
            out->shared = true;                              // not a .cor the host reads: no name, no record, no shared setting
            return dated;
        }
        snprintf(out->name, sizeof(out->name), "%s", ci.name);
        out->named = ci.name[0] != 0;
        if (r == COR_ERR_LARGE) {                            // T407: F5 asks these of every installed core
            out->large = true;
            snprintf(out->version, sizeof(out->version), "%s", ci.version);
            snprintf(out->bits, sizeof(out->bits), "%s", ci.sha[COR_PART_FULL]);
        }
        if (ci.size[COR_PART_DESC] == 0 || ci.size[COR_PART_DESC] > DESCREC_MAX_SIZE) {
            out->shared = true;                              // no record 6 (or one the host does not read): no ROM rows, no shared setting
            return dated;
        }
        uint8_t *rec = (uint8_t *)malloc(ci.size[COR_PART_DESC]);
        bool ok = rec && src.read(ci.off[COR_PART_DESC], rec, ci.size[COR_PART_DESC]);
        if (ok) {
            cm_read_record(rec, ci.size[COR_PART_DESC], out);   // sets shared
        }
        free(rec);
        return ok && dated;
    }
};
}

CmFs *hostfs_cm(void)
{
    static HostCm cm;
    return &cm;
}
