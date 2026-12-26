// T352: a shared folder of a NAS or PC as a drive (NFSv3 and SMB2/3). Platform-neutral: no FileManager, no FreeRTOS, no lwIP in this header.
//
//   Backend  one server protocol (nfs3.cc, smb2_backend.cc, the fake of the tests). Not thread safe, may block up to its own network timeout.
//   Os       the platform: clock, mutex, condition with a time limit, one worker thread (netshare_posix.cc; the board's is netshare_board.cc).
//   Share    the drive: ONE worker thread talks to the backend; every caller waits for it with a time limit and never longer (a caller that times
//            out gets ST_TIMEOUT, the job finishes or fails by itself in the worker within the backend's network timeout). A short-lived cache
//            of folder listings, read-ahead and write-behind in blocks, a reconnect after the server was gone, fast failure while it is down.
#ifndef NETSHARE_H
#define NETSHARE_H

#include <stdint.h>
#include <stddef.h>

// Placement for the back ends: they are made in a block that was asked for with malloc and tested (no `new` that cannot say it failed, no <new>: its visibility pragmas
// would turn the library's calls into PLT calls).
struct NsPlace { void *p; };
inline void *operator new(size_t, NsPlace pl) noexcept { return pl.p; }
inline void operator delete(void *, NsPlace) noexcept { }

namespace netshare {

enum Status {
    ST_OK = 0,
    ST_NO_NETWORK,      // no IP address / no route: check the cable or WiFi
    ST_NO_SERVER,       // the name does not resolve, nothing answers or the port is closed: check the name, the server and the sharing service
    ST_LOGIN,           // the server refused the user or the password
    ST_NO_SHARE,        // the share (SMB) or the export (NFS) does not exist or is not allowed for this address
    ST_READ_ONLY,       // the share is read only here or at the server
    ST_NOT_FOUND,
    ST_EXISTS,
    ST_NOT_EMPTY,
    ST_TIMEOUT,         // the server did not answer in time
    ST_IO,              // the connection broke
    ST_PROTO,           // the server said something this client does not understand
    ST_NOMEM,
    ST_FULL,
    ST_NAME,            // a name the server refuses or that is too long
    ST_DENIED,          // no permission for this file
    ST_LIB_MISSING,     // netdrives.u2a, the library of both back ends, is not on the flash drive (T352 D1)
    ST_LIB_BAD,         // the library is damaged or does not match this host
    ST_LIB_NOMEM,       // no room in the heap to load the library
    ST_LIST_LIMIT       // a folder with more entries than a drive lists (NS_LIST_MAX), or a server that never ends a listing
};
const char *status_text(Status s);      // a sentence that says what to do

#define NS_NAME_MAX 255
#define NS_LIST_MAX 5000        // entries of one folder a drive lists; the names of one listing together stay under NS_LIST_POOL bytes
#define NS_LIST_POOL 262144
// A name a drive shows and builds paths from: no separator of either kind, no drive colon, no control character, never "." or ".." (the Path code of the FileManager takes a
// backslash for a separator, so such a name would leave its folder)
bool name_ok(const char *name);
struct Entry {
    char name[NS_NAME_MAX + 1];
    bool dir;
    uint64_t size;
    uint32_t mtime;     // seconds since 1970, 0 = unknown
};
struct Attr {
    bool dir;
    uint64_t size;
    uint32_t mtime;
};

enum Type { TYPE_NFS = 1, TYPE_SMB = 2 };

struct Config {
    char name[24];          // the drive's name in the root ("NAS")
    int type;               // Type
    char server[64];        // a name or an address
    char path[128];         // the SMB share (and optional folder: "share/folder") or the NFS export ("/volume1/roms")
    char user[48];
    char password[48];      // never logged, never shown (see redact())
    char domain[32];
    bool read_only;
    uint32_t uid, gid;      // NFS AUTH_UNIX
    uint32_t op_ms;         // the longest a caller waits for one operation; 0 = 6000
    uint32_t net_ms;        // the backend's network timeout (connect, one reply); 0 = 5000
    uint32_t block;         // read-ahead and write-behind block, 0 = 65536
    uint32_t dir_ttl_ms;    // 0 = 4000
    uint32_t idle_ms;       // the connection is given up when nothing is open and nothing is asked for this long: 0 = 60000, 0xFFFFFFFF = never
};

// Opaque handle of a backend's open file
typedef void *Handle;

class Backend {
public:
    virtual ~Backend() { }
    // Server reachable, login done, share found. Must return within cfg.net_ms of the last byte it waited for.
    virtual Status connect() = 0;
    virtual void disconnect() = 0;
    virtual Status stat(const char *path, Attr *a) = 0;
    // calls cb for every entry (not "." and ".."); cb returns false to stop (the listing is then cut, not an error)
    virtual Status list(const char *path, bool (*cb)(void *, const Entry &), void *ctx) = 0;
    virtual Status open(const char *path, bool write, bool create, bool trunc, Handle *h) = 0;
    virtual Status read(Handle h, uint64_t off, void *buf, uint32_t len, uint32_t *got) = 0;
    virtual Status write(Handle h, uint64_t off, const void *buf, uint32_t len) = 0;
    virtual Status sync(Handle h) { (void)h; return ST_OK; }
    virtual void close(Handle h) = 0;
    virtual Status mkdir(const char *path) = 0;
    virtual Status remove(const char *path, bool dir) = 0;
    virtual Status rename(const char *from, const char *to) = 0;
    virtual Status statfs(uint64_t *total, uint64_t *avail) = 0;
    virtual uint32_t max_io() { return 32768; }     // bytes of one read or write the server takes
    virtual uint32_t stack_bytes() { return 12288; }    // the stack the worker thread needs for this back end (the board's Os; a hosted one ignores it)
};

class Os {
public:
    virtual ~Os() { }
    virtual uint32_t now_ms() = 0;
    virtual void *mutex_new() = 0;
    virtual void mutex_free(void *m) = 0;
    virtual void lock(void *m) = 0;
    virtual void unlock(void *m) = 0;
    virtual void *cond_new() = 0;
    virtual void cond_free(void *c) = 0;
    // with the mutex held; false when the time ran out (spurious wake-ups are allowed: callers loop)
    virtual bool cond_wait(void *c, void *m, uint32_t ms) = 0;
    virtual void cond_broadcast(void *c) = 0;
    virtual bool thread_start(void (*fn)(void *), void *arg, uint32_t stack_bytes) = 0;
    // F17: at most NS_GATE_MAX workers of the whole board are in a back end call at once (the board: a counting semaphore; the hosted Os: none). The pbuf pool of lwIP (64 buffers)
    // is shared with FTP, the web interface and DNS: a connection's receive window is 10 segments, so three drives at full speed hold 30 of the 64 and the rest has 34.
    virtual bool gate_enter() { return false; }       // true: the caller holds a place and calls gate_leave
    virtual void gate_leave() { }
};
#define NS_GATE_MAX 3

// A private copy of one folder listing: the caller walks it at its own pace while the Share goes on (a listing of 1,000 names is about 40 KB, not 270 KB of Entry).
class DirList {
public:
    int count() const;
    bool get(int i, Entry *out) const;
    ~DirList();
    struct Impl;
private:
    friend class Share;
    DirList() { }
    Impl *i;
};

class Share;
class File {
public:
    uint64_t size() const;
    Status read(uint64_t off, void *buf, uint32_t len, uint32_t *got);    // short only at the end of the file
    Status write(uint64_t off, const void *buf, uint32_t len);            // write-behind: the error of an earlier block comes with a later call, and with every one after it (nothing more is sent)
    Status sync();
    Status close();         // flushes; deletes the object either way
    bool writable() const;
    struct Impl;
private:
    friend class Share;
    File() { }
    ~File() { }
    Impl *i;
};

struct Stats {
    uint32_t reads, cache_hits, prefetch, flushes, jobs, reconnects, timeouts;
    uint32_t dir_hits, dir_misses;
};

class Share {
public:
    Share(Backend *b, Os *os, const Config &cfg);
    ~Share();
    // The Share takes over the back end: it deletes it with del once its worker has left it (in ~Share, or, when the worker is stuck in the back end, the worker does it by itself when it
    // comes back), so a back end and its library never go away under a running worker.
    void adopt(void (*del)(Backend *));
    // The drive goes away: from now on every call fails at once (a worker that is in the back end finishes its call first, at most the network timeout). Never undone.
    void shutdown();
    const Config &config() const;
    // The state as the menu shows it: ST_OK = connected, else the reason of the last failure. Never waits.
    Status state() const;
    // Connect now (waits at most op_ms): used by "Test connection". Names the exact problem.
    Status connect();
    Status list(const char *path, Entry *out, int max, int *n);
    Status list_all(const char *path, DirList **out);       // every entry, in a copy the caller frees with delete
    Status stat(const char *path, Attr *a);
    Status open(const char *path, bool write, bool create, bool trunc, File **f);
    Status mkdir(const char *path);
    Status remove(const char *path);
    Status rename(const char *from, const char *to);
    Status statfs(uint64_t *total, uint64_t *avail);
    Stats stats() const;
    void drop_cache();      // a setting changed, or the user asked for a fresh listing
    struct Impl;
private:
    Impl *p;
    friend class File;
};

// Text for logs and the bug report: every secret of cfg is replaced; never print a Config any other way.
void redact(const Config &c, char *out, size_t n);

}   // namespace netshare

#endif
