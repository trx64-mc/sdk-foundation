// T419: the SHA-1 of the ROM files, remembered by path, size and date, so a file that has not changed is not read again. One table for the page Cores and ROMs, the ROM import and the search before a start.
// It is kept beside cores.tbl (<MultiCore folder>/caches/romsums.tbl); without a MultiCore folder on a card or stick it lives in the memory only, and it never goes to the flash. The limit (D3): a file
// replaced by one of the same size and the same valid date is not seen until the folder caches is deleted. Nothing is ever deleted on a remembered sum alone (coremaint.cc cm_delete). The UI task only.
// Header only.
#ifndef HOST_ROMSUMS_H
#define HOST_ROMSUMS_H

#include <ctype.h>
#include "cachefile.h"
#include "romsum.h"
#include "setloc.h"

#define ROMSUMS_MAX 1024
#define ROMSUMS_FORMAT 1             // of the file: a change of RomSumRow raises it

struct RomSumRow {
    uint8_t key[8];                  // of the SHA-1 of the path in lower case
    uint32_t size, mtime;            // FAT date << 16 | time, as the listing gives it
    uint8_t sha[20];
};
static_assert(sizeof(RomSumRow) == 36, "romsums.tbl has rows of 36 bytes");

// A date before 1980-01-02 is no date (the board without a clock writes 1980-01-01)
static inline bool romsums_dated(uint32_t mtime) { return (mtime >> 16) >= 0x22; }

// The file beside cores.tbl; false: there is no card or stick to keep it on
static inline bool romsums_path(char *out, int cap)
{
    if (setloc_mc_medium() == SETM_FLASH || !setloc_file_ready(SETF_CORE_TABLE)) {
        return false;
    }
    SetPath p(SETF_CORE_TABLE);
    return snprintf(out, (size_t)cap, "%s/romsums.tbl", p.dir) < cap;
}

class RomSums {
public:
    // The remembered sum of the file at `path` of this size and date. `shown`: the sum is only shown (the page), so a date that is none counts too.
    bool peek(FoFs &fs, const char *path, uint32_t size, uint32_t mtime, bool shown, uint8_t out[20])
    {
        open(fs);
        uint8_t key[8];
        key_of(path, key);
        const int i = find(key);
        if (i < 0 || m_->row[i].size != size || m_->row[i].mtime != mtime || !(shown || romsums_dated(mtime))) {
            return false;
        }
        m_->asked[i] = 1;
        memcpy(out, m_->row[i].sha, 20);
        cache_stat().known++;
        return true;
    }
    // Reads the file and remembers its sum (`size` and `mtime`: what the listing says of it). False: it cannot be read.
    bool read(FoFs &fs, const char *path, uint32_t size, uint32_t mtime, uint8_t out[20])
    {
        static uint8_t b[4096];
        const uint32_t t0 = cache_now();
        void *f = fs.open_read(path);
        if (!f) {
            return false;
        }
        Sha1 h;
        sha1_begin(&h);
        int n;
        uint32_t got = 0;
        while ((n = fs.read(f, b, sizeof(b))) > 0) {
            sha1_add(&h, b, (uint32_t)n);
            got += (uint32_t)n;
        }
        fs.close(f);
        cache_stat().roms++;
        cache_stat().rom_ms += cache_now() - t0;
        if (n < 0) {
            return false;
        }
        sha1_end(&h, out);
        if (got == size) {                           // not when the listing is stale
            keep(fs, path, size, mtime, out);
        }
        return true;
    }
    bool get(FoFs &fs, const char *path, uint32_t size, uint32_t mtime, bool shown, uint8_t out[20])
    {
        return peek(fs, path, size, mtime, shown, out) || read(fs, path, size, mtime, out);
    }
    void forget(const char *path)
    {
        uint8_t key[8];
        key_of(path, key);
        const int i = find(key);
        if (i >= 0) {
            n_--;
            m_->row[i] = m_->row[n_];
            m_->asked[i] = m_->asked[n_];
            dirty_ = true;
        }
    }
    // Writes the file when a row changed. False: it could not be written (the rows stay in the memory).
    bool save(FoFs &fs)
    {
        char path[SETLOC_PATH_MAX + 16];
        open(fs);
        if (!dirty_ || !romsums_path(path, (int)sizeof(path))) {
            return true;
        }
        const size_t n = sizeof(CacheHead) + (size_t)n_ * sizeof(RomSumRow) + CACHE_SUM;
        uint8_t *b = (uint8_t *)malloc(n);
        if (!b) {
            return false;
        }
        CacheHead hd;
        memset(&hd, 0, sizeof(hd));
        memcpy(hd.magic, magic(), 8);
        hd.format = ROMSUMS_FORMAT;
        hd.rowsize = sizeof(RomSumRow);
        hd.rows = (uint32_t)n_;
        memcpy(b, &hd, sizeof(hd));
        if (n_) {
            memcpy(b + sizeof(hd), m_->row, (size_t)n_ * sizeof(RomSumRow));
        }
        const bool ok = cache_write(fs, path, b, n, last_, &have_last_);
        free(b);
        dirty_ = !ok;
        if (!ok) {
            printf("[host] rom sums: %s could not be written\n", path);
        }
        return ok;
    }
    void clear()                     // the memory forgets everything, as a restart does
    {
        free(m_);
        m_ = 0;
        n_ = 0;
        loaded_ = have_last_ = dirty_ = false;
    }

private:
    struct Mem {
        RomSumRow row[ROMSUMS_MAX];
        uint8_t asked[ROMSUMS_MAX];  // since the load: a full table gives up a row that was not
    };
    Mem *m_ = 0;
    int n_ = 0;
    bool loaded_ = false, have_last_ = false, dirty_ = false;
    uint8_t last_[CACHE_SUM];

    static const char *magic() { return "TRXRSUM1"; }
    static void key_of(const char *path, uint8_t key[8])
    {
        Sha1 h;
        uint8_t sum[20];
        sha1_begin(&h);
        for (; *path; path++) {
            const uint8_t c = (uint8_t)tolower((unsigned char)*path);
            sha1_add(&h, &c, 1);
        }
        sha1_end(&h, sum);
        memcpy(key, sum, 8);
    }
    int find(const uint8_t key[8]) const
    {
        for (int i = 0; i < n_; i++) {
            if (!memcmp(m_->row[i].key, key, 8)) {
                return i;
            }
        }
        return -1;
    }
    bool room()
    {
        if (!m_) {
            m_ = (Mem *)malloc(sizeof(Mem));
        }
        return m_ != 0;
    }
    // The file's rows, at the first use there is a card or stick to read them from; a row read before that stays
    void open(FoFs &fs)
    {
        char path[SETLOC_PATH_MAX + 16];
        if (loaded_ || !romsums_path(path, (int)sizeof(path))) {
            return;
        }
        loaded_ = true;
        CacheHead hd;
        uint8_t *b = cache_read(fs, path, magic(), ROMSUMS_FORMAT, sizeof(RomSumRow), ROMSUMS_MAX, 0, &hd);
        if (!b || !room()) {
            free(b);
            return;
        }
        for (uint32_t i = 0; i < hd.rows && n_ < ROMSUMS_MAX; i++) {
            RomSumRow r;
            memcpy(&r, b + sizeof(hd) + i * sizeof(r), sizeof(r));
            if (find(r.key) < 0) {
                m_->row[n_] = r;
                m_->asked[n_++] = 0;
            }
        }
        memcpy(last_, b + sizeof(hd) + hd.rows * sizeof(RomSumRow), CACHE_SUM);
        have_last_ = true;
        free(b);
    }
    void keep(FoFs &fs, const char *path, uint32_t size, uint32_t mtime, const uint8_t sha[20])
    {
        open(fs);
        RomSumRow r;
        key_of(path, r.key);
        r.size = size;
        r.mtime = mtime;
        memcpy(r.sha, sha, 20);
        if (!room()) {
            return;
        }
        int i = find(r.key);
        if (i < 0 && n_ < ROMSUMS_MAX) {
            i = n_++;
        }
        for (int k = 0; i < 0 && k < n_; k++) {
            if (!m_->asked[k]) {
                i = k;
            }
        }
        if (i < 0) {
            return;
        }
        if (memcmp(&m_->row[i], &r, sizeof(r))) {     // a slot taken just now holds whatever was there: it differs, or it is this row already
            dirty_ = true;
        }
        m_->row[i] = r;
        m_->asked[i] = 1;
    }
};

inline RomSums &rom_sums(void)
{
    static RomSums s;
    return s;
}

#endif
