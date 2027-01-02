// T319: the host's core table - what the host asks of each .cor (CmCoreRead: its name, its ROM rows, the settings the host shares with the cores), read once and
// kept in RAM. It is a CmFs in front of the real one, so the parts that read the cores (F8 > Cores and ROMs and its ROM check, the setup wizard's System Mode
// and ROM steps) only get it in place of the real one. An entry is keyed by medium and file and keeps the size and date of the .cor it was read from:
//  - a listing of "/" through the table drops the entries of a medium that is gone; a listing of a cores folder of a medium (either layout) (every part lists before it reads) drops the
//    entries whose .cor is gone or whose size or date changed. A start of F8 > Setup lists the cores (wz_cores), so it checks the whole table;
//  - an action of the host on a .cor (coretouch.h) reads its entry again at once, or drops it when the file is gone; a folder drops every entry below it;
//  - the next part that asks for a dropped or new .cor reads it, once. Everything else is answered from RAM.
// The table fills at the first part that needs it, not at the start (spec T319 §5: a read at the start would make every start slower). The UI task only.
// T407: F5 asks the same rows (version, name, bitstream and file SHA-256, the .source record), and the table is kept on the card (<MultiCore folder>/caches/cores.tbl),
// so a .cor is read once and not at every start. A row counts while name, size and date of the .cor are the listing's; one that is not a core this host reads is not kept
// on the card. A medium that is away keeps its rows.
// RAM: CT_ROWS entries and the pool of the ROM rows (CT_POOL bytes), both on the heap from the first use, so the kept rows do not cut up the heap between the reads'
// big temporaries.
#ifndef HOST_CORETABLE_H
#define HOST_CORETABLE_H
#include "setloc.h"

#include <stdint.h>
#include "coremaint.h"
#include "fileops.h"
#include "rccor.h"

struct CtEntry {
    char medium[SETLOC_VOL_MAX];             // "SD"
    char pre[SETLOC_FOLDER_MAX];                // the folder in front of "/cores": "" (root layout) or "/MultiCore" (T358 D12, setloc_cores_prefix)
    char file[56];               // "c128.cor", the name in <medium><pre>/cores/
    uint32_t size, mtime;        // of the .cor that was read (CmCoreRead); 0 and 0 only from CmFs's default core_read (a bench): the next listing's are taken
    bool used, named, roms, shared;
    char name[48];               // the manifest's name, "" when it has none
    char store[48];              // CmCoreRead::store
    CmShare share[CM_SHARE];
    uint8_t *rows;               // the ROM rows, packed (coretable.cc pack_into): in the pool, a block of its own for the spare; null when there are none
    uint16_t rows_len;
    // T407
    bool large, has_source, seen, norows;   // large: a core this host reads; seen: listed or asked since the load; norows: its ROM rows did not fit the pool
    char version[24];
    char bits[65], sha[65];
    char source[RC_SOURCE_MAX];
    // T412 D5: RcCor's fields of the same names
    bool has_before;
    uint32_t old_size, old_mtime;
    char before[24], skip[24];
};

#define CT_ROWS 128              // the .cor files the table holds
#define CT_FORMAT 2              // of the file on the card: a change of CtEntry raises it
#define CT_POOL 16384            // the pool of the kept entries' ROM rows (what today's cores take of it: spec T319 §5); a read whose rows do not fit is not kept

class CoreTable : public CmFs {
public:
    explicit CoreTable(CmFs &in);     // the newest table is the one coretouch.h reaches
    ~CoreTable();
    int list(const char *dir, CmEntry *out, int max);
    bool list_cut() { return in_.list_cut(); }
    bool dir_exists(const char *dir) { return in_.dir_exists(dir); }     // no listing of its own: a listing of one entry would look like a full buffer to check()
    bool core_name(const char *cor_path, char *name, int n);
    bool core_roms(const char *cor_path, CmRows *out);
    int core_sums(const char *cor_path, RomSum *out, int max) { return in_.core_sums(cor_path, out, max); }
    bool core_folder(const char *cor_path, char *out, int len, bool *own_board) { return in_.core_folder(cor_path, out, len, own_board); }
    bool core_setting(const char *cor_path, const char *key, const char *value, char *store, int scap, char *def, int dcap);
    bool core_read(const char *cor_path, CmCoreRead *out);
    bool core_known(const char *cor_path, const char *key = 0, const char *value = 0);
    bool core_same(const char *cor_path, uint32_t size, uint32_t mtime) { return in_.core_same(cor_path, size, mtime); }
    void core_fresh(const char *cor_path);
    void touched(const char *path);   // coretouch.h
    int reads(void) const { return reads_; }       // .cor files read through the real CmFs since the table was made (core_read; a pass-through counts too)
    int entries(void) const;

    // ---- T407: F5 (regclient.h RcEnv forwards to these) -----------------------------------------------------------------------------------------
    // The row of the .cor at `path` that counts for this size and date; without one and with `read` the .cor is read now. False: no row (or it cannot be read).
    bool rc_row(const char *path, uint32_t size, uint32_t mtime, bool read, RcCor *out);
    void rc_note(const char *path, const char *source, const char *sha);    // the row's .source record and file SHA-256 (null: as it is); no row: nothing
    void rc_before(const char *path, const RcCor &c);                       // T412: the row's version before and skipped version; no row: nothing
    // A listing of the cores folder `dir`: a row whose .cor has another size or date goes, and one whose .cor is not in it when `whole` (a listing that broke off
    // says nothing about what it does not show)
    void rc_seen(const char *dir, const RcFile *f, int n, bool whole);
    void rc_known(const char *dir, void (*put)(void *ctx, const RcFile &f), void *ctx);   // the rows of that folder, as a listing would give them
    // The bitstream's SHA-256 of a .cor as its row holds it; without a row the .cor is read once (F6). Null: it cannot be read or is no core this host reads.
    // *keyed false: the path is no .cor of a cores folder
    const char *bits_of(const char *path, bool *keyed);
    bool load(FoFs &fs, const char *path);     // the rows of the file that are not in the table yet; false: not there, damaged or of another format
    bool save(FoFs &fs, const char *path);     // written when it differs from what was loaded or last written; false: it could not be written
    bool dirty(void) const { return dirty_ || !have_last_; }   // false: save() has nothing to do
    void (*first)(CoreTable &t);               // T419: asked before a listing and before core_fresh(): the host's table reads cores.tbl there, not when the board starts; null: nothing

private:
    CmFs &in_;
    CtEntry *e_;                      // CT_ROWS of calloc, taken at the first entry (null: nothing is kept)
    uint8_t last_[32];                // the checksum of the file as loaded or written
    bool have_last_;
    bool dirty_;                      // a row came, went or changed since the file was loaded or written
    CtEntry spare_;                   // the answer of a read that is not kept (core_read false, the table or the pool full)
    int reads_;
    uint8_t *pool_;                   // CT_POOL bytes of malloc, taken at the first read; null when there was no memory (then no entry with ROM rows is kept)
    uint32_t pool_used_;
    CtEntry *find(const char *medium, const char *pre, const char *file);
    CtEntry *get(const char *cor_path, bool *keyed);
    CtEntry *store(const char *medium, const char *pre, const char *file, const CmCoreRead &r, bool keep, const char **why);
    void drop(CtEntry &e);
    void check(const char *medium, const char *pre, const CmEntry *out, int n, bool whole);
    CoreTable(const CoreTable &);
    CoreTable &operator=(const CoreTable &);
};

// The host's table, over hostfs_cm(). host_cores() only names it; cores.tbl is read at its first listing or core_fresh(), or by host_table() (F5), once there is a card or stick.
CmFs *host_cores(void);
CoreTable &host_table(void);
// T419 D5: cores.tbl written when the table differs from it (never to the flash)
void host_table_save(void);

#endif
