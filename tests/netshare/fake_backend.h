// A fake server for the tests of the Share: a tree in memory with the failures a real server has (off, wrong password, no share, slow, cut in the middle of a read).
#ifndef FAKE_BACKEND_H
#define FAKE_BACKEND_H
#include "netshare.h"
#include <map>
#include <string>
#include <vector>
#include <atomic>
#include <mutex>
#include <unistd.h>
#include <string.h>

using namespace netshare;

struct FakeNode { bool dir; std::vector<uint8_t> data; uint32_t mtime = 1700000000; };

class FakeBackend : public Backend {
public:
    std::mutex m;
    std::map<std::string, FakeNode> fs;
    std::atomic<int> off{0};              // 1: connect fails ST_NO_SERVER, every call fails ST_IO
    std::atomic<int> bad_login{0}, no_share{0};
    std::atomic<int> delay_ms{0};         // every call waits this long (a slow server)
    std::atomic<int> fail_reads_after{-1};// ST_IO from this read on (cable pulled), -1 never
    std::atomic<int> fail_write_no{0};    // this write (counted from 1) fails with ST_FULL, the ones after it do not
    std::atomic<int> fail_stat{0};        // stat answers ST_IO, everything else works
    std::atomic<int> drop_writes{0};      // mutant: writes are reported ok and lost
    std::atomic<uint32_t> read_cap{0};    // a read answers at most this many bytes (a server that cuts a read short, the file goes on)
    std::atomic<int> list_forever{0};     // a hostile listing that never ends (made-up names, or the same name over and over)
    std::atomic<int> connect_ms{0};       // connect() hangs this long (a name server that answers late)
    std::atomic<int> in_connect{0};
    std::vector<std::string> bad_names;   // names a server could send that leave a folder: listed as they are
    std::atomic<int> n_connect{0}, n_list{0}, n_read{0}, n_write{0}, n_stat{0};
    bool connected = false;
    struct H { std::string path; bool wr; };

    FakeBackend() { fs["/"].dir = true; }
    void add_file(const std::string &p, size_t n, uint8_t seed = 1)
    {
        std::lock_guard<std::mutex> g(m);
        FakeNode &f = fs[p];
        f.dir = false;
        f.data.resize(n);
        for (size_t i = 0; i < n; i++) f.data[i] = (uint8_t)(seed + i * 31 + (i >> 8));
    }
    void add_dir(const std::string &p) { std::lock_guard<std::mutex> g(m); fs[p].dir = true; }
    void slow() { if (delay_ms) usleep(delay_ms * 1000); }
    Status gate() { slow(); return off ? ST_IO : ST_OK; }
    Status connect()
    {
        n_connect++;
        in_connect++;
        if (connect_ms) usleep(connect_ms * 1000);
        in_connect--;
        slow();
        if (off) return ST_NO_SERVER;
        if (bad_login) return ST_LOGIN;
        if (no_share) return ST_NO_SHARE;
        connected = true;
        return ST_OK;
    }
    void disconnect() { connected = false; }
    Status stat(const char *path, Attr *a)
    {
        n_stat++;
        Status g = gate(); if (g) return g;
        if (fail_stat) return ST_IO;
        std::lock_guard<std::mutex> l(m);
        auto it = fs.find(path);
        if (it == fs.end()) return ST_NOT_FOUND;
        a->dir = it->second.dir; a->size = it->second.data.size(); a->mtime = it->second.mtime;
        return ST_OK;
    }
    Status list(const char *path, bool (*cb)(void *, const Entry &), void *ctx)
    {
        n_list++;
        Status g = gate(); if (g) return g;
        std::lock_guard<std::mutex> l(m);
        std::string d = path; if (d != "/") d += "/";
        auto di = fs.find(path);
        if (di == fs.end() || !di->second.dir) return ST_NOT_FOUND;
        for (auto &bn : bad_names) { Entry e; memset(&e, 0, sizeof(e)); snprintf(e.name, sizeof(e.name), "%s", bn.c_str()); e.size = 3; if (d == "/" && !cb(ctx, e)) break; }
        for (int i = 0; list_forever; i++) { Entry e; memset(&e, 0, sizeof(e)); snprintf(e.name, sizeof(e.name), "n%d", i); if (!cb(ctx, e)) break; }
        for (auto &kv : fs) {
            const std::string &k = kv.first;
            if (k.size() <= d.size() || k.compare(0, d.size(), d) || k.find('/', d.size()) != std::string::npos) continue;
            Entry e; memset(&e, 0, sizeof(e));
            snprintf(e.name, sizeof(e.name), "%s", k.c_str() + d.size());
            e.dir = kv.second.dir; e.size = kv.second.data.size(); e.mtime = kv.second.mtime;
            if (!cb(ctx, e)) break;
        }
        return ST_OK;
    }
    Status open(const char *path, bool write, bool create, bool trunc, Handle *h)
    {
        Status g = gate(); if (g) return g;
        std::lock_guard<std::mutex> l(m);
        auto it = fs.find(path);
        if (it == fs.end()) {
            if (!create) return ST_NOT_FOUND;
            fs[path].dir = false;
        } else if (it->second.dir) return ST_DENIED;
        if (trunc) fs[path].data.clear();
        *h = new H{ path, write };
        return ST_OK;
    }
    Status read(Handle h, uint64_t off_, void *buf, uint32_t len, uint32_t *got)
    {
        int n = ++n_read;
        Status g = gate(); if (g) return g;
        if (fail_reads_after >= 0 && n > fail_reads_after) return ST_IO;
        std::lock_guard<std::mutex> l(m);
        auto &d = fs[((H *)h)->path].data;
        if (off_ >= d.size()) { *got = 0; return ST_OK; }
        uint32_t k = (uint32_t)std::min<uint64_t>(len, d.size() - off_);
        if (read_cap && k > read_cap) k = read_cap;
        memcpy(buf, d.data() + off_, k);
        *got = k;
        return ST_OK;
    }
    Status write(Handle h, uint64_t off_, const void *buf, uint32_t len)
    {
        int n = ++n_write;
        Status g = gate(); if (g) return g;
        if (fail_write_no == n) return ST_FULL;
        std::lock_guard<std::mutex> l(m);
        if (drop_writes) return ST_OK;
        auto &d = fs[((H *)h)->path].data;
        if (d.size() < off_ + len) d.resize(off_ + len);
        memcpy(d.data() + off_, buf, len);
        return ST_OK;
    }
    void close(Handle h) { delete (H *)h; }
    Status mkdir(const char *p) { Status g = gate(); if (g) return g; std::lock_guard<std::mutex> l(m); if (fs.count(p)) return ST_EXISTS; fs[p].dir = true; return ST_OK; }
    Status remove(const char *p, bool) { Status g = gate(); if (g) return g; std::lock_guard<std::mutex> l(m); return fs.erase(p) ? ST_OK : ST_NOT_FOUND; }
    Status rename(const char *a, const char *b)
    {
        Status g = gate(); if (g) return g;
        std::lock_guard<std::mutex> l(m);
        auto it = fs.find(a); if (it == fs.end()) return ST_NOT_FOUND;
        fs[b] = it->second; fs.erase(a); return ST_OK;
    }
    Status statfs(uint64_t *t, uint64_t *a) { Status g = gate(); if (g) return g; *t = 1ull << 40; *a = 1ull << 39; return ST_OK; }
    uint32_t max_io() { return 16384; }
};
#endif
