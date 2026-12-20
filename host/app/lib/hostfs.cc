#include "hostfs.h"
#include "discover.h"
#include "filemanager.h"
#include "file_info.h"
#include "indexed_list.h"
#include "path.h"
#include "descrec.h"
#include "flashgate.h"
#include "guardnote.h"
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
static int list_infos(const char *path, int max, bool only_bundles, int *total, ListPut put, void *ctx, const char *files_end = 0)
{
    Path p;
    p.cd(path);
    IndexedList<FileInfo *> infos(16, NULL);
    FileManager *fm = FileManager :: getFileManager();
    if (fm->get_directory(&p, infos, NULL) != FR_OK) {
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
    for (int i = 0; i < infos.get_elements(); i++) {
        delete infos[i];
    }
    if (total) {
        *total = all;
    }
    return n;
}

static void put_host(void *ctx, int i, FileInfo *f, bool dir)
{
    HostDirEntry &e = ((HostDirEntry *)ctx)[i];
    strncpy(e.name, f->lfname, sizeof(e.name) - 1);
    e.name[sizeof(e.name) - 1] = 0;
    e.dir = dir;
    e.size = f->size32();   // saturated: a file of 4 GiB or more reads as 0xFFFFFFFF, never as a small wrapped size
    e.size64 = f->size;     // the real size, for the File Browser's size column
}

int hostfs_list(const char *path, HostDirEntry *out, int max, bool only_bundles) { return hostfs_list_n(path, out, max, only_bundles, NULL); }

int hostfs_list_n(const char *path, HostDirEntry *out, int max, bool only_bundles, int *total)
{
    return list_infos(path, max, only_bundles, total, put_host, out);
}

int hostfs_list_files(const char *path, HostDirEntry *out, int max, const char *suffix)
{
    return list_infos(path, max, false, NULL, put_host, out, suffix ? suffix : "");
}

int hostfs_load(const char *path, char *buf, int max)
{
    FileManager *fm = FileManager :: getFileManager();
    File *f = NULL;
    if (fm->fopen(path, FA_READ, &f) != FR_OK || !f) {
        return -1;
    }
    uint32_t got = 0;
    FRESULT r = f->read(buf, max, &got);
    fm->fclose(f);
    return (r == FR_OK) ? (int)got : -1;
}

// T327 review 2, finding 2: a save to /Flash takes the drive's lock first (flashgate.h); refused while another task holds it, the caller's failure path says so
static bool save_now(const char *dir, const char *name, const void *buf, int len)
{
    uint32_t tr = 0;
    FileManager *fm = FileManager :: getFileManager();
    FRESULT r = fm->save_file(true, dir, name, (const uint8_t *)buf, len, &tr);
    if (r != FR_OK || (int)tr != len) {
        return false;
    }
    // read back: a write the medium did not keep (a flash sector not erased before it was programmed) is a failed save, not a file that
    // differs silently from what the menu shows
    char path[200];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    File *f = NULL;
    if (fm->fopen(path, FA_READ, &f) != FR_OK || !f) {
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

void hostcfg_set_write_gate(bool (*take)(void), void (*give)(void));   // coreapp/src/hostcfg.h (not included: it pulls the whole config component)

// host.cfg's write (hostcfg.h's gate) is a write to /Flash like the others
static bool cfg_gate_take(void)
{
    bool held;
    return flashgate_enter("/Flash/trx/host.cfg", &held);   // the lock is held when this says yes; cfg_gate_give gives it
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
};

class HostFo : public FoFs {
    static FileManager *fm() { return FileManager :: getFileManager(); }
public:
    bool stat(const char *path, FoStat *st)
    {
        FileInfo info(INFO_SIZE);
        if (fm()->fstat(path, info) != FR_OK) {
            return false;
        }
        st->dir = (info.attrib & AM_DIR) != 0;
        st->size = info.size;
        return true;
    }
    int dir_entries(const char *path)
    {
        HostDirEntry e[2];
        return hostfs_list(path, e, 2, false);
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
    bool same_volume(const char *a, const char *b)
    {
        const char *ea = strchr(a + 1, '/'), *eb = strchr(b + 1, '/');
        size_t la = ea ? (size_t)(ea - a) : strlen(a), lb = eb ? (size_t)(eb - b) : strlen(b);
        return la == lb && !strncasecmp(a, b, la);                   // the first path component is the medium
    }
    void *open_read(const char *path)
    {
        File *f = NULL;
        if (fm()->fopen(path, FA_READ, &f) != FR_OK || !f) {
            return 0;
        }
        FoHandle *h = new FoHandle;
        h->f = f;
        h->w = false;
        return h;
    }
    void *open_write(const char *path)
    {
        File *f = NULL;
        if (fm()->fopen(path, FA_WRITE | FA_CREATE_ALWAYS, &f) != FR_OK || !f) {
            return 0;
        }
        FoHandle *h = new FoHandle;
        h->f = f;
        h->w = true;
        return h;
    }
    int read(void *hh, void *buf, uint32_t n)
    {
        uint32_t got = 0;
        return ((FoHandle *)hh)->f->read(buf, n, &got) == FR_OK ? (int)got : -1;
    }
    bool write(void *hh, const void *buf, uint32_t n)
    {
        uint32_t tr = 0;
        return ((FoHandle *)hh)->f->write(buf, n, &tr) == FR_OK && tr == n;
    }
    bool close(void *hh)
    {
        FoHandle *h = (FoHandle *)hh;
        bool ok = !h->w || h->f->sync() == FR_OK;
        fm()->fclose(h->f);
        delete h;
        return ok;
    }
    void *open_slot(const char *path, uint32_t len, uint32_t at)       // T327 D1 (flashhealth_board.cc): the recovery copy's slot, its clusters kept
    {
        File *f = fh_board_open_slot(path, len, at);
        if (!f) {
            return 0;
        }
        FoHandle *h = new FoHandle;
        h->f = f;
        h->w = true;
        return h;
    }
    bool remove(const char *path) { return fm()->delete_file(path) == FR_OK; }
    bool rename(const char *from, const char *to) { return fm()->rename(from, to) == FR_OK; }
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
    int list(const char *dir, CmEntry *out, int max) { return list_infos(dir, max, false, NULL, put_cm, out); }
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
