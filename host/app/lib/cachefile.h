// The frame of the host's cache files (T407 cores.tbl, T419 romsums.tbl): magic, format, sizeof(row), rows, pool bytes, the rows, the pool, the SHA-256 of all of it. Written only when it differs from what was
// read or written last. Also the counters and the clock behind the one log line of a scan and a start search (T419 D8). Header only.
#ifndef HOST_CACHEFILE_H
#define HOST_CACHEFILE_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fileops.h"
#include "sha256.h"

struct CacheHead {
    char magic[8];
    uint32_t format, rowsize, rows, pool;
};
#define CACHE_SUM 32

static inline void cache_sum(const uint8_t *p, size_t n, uint8_t out[CACHE_SUM])
{
    sha256_t c;
    sha256_init(&c);
    sha256_update(&c, p, (uint32_t)n);
    sha256_final(&c, out);
}

// The whole file in a block of malloc when it is a sound one of this magic and format with at most `max_rows` rows and `max_pool` pool bytes (*hd its head, its last CACHE_SUM bytes the checksum); null: not
// there, cut, damaged or of another format
static inline uint8_t *cache_read(FoFs &fs, const char *path, const char magic[8], uint32_t format, uint32_t rowsize, uint32_t max_rows, uint32_t max_pool, CacheHead *hd)
{
    FoStat st;
    const size_t most = sizeof(CacheHead) + (size_t)max_rows * rowsize + max_pool + CACHE_SUM;
    if (!fs.stat(path, &st) || st.dir || st.size > most || st.size < sizeof(CacheHead) + CACHE_SUM) {
        return 0;
    }
    const size_t n = (size_t)st.size;
    uint8_t *b = (uint8_t *)malloc(n);
    void *h = b ? fs.open_read(path) : 0;
    size_t got = 0;
    for (int r = 1; h && got < n && r > 0; got += r > 0 ? (size_t)r : 0) {
        r = fs.read(h, b + got, (uint32_t)(n - got));
    }
    if (h) {
        fs.close(h);
    }
    uint8_t sum[CACHE_SUM];
    bool ok = got == n;
    if (ok) {
        memcpy(hd, b, sizeof(*hd));
        cache_sum(b, n - CACHE_SUM, sum);
        ok = !memcmp(hd->magic, magic, 8) && hd->format == format && hd->rowsize == rowsize && hd->rows <= max_rows && hd->pool <= max_pool &&
             n == sizeof(*hd) + (size_t)hd->rows * rowsize + hd->pool + CACHE_SUM && !memcmp(sum, b + n - CACHE_SUM, CACHE_SUM);
    }
    if (!ok) {
        free(b);
        return 0;
    }
    return b;
}

// `b`: head, rows, pool and CACHE_SUM bytes of room, `n` bytes in all. Writes it (the folder is made) unless `last` says the file is that already. False: it could not be written.
static inline bool cache_write(FoFs &fs, const char *path, uint8_t *b, size_t n, uint8_t last[CACHE_SUM], bool *have_last)
{
    cache_sum(b, n - CACHE_SUM, b + n - CACHE_SUM);
    if (*have_last && !memcmp(last, b + n - CACHE_SUM, CACHE_SUM)) {
        return true;
    }
    char dir[FO_PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", path);
    char *sl = strrchr(dir, '/');
    FoStat st;
    if (sl) {
        *sl = 0;
        if (!fs.stat(dir, &st)) {
            fs.make_dir(dir);
        }
    }
    void *h = fs.open_write(path);
    bool ok = h && fs.write(h, b, (uint32_t)n);
    ok = h && fs.close(h) && ok;
    if (ok) {
        memcpy(last, b + n - CACHE_SUM, CACHE_SUM);
        *have_last = true;
    }
    return ok;
}

// ---- T419 D8 -----------------------------------------------------------------------------------------------------------------------------------
// The milliseconds of the board (the application sets it; null: every time is 0)
inline uint32_t (*&cache_clock(void))(void)
{
    static uint32_t (*f)(void);
    return f;
}
static inline uint32_t cache_now(void) { return cache_clock() ? cache_clock()() : 0; }

struct CacheStat {
    uint32_t cores, core_ms;             // .cor files read (coretable.cc)
    uint32_t roms, known, rom_ms;        // ROM files read and taken from romsums (romsums.h)
};
inline CacheStat &cache_stat(void)
{
    static CacheStat s;
    return s;
}
// What happened since `was`, taken at `t0`
static inline void cache_line(char *out, int cap, const CacheStat &was, uint32_t t0)
{
    const CacheStat &s = cache_stat();
    snprintf(out, (size_t)cap, "%u cores read in %u ms, ROM files %u read / %u remembered in %u ms, total %u ms", (unsigned)(s.cores - was.cores), (unsigned)(s.core_ms - was.core_ms),
             (unsigned)(s.roms - was.roms), (unsigned)(s.known - was.known), (unsigned)(s.rom_ms - was.rom_ms), (unsigned)(cache_now() - t0));
}

#endif
