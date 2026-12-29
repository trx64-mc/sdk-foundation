#include "cfgseesaw.h"
#include "corefolder.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

// D4: a firmware file (.cfw, .ue2) has no core folder (T240): its settings file lies beside it
static bool fw_file(const char *p)
{
    const size_t l = strlen(p);
    return l > 4 && (!strcasecmp(p + l - 4, ".cfw") || !strcasecmp(p + l - 4, ".ue2"));
}

// The folder the settings file lies in (made by cs_save for a .cor) and the file itself, or its temporary name (tmp)
static bool place(const char *cor_path, bool tmp, char *dir, int dcap, char *out, int cap)
{
    if (fw_file(cor_path)) {
        const char *slash = strrchr(cor_path, '/');
        const int l = (int)strlen(cor_path);
        if (cor_path[0] != '/' || !slash || slash == cor_path || l - 4 <= (int)(slash - cor_path) + 1 || slash - cor_path >= dcap || l + 14 >= cap) {
            return false;                                    // below a medium and with a name ("/x.cfw" has no folder to put anything beside), refused when it does not fit
        }
        memcpy(dir, cor_path, (size_t)(slash - cor_path));   // cut by hand: the RISC-V image's printf ignores a precision
        dir[slash - cor_path] = 0;
        memcpy(out, cor_path, (size_t)l);                    // the extension stays: "x.cfw" and "x.ue2" in one folder keep two files
        strcpy(out + l, tmp ? CS_FW_TMP : CS_FW_FILE);
        return true;
    }
    char d[CS_PATH_MAX + 32];
    return corefolder_dir(cor_path, d, (int)sizeof(d)) && snprintf(dir, (size_t)dcap, "%s/" CS_SUB, d) < dcap
        && snprintf(out, (size_t)cap, "%s/%s", dir, tmp ? CS_TMP : CS_FILE) < cap;
}

bool cs_file_path(const char *cor_path, char *out, int cap)
{
    char d[CS_PATH_MAX + 48];
    return place(cor_path, false, d, (int)sizeof(d), out, cap);
}

// Exactly CS_BYTES of `path` into buf; false for anything else (missing, shorter, longer, unreadable).
static bool load_exact(FoFs *fs, const char *path, uint8_t *buf)
{
    FoStat st;
    if (!fs->stat(path, &st) || st.dir || st.size != CS_BYTES) {
        return false;
    }
    void *h = fs->open_read(path);
    if (!h) {
        return false;
    }
    uint32_t got = 0;
    int n = 1;
    while (got < CS_BYTES && (n = fs->read(h, buf + got, CS_BYTES - got)) > 0) {
        got += (uint32_t)n;
    }
    fs->close(h);
    return got == CS_BYTES && n >= 0;
}

bool cs_load(FoFs *fs, const char *cor_path, uint8_t *buf)
{
    char d[CS_PATH_MAX + 48], f[CS_PATH_MAX + 64], t[CS_PATH_MAX + 64];
    if (!place(cor_path, false, d, (int)sizeof(d), f, (int)sizeof(f)) || !place(cor_path, true, d, (int)sizeof(d), t, (int)sizeof(t))) {
        return false;
    }
    FoStat st;
    if (!fs->stat(f, &st) && load_exact(fs, t, buf)) {
        fs->rename(t, f);                                    // S6: the cut came after the old file was removed: the whole new one takes the name now
        return true;                                         // (a rename that fails is done by the next save; the bytes are the file's either way)
    }
    return load_exact(fs, f, buf);
}

bool cs_save(FoFs *fs, const char *cor_path, const uint8_t *buf)
{
    char d[CS_PATH_MAX + 48], f[CS_PATH_MAX + 64], t[CS_PATH_MAX + 64];
    if (!place(cor_path, false, d, (int)sizeof(d), f, (int)sizeof(f)) || !place(cor_path, true, d, (int)sizeof(d), t, (int)sizeof(t))) {
        return false;
    }
    if (!fw_file(cor_path)) {
        char cd[CS_PATH_MAX + 32];
        if (!corefolder_dir(cor_path, cd, (int)sizeof(cd))) {
            return false;
        }
        fs->make_dir(cd);                                    // the core folder may not exist yet (a stock .cor gets one at its first start, T148): what exists stays
        if (!fs->make_dir(d)) {
            return false;
        }
    }                                                        // a .cfw's folder is the one it lies in (cs_switch saves only for a firmware file that is there)
    fs->remove(t);                                           // a half CS_TMP of an earlier cut
    void *h = fs->open_write(t);
    if (!h) {
        return false;
    }
    bool ok = true;
    for (uint32_t off = 0; ok && off < CS_BYTES; off += 4096) {
        ok = fs->write(h, buf + off, CS_BYTES - off < 4096 ? CS_BYTES - off : 4096);
    }
    ok = fs->close(h) && ok;
    // read back before it gets the name: a medium that did not keep what it was given must not replace a good file
    static uint8_t back[4096];
    void *r = ok ? fs->open_read(t) : 0;
    ok = r != 0;
    for (uint32_t off = 0; ok && off < CS_BYTES; off += sizeof(back)) {
        const uint32_t want = CS_BYTES - off < sizeof(back) ? CS_BYTES - off : (uint32_t)sizeof(back);
        uint32_t got = 0;
        int n = 1;
        while (got < want && (n = fs->read(r, back + got, want - got)) > 0) {
            got += (uint32_t)n;
        }
        ok = got == want && !memcmp(back, buf + off, want);
    }
    if (r) {
        fs->close(r);
    }
    if (!ok) {
        fs->remove(t);
        return false;
    }
    FoStat st;
    if (fs->stat(f, &st) && !fs->remove(f)) {                // f_rename does not replace a file: the old one goes first, the new one is whole beside it
        fs->remove(t);
        return false;
    }
    return fs->rename(t, f);                                 // a cut before this: cs_load finds the whole CS_TMP and gives it the name
}

void cs_rec_load(FoFs *fs, char *path, int cap)
{
    path[0] = 0;
    char t[CS_PATH_MAX + 16];
    FoStat st;
    if (!fs->stat(CS_REC_PATH, &st) || st.dir || st.size < 10 || st.size >= sizeof(t)) {
        return;
    }
    void *h = fs->open_read(CS_REC_PATH);
    if (!h) {
        return;
    }
    int got = 0, n = 1;
    while (got < (int)st.size && (n = fs->read(h, t + got, (uint32_t)st.size - (uint32_t)got)) > 0) {
        got += n;
    }
    fs->close(h);
    if (got != (int)st.size) {
        return;
    }
    t[got] = 0;
    // "last=<path>\n" and nothing else: a record a cut left short (no line end) or one that names no firmware file (.cor, .cfw, .ue2) is no record (it saves nothing)
    const int l = got - 6;
    if (strncmp(t, "last=", 5) || t[got - 1] != '\n' || memchr(t + 5, '\n', (size_t)l) || l < 5 || l >= cap || l >= CS_PATH_MAX) {
        return;
    }
    t[5 + l] = 0;
    if (strcasecmp(t + 5 + l - 4, ".cor") && !fw_file(t + 5)) {
        return;
    }
    memcpy(path, t + 5, (size_t)l);
    path[l] = 0;
}

bool cs_rec_save(FoFs *fs, const char *path)
{
    FoStat st;
    if (fs->stat(CS_REC_PATH, &st) && !fs->remove(CS_REC_PATH)) {
        return false;
    }
    if (!path[0]) {
        return true;
    }
    if (strlen(path) >= CS_PATH_MAX) {
        return false;                                        // cs_rec_load would not take it: no record (the one before is gone already)
    }
    char t[CS_PATH_MAX + 16];
    const int n = snprintf(t, sizeof(t), "last=%s\n", path);
    if (n <= 0 || n >= (int)sizeof(t)) {
        return false;
    }
    fs->make_dir(CS_REC_DIR);
    void *h = fs->open_write(CS_REC_PATH);
    if (!h) {
        return false;
    }
    bool ok = fs->write(h, t, (uint32_t)n);
    ok = fs->close(h) && ok;
    if (!ok) {
        fs->remove(CS_REC_PATH);                             // a half record is none
    }
    return ok;
}

bool cs_switch(Flash *fl, FoFs *fs, const char *cor_path, bool gideon, bool defaults, CsBuf *buf, CsReport *r)
{
    memset(r, 0, sizeof(*r));
    r->why = "";
    defaults = defaults && gideon;
    char rec[CS_PATH_MAX];
    cs_rec_load(fs, rec, (int)sizeof(rec));
    snprintf(r->last, sizeof(r->last), "%s", rec);
    if (!rec[0] && !gideon) {
        r->untouched = true;                                 // S5: neither the last core nor this one is a stock firmware: no config sector is read or written
        return true;
    }

    // D1: the store the last stock firmware left behind becomes its settings file (it may have changed them while it ran)
    bool have_store = false;
    if (rec[0]) {
        FoStat st;
        if (!fs->stat(rec, &st) || st.dir) {
            r->save_failed = r->gone = true;                 // its firmware file is not there (deleted, moved, its medium missing): no folder is made for it, its record goes
        } else {
            have_store = fw_read_config(fl, buf->store);
            if (have_store && cs_load(fs, rec, buf->file) && !memcmp(buf->file, buf->store, CS_BYTES)) {
                r->saved = r->save_same = true;              // its file holds it already: nothing written
            } else if (have_store && cs_save(fs, rec, buf->store)) {
                r->saved = true;
            } else {
                r->save_failed = true;                       // its file stays as it was (its last session's changes are lost when a stock firmware starts now)
            }
        }
    }

    if (!gideon) {
        // The store is the last firmware's and stays so (every start that writes it is a stock firmware, D4): once it is saved the record goes (the next start saves
        // nothing); unsaved, the record stays and the next start tries again; a firmware file that is gone has nothing to save into: its record goes
        r->untouched = true;
        if (r->saved || r->gone) {
            r->rec_failed = !cs_rec_save(fs, "");           // a record that stays only makes the next start try the same again: no harm, the start goes on
        }
        return true;
    }

    // S6: from here on the store becomes this core's. A record that names another core goes first, also when no sector is written (D2, or this core's file holds the
    // store already): left standing it would save this core's session as that core's file at the next start
    if (rec[0] && strcmp(rec, cor_path)) {
        if (!cs_rec_save(fs, "")) {
            r->why = "the record of the stock firmware that ran last could not be removed";
            return false;
        }
        rec[0] = 0;
    }

    // What the store must hold for this core: erased (D3), its file, or what is there (D2: no file; or this core again: the store is its own already)
    const uint8_t *img = 0;
    bool write = false;
    if (defaults) {
        write = true;
    } else if (strcmp(rec, cor_path) && cs_load(fs, cor_path, buf->file)) {
        img = buf->file;
        write = true;
    }
    if (write) {
        if (!have_store) {
            have_store = fw_read_config(fl, buf->store);
        }
        if (have_store) {
            bool same = true;                                // the store holds it already (a stock firmware after a core that is none: often its own settings)
            for (uint32_t i = 0; same && i < CS_BYTES; i++) {
                same = buf->store[i] == (img ? img[i] : 0xFF);
            }
            write = !same;
        }
    }
    if (write) {
        // S6: a cut while the sectors are written leaves a mix of two cores' settings: no record may then name a core, or the next start would save the mix as its file
        // (only the same core again is still recorded here: D3's erase)
        if (rec[0] && !cs_rec_save(fs, "")) {
            r->why = "the record of the stock firmware that ran last could not be removed";
            return false;
        }
        rec[0] = 0;
        FwWriteResult wr;
        const bool ok = fw_write_config(fl, img, &wr);
        r->erases = wr.erases;
        r->programs = wr.programs;
        if (!ok) {
            r->why = wr.why && wr.why[0] ? wr.why : "the settings could not be written into the flash";
            return false;
        }
    }
    r->restored = img != 0;
    r->erased = defaults;
    r->untouched = !img && !defaults;
    if (strcmp(rec, cor_path)) {
        r->rec_failed = !cs_rec_save(fs, cor_path);        // there is no record now: this only writes (a failure leaves none: the next start saves nothing, no file is harmed)
    }
    return true;
}

// Two paths of one firmware file: they have the same settings file (a FAT name has no case)
static bool same_fw(const char *a, const char *b)
{
    return a[0] && !strcasecmp(a, b);
}

bool cs_has(FoFs *fs, const char *rec, const char *path)
{
    char d[CS_PATH_MAX + 48], f[CS_PATH_MAX + 64], t[CS_PATH_MAX + 64];
    if (!place(path, false, d, (int)sizeof(d), f, (int)sizeof(f)) || !place(path, true, d, (int)sizeof(d), t, (int)sizeof(t))) {
        return false;
    }
    if (same_fw(rec, path)) {
        return true;
    }
    FoStat st;
    return fs->stat(fs->stat(f, &st) ? f : t, &st) && !st.dir && st.size == CS_BYTES;       // the same choice as cs_load
}

CsTake cs_take_over(Flash *fl, FoFs *fs, const char *src, const char *dst, CsBuf *buf)
{
    char rec[CS_PATH_MAX];
    FoStat st;
    cs_rec_load(fs, rec, (int)sizeof(rec));
    if (!fs->stat(dst, &st) || st.dir) {
        return CST_NO_TARGET;
    }
    if (same_fw(src, dst) || !(same_fw(rec, src) ? fw_read_config(fl, buf->store) : cs_load(fs, src, buf->store))) {
        return CST_NO_SOURCE;
    }
    // cs_load before cs_save: a whole CS_TMP may be the only copy of dst's settings, and cs_save removes it
    const bool same = cs_load(fs, dst, buf->file) && !memcmp(buf->file, buf->store, CS_BYTES);
    // a cs_save that fails in its last rename has removed the old file: the next start takes the whole CS_TMP. What cs_load gives now is what counts.
    if (!same && !cs_save(fs, dst, buf->store) && !(cs_load(fs, dst, buf->file) && !memcmp(buf->file, buf->store, CS_BYTES))) {
        return CST_NOT_WRITTEN;
    }
    if (same_fw(rec, dst) && !cs_rec_save(fs, "")) {
        return CST_RECORD;
    }
    return CST_OK;
}
