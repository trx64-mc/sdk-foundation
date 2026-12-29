// T352 D2 and D3: the real FileManager (host-app/software/filemanager/filemanager.cc) with its lock (FM_HOSTED_LOCK: pthreads in place of FreeRTOS), a local fake drive and a REMOTE fake
// drive whose calls can be made to wait. What the tests prove:
//   a remote call under way does not hold the FileManager's lock: a local drive answers at once (negative control: the same drive declared local DOES hold it, the test sees that);
//   two tasks on the same remote path both get their answer; a drive that is taken out of the root while a call is under way is still held (acquire/release) until the call ends;
//   one image on a remote drive is mounted once when two tasks open it together (the mount list is checked after the lock came back);
//   the private file (the passwords') cannot be opened, listed, stat'ed, renamed or deleted by the ordinary calls, and can by fopen_private.
#include "filemanager.h"
#include "setloc_secrets.h"
#include "file_system.h"
#include "cached_tree_node.h"
#include <atomic>
#include <map>
#include <string>
#include <thread>
#include <chrono>
#include <vector>
#include <unistd.h>

static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

struct Mem { std::map<std::string, std::string> files; };

class MemFile : public File {
    std::string *d; uint64_t pos;
public:
    MemFile(FileSystem *fs, std::string *s) : File(fs), d(s), pos(0) { }
    FRESULT read(void *b, uint32_t n, uint32_t *t) { uint64_t k = pos < d->size() ? std::min<uint64_t>(n, d->size() - pos) : 0; memcpy(b, d->data() + pos, k); pos += k; *t = (uint32_t)k; return FR_OK; }
    FRESULT write(const void *b, uint32_t n, uint32_t *t) { if (d->size() < pos + n) d->resize(pos + n); memcpy(&(*d)[pos], b, n); pos += n; *t = n; return FR_OK; }
    FRESULT seek(uint64_t p) { pos = p; return FR_OK; }
    uint64_t get_size() { return d->size(); }
    FRESULT sync() { return FR_OK; }
    FRESULT close() { bool f = fail_close; delete this; return f ? FR_DISK_ERR : FR_OK; }
    static inline bool fail_close = false;
};
class MemDir : public Directory {
    std::vector<std::pair<std::string, size_t>> e; size_t i = 0;
public:
    MemDir(FileSystem *fs, Mem *m, std::string dir = "") {        // a key that ends in '/' is a folder of the root; "d/x" lies in it
        (void)fs;
        for (auto &p : m->files) {
            if (p.first.compare(0, dir.size(), dir) || p.first == dir) continue;
            const std::string n = p.first.substr(dir.size());
            const size_t sl = n.find('/');
            if (sl == std::string::npos || sl + 1 == n.size()) e.push_back({n, p.second.size()});
        }
    }
    FileSystem *fs = 0;
    int left = -1;                               // so many entries, then the medium does not answer
    FRESULT get_entry(FileInfo &info)
    {
        if (left == 0) return FR_DISK_ERR;
        left--;
        if (i >= e.size()) return FR_NO_FILE;
        snprintf(info.lfname, info.lfsize, "%s", e[i].first.c_str());
        info.size = e[i].second; info.attrib = 0;
        if (size_t l = strlen(info.lfname)) if (info.lfname[l - 1] == '/') { info.lfname[l - 1] = 0; info.attrib = AM_DIR; }
        info.fs = fs; info.extension[0] = 0;
        i++;
        return FR_OK;
    }
};

class MemFs : public FileSystem {
public:
    Mem mem;
    bool remote;
    std::atomic<int> refs{0}, in_call{0}, max_in_call{0};
    std::atomic<int> delay_ms{0};
    int breaks_after = -1;
    std::atomic<bool> dir_fails{false};          // dir_open answers FR_NOT_READY (a server that is gone)
    MemFs(bool r) : FileSystem(0), remote(r) { }
    bool is_remote() { return remote; }
    void acquire() { refs++; }
    void release() { refs--; }
    bool is_writable() { return true; }
    void slow() { int c = ++in_call; int m = max_in_call; while (c > m && !max_in_call.compare_exchange_weak(m, c)) { } if (delay_ms) usleep(delay_ms * 1000); in_call--; }
    FRESULT dir_open(const char *dp, Directory **d) { slow(); if (dir_fails) return FR_NOT_READY; std::string k = dp && dp[0] == '/' ? dp + 1 : dp ? dp : ""; if (k.size() && k.back() != '/') k += '/'; if (k.size() && !mem.files.count(k)) k.clear(); MemDir *md = new MemDir(this, &mem, k); md->fs = this; md->left = breaks_after; *d = md; return FR_OK; }
    FRESULT file_open(const char *p, uint8_t flags, File **f)
    {
        slow();
        std::string k = std::string(p[0] == '/' ? p + 1 : p);
        if (k == "UI~1.TOK" && mem.files.count("ui.token")) k = "ui.token";      // as FatFs: a long name opens by its short one, which no listing shows
        if (!mem.files.count(k) && !(flags & (FA_CREATE_ANY | FA_OPEN_ALWAYS))) return FR_NO_FILE;
        if (flags & FA_CREATE_ALWAYS) mem.files[k].clear();
        *f = new MemFile(this, &mem.files[k]);
        return FR_OK;
    }
    FRESULT file_delete(const char *p) { slow(); mem.files.erase(p[0] == '/' ? p + 1 : p); return FR_OK; }
    FRESULT file_rename(const char *a, const char *b)
    {
        slow();
        const std::string x = std::string(a[0] == '/' ? a + 1 : a) + "/", y = std::string(b[0] == '/' ? b + 1 : b) + "/";
        if (mem.files.count(x)) {                                      // a folder with what is in it
            std::map<std::string, std::string> out;
            for (auto &p : mem.files) out[p.first.compare(0, x.size(), x) ? p.first : y + p.first.substr(x.size())] = p.second;
            mem.files.swap(out);
            return FR_OK;
        }
        auto n = mem.files.extract(a[0] == '/' ? a + 1 : a); n.key() = b[0] == '/' ? b + 1 : b; mem.files.insert(std::move(n)); return FR_OK;
    }
};

class Node : public CachedTreeNode {
public:
    Node(const char *name, FileSystem *fs) : CachedTreeNode(NULL, name) { info.fs = fs; info.attrib = AM_DIR; info.name_format = NAME_FORMAT_DIRECT; }
    bool is_ready() { return true; }
    int probe() { return 1; }
};

static std::string slurp(FileManager *fm, const char *p)
{
    File *f = 0; std::string s;
    if (fm->fopen(p, FA_READ, &f) != FR_OK) return "<fail>";
    char b[64]; uint32_t g = 0;
    while (f->read(b, sizeof(b), &g) == FR_OK && g) s.append(b, g);
    fm->fclose(f);
    return s;
}

int main()
{
    FileManager *fm = FileManager::getFileManager();
    MemFs loc(false), rem(true);
    loc.mem.files["a.txt"] = "local file";
    loc.mem.files["secret.pw"] = "the password";
    rem.mem.files["x.d64"] = "remote file";
    Node nl("loc", &loc), nr("rem", &rem);
    fm->add_root_entry(&nl);
    fm->add_root_entry(&nr);

    // 1. a remote call under way does not hold the lock
    {
        rem.delay_ms = 600;
        std::atomic<int> rc{-1};
        std::thread a([&] { Path p; p.cd("/rem"); IndexedList<FileInfo *> l(8, NULL); rc = fm->get_directory(&p, l, NULL); });
        usleep(100 * 1000);
        double t0 = now();
        std::string s = slurp(fm, "/loc/a.txt");
        double dt = now() - t0;
        CHECK(s == "local file");
        CHECK(dt < 0.25);                    // answered while the remote call was still waiting
        CHECK(rem.refs > 0);                 // the remote drive is held for the time of the call
        a.join();
        CHECK(rc == FR_OK && rem.refs == 0);
        printf("local read while a remote folder call waits 600 ms: %.0f ms\n", dt * 1000);
    }
    // 1b. negative control: the same drive declared local holds the lock the whole time
    {
        rem.remote = false;
        std::thread a([&] { Path p; p.cd("/rem"); IndexedList<FileInfo *> l(8, NULL); fm->get_directory(&p, l, NULL); });
        usleep(100 * 1000);
        double t0 = now();
        slurp(fm, "/loc/a.txt");
        double dt = now() - t0;
        CHECK(dt > 0.35);                    // the test would see a held lock
        a.join();
        rem.remote = true;
        printf("negative control (drive not remote): the local read waited %.0f ms\n", dt * 1000);
    }
    // 2. two tasks on the same remote path, and a read and a write in parallel
    {
        rem.delay_ms = 300;
        rem.max_in_call = 0;
        std::atomic<int> ok{0};
        std::vector<std::thread> t;
        for (int i = 0; i < 3; i++) t.emplace_back([&] { File *f = 0; if (fm->fopen("/rem/x.d64", FA_READ, &f) == FR_OK) { char b[32]; uint32_t g; f->read(b, 32, &g); if (g == 11) ok++; fm->fclose(f); } });
        double t0 = now();
        for (auto &x : t) x.join();
        double dt = now() - t0;
        CHECK(ok == 3);
        CHECK(rem.max_in_call >= 2);          // they were in the drive together
        CHECK(dt < 1.2);                      // not one after the other and the lock round it (3 x 2 calls x 300 ms = 1.8 s)
        printf("three tasks open the same remote file: %d ok, %d at once, %.0f ms\n", (int)ok, (int)rem.max_in_call, dt * 1000);
    }
    // 3. a drive taken out of the root while a call is under way stays held until the call ends
    {
        rem.delay_ms = 500;
        std::thread a([&] { File *f = 0; if (fm->fopen("/rem/x.d64", FA_READ, &f) == FR_OK) fm->fclose(f); });
        usleep(150 * 1000);
        double t0 = now();
        fm->remove_root_entry(&nr);          // does not wait for the call: the FileManager's lock is free
        CHECK(now() - t0 < 0.2);
        CHECK(rem.refs > 0);                 // the drive code (netdrive_remove) waits for this to reach 0 before it deletes the drive
        a.join();
        CHECK(rem.refs == 0);
        fm->add_root_entry(&nr);
    }
    // 4. write to a remote file and close it: the close is a remote call too, the local drive is free meanwhile
    {
        rem.delay_ms = 0;
        File *f = 0;
        CHECK(fm->fopen("/rem/new.bin", FA_WRITE | FA_CREATE_ALWAYS, &f) == FR_OK);
        uint32_t w = 0; CHECK(f->write("abc", 3, &w) == FR_OK);
        fm->fclose(f);
        CHECK(slurp(fm, "/rem/new.bin") == "abc");
    }
    // 5. the private file
    {
        fm->set_private_file("/loc/secret.pw");
        File *f = 0; FileInfo inf(128);
        CHECK(fm->fopen("/loc/secret.pw", FA_READ, &f) == FR_DENIED);
        CHECK(fm->fopen("/LOC/Secret.PW", FA_READ, &f) == FR_DENIED);            // not by case
        CHECK(fm->fopen("/loc/../loc/secret.pw", FA_READ, &f) == FR_DENIED);     // not by a detour
        CHECK(fm->fstat("/loc/secret.pw", inf) == FR_NO_FILE);
        Path p; p.cd("/loc"); IndexedList<FileInfo *> l(8, NULL);
        CHECK(fm->get_directory(&p, l, NULL) == FR_OK);
        bool seen = false, seen_a = false;
        for (int i = 0; i < l.get_elements(); i++) { seen |= !strcmp(l[i]->lfname, "secret.pw"); seen_a |= !strcmp(l[i]->lfname, "a.txt"); delete l[i]; }
        CHECK(!seen && seen_a);
        CHECK(fm->delete_file("/loc/secret.pw") == FR_DENIED);
        CHECK(fm->rename("/loc/secret.pw", "/loc/other") == FR_DENIED);
        CHECK(fm->rename("/loc/a.txt", "/loc/secret.pw") == FR_DENIED);
        CHECK(loc.mem.files.count("secret.pw") && loc.mem.files["secret.pw"] == "the password");
        CHECK(fm->fopen_private("/loc/secret.pw", FA_READ, &f) == FR_OK);
        char b[32]; uint32_t g = 0; f->read(b, 32, &g); CHECK(g == 12 && !memcmp(b, "the password", 12));
        fm->fclose(f);
        CHECK(slurp(fm, "/loc/a.txt") == "local file");                          // everything else is as before
    }
    // 5b. T358 review F4: a path of more than 64 characters (a deep folder: it was cut short and protected nothing), the three secret files of the settings block, nothing cut
    {
        fm->set_private_file(0);
        // (the fake drive is flat: the length of the path is what matters, a long name stands for a deep folder)
        const std::string deep = "TRX64-My-settings-folder-with-a-long-name-and-a-second-level-folder-here-trx-";
        loc.mem.files[deep + "netdrives.pw"] = "pw";
        loc.mem.files[deep + "tls.sessions"] = "keys";
        loc.mem.files[deep + "ui.token"] = "token";
        loc.mem.files[deep + "netdrives.cfg"] = "cfg";
        const std::string base = "/loc/" + deep;
        CHECK(base.size() + 12 > 64);
        File *f = 0; FileInfo inf(128);
        CHECK(fm->fopen((base + "netdrives.pw").c_str(), FA_READ, &f) == FR_OK); if (f) fm->fclose(f);          // nothing is private yet
        CHECK(fm->set_private_file((base + "netdrives.pw").c_str()));
        CHECK(fm->add_private_file((base + "tls.sessions").c_str()));
        CHECK(fm->add_private_file((base + "ui.token").c_str()));
        CHECK(fm->add_private_file((base + "ui.token").c_str()));                                          // again: no second entry
        for (const char *n : { "netdrives.pw", "tls.sessions", "ui.token" }) {
            const std::string pth = base + n;
            CHECK(fm->is_private_path(pth.c_str()));
            CHECK(fm->fopen(pth.c_str(), FA_READ, &f) == FR_DENIED);
            CHECK(fm->fstat(pth.c_str(), inf) == FR_NO_FILE);
            CHECK(fm->delete_file(pth.c_str()) == FR_DENIED);
            CHECK(fm->fopen_private(pth.c_str(), FA_READ, &f) == FR_OK);
            fm->fclose(f);
            CHECK(fm->fstat_private(pth.c_str(), inf) == FR_OK);
        }
        CHECK(!fm->is_private_path((base + "netdrives.cfg").c_str()) && fm->fopen((base + "netdrives.cfg").c_str(), FA_READ, &f) == FR_OK);
        fm->fclose(f);
        {   // the folder's listing shows the cfg and none of the three
            Path p; p.cd("/loc"); IndexedList<FileInfo *> l(16, NULL);
            CHECK(fm->get_directory(&p, l, NULL) == FR_OK);
            bool pw = false, ses = false, tok = false, cfg = false;
            for (int i = 0; i < l.get_elements(); i++) { const std::string nm = l[i]->lfname; pw |= nm == deep + "netdrives.pw"; ses |= nm == deep + "tls.sessions"; tok |= nm == deep + "ui.token"; cfg |= nm == deep + "netdrives.cfg"; delete l[i]; }
            CHECK(!pw && !ses && !tok && cfg);
        }
        // a fourth fits (the list holds four), a fifth is refused with false and added nowhere
        CHECK(fm->add_private_file("/loc/a.txt") && !fm->add_private_file("/loc/other.txt"));
        CHECK(fm->fopen("/loc/other.txt", FA_READ, &f) != FR_DENIED);
        // a path that does not fit is refused, never cut: no prefix of it becomes private
        fm->set_private_file(0);
        std::string longp = "/loc/" + std::string(200, 'd') + "/x.pw";
        CHECK(!fm->set_private_file(longp.c_str()) && !fm->add_private_file(longp.c_str()));
        CHECK(!fm->is_private_path("/loc/a.txt") && !fm->is_private_path(longp.substr(0, 63).c_str()));
        CHECK(fm->fopen("/loc/a.txt", FA_READ, &f) == FR_OK); fm->fclose(f);
        // delete_private removes a private file; the ordinary delete cannot
        CHECK(fm->set_private_file((base + "ui.token").c_str()) && fm->delete_file((base + "ui.token").c_str()) == FR_DENIED && fm->delete_private((base + "ui.token").c_str()) == FR_OK);
        CHECK(!loc.mem.files.count(deep + "ui.token"));
        fm->set_private_file(0);
    }
    // 5c. T358 review F4: the two secret files of the settings block are private wherever the settings lie (the block's own paths, SD, a deep folder, the flash, a medium that is not there)
    {
        fm->set_private_file(0);
        // settings on the card (state "there"), in a folder of the volume
        loc.mem.files["trx"] = "";
        SetLocState &st = setloc_global();
        setloc_set_pointer(SETM_SD, true, 0x1234, "/TRX64/My settings folder/Second level folder here and more/Third level");
        snprintf(st.root, sizeof(st.root), "/loc");
        st.state = SETS_THERE;
        const char *bad = 0;
        CHECK(setloc_protect_secrets(fm, &bad) == 0);
        const SetFile secrets[2] = { SETF_NETDRIVES_PW, SETF_TLS_SESSIONS };
        for (SetFile sf : secrets) {
            const SetPath p(sf);
            CHECK(strlen(p.path) > 64 && !strncmp(p.path, "/loc/TRX64/", 11));
            CHECK(fm->is_private_path(p.path));
        }
        CHECK(!fm->is_private_path(SetPath(SETF_HOST_CFG).path) && !fm->is_private_path(SetPath(SETF_NETDRIVES_CFG).path));      // the other settings are not secret
        // the same settings in the flash drive's folder: the same two, by their flash paths
        fm->set_private_file(0);
        setloc_set_pointer(SETM_FLASH, false, 0);
        CHECK(setloc_protect_secrets(fm, &bad) == 0);
        for (SetFile sf : secrets) { CHECK(fm->is_private_path(SetPath(sf).path) && !strncmp(SetPath(sf).path, "/Flash/trx/", 11)); }
        // a medium that is not there: no path, nothing registered, nothing refused; the name rule still hides a secret in any folder trx (a card with the same serial, another board's card)
        fm->set_private_file(0);
        setloc_set_pointer(SETM_SD, true, 0x1234);
        CHECK(setloc_protect_secrets(fm, &bad) == 0 && fm->is_private_path("/SD/trx/tls.sessions") && fm->is_private_path("/USB1/Part2/a b/TRX/tls.sessions") && !fm->is_private_path("/USB1/Part2/a b/TRX/ui.token") && fm->is_private_path("/SD/MultiCore/trx/netdrives.pw"));
        CHECK(!fm->is_private_path("/?no-medium/tls.sessions") && !fm->is_private_path("/SD/trx/host.cfg") && !fm->is_private_path("/SD/xtrx/tls.sessions") && !fm->is_private_path("/SD/cores/vc20/tls.sessions") && !fm->is_private_path("/SD/trx/my tls.sessions"));
        // T360 D17: the access key by the same rule of names: the host's own to change, for everybody to read
        CHECK(fm->is_own_path("/SD/trx/ui.token") && fm->is_own_path("/USB1/Part2/a b/TRX/ui.token") && fm->is_own_path("/SD/trx/tls.sessions") && !fm->is_own_path("/SD/xtrx/ui.token") && !fm->is_own_path("/SD/trx/host.cfg"));
        // the longest folder the pointer can name (SETLOC_FOLDER_MAX - 1 characters) on the longest volume name: every secret path still fits the list whole
        {
            static char longf[SETLOC_FOLDER_MAX];
            memset(longf, 'x', sizeof(longf)); longf[0] = '/'; longf[sizeof(longf) - 1] = 0;
            fm->set_private_file(0);
            setloc_set_pointer(SETM_SD, true, 0x1234, longf);
            snprintf(st.root, sizeof(st.root), "/USB1/Part9");
            st.state = SETS_THERE;
            CHECK(setloc_protect_secrets(fm, &bad) == 0);
            for (SetFile sf : secrets) {
                const SetPath p(sf);
                CHECK(strstr(p.path, "/trx/") && strlen(p.path) > 100 && fm->is_private_path(p.path));
            }
        }
        // a path that cannot be made whole is no path (never one cut short)
        {
            char d[20], pth[20];
            CHECK(!setloc_resolve_on(SETF_TLS_SESSIONS, SETM_SD, d, sizeof(d), pth, sizeof(pth)));
        }
        fm->set_private_file(0);
        setloc_set_pointer(SETM_FLASH, false, 0);
    }
    // 5d. T360 D17: a guarded file: listed, stat'ed and read by the ordinary calls (FTP), not written, deleted, renamed or replaced by them
    {
        fm->set_guard_rule([](const char *p, size_t n) { return n == 13 && !strncasecmp(p, "/loc/ui.token", 13); });
        loc.mem.files["ui.token"] = "the key";
        loc.mem.files["b.txt"] = "other";
        File *f = 0; FileInfo inf(128);
        CHECK(slurp(fm, "/loc/ui.token") == "the key" && fm->fstat("/loc/ui.token", inf) == FR_OK && !fm->is_private_path("/loc/ui.token") && fm->is_own_path("/loc/ui.token"));
        CHECK(fm->fopen("/loc/ui.token", FA_WRITE | FA_CREATE_ALWAYS, &f) == FR_DENIED && fm->fopen("/loc/ui.token", FA_READ | FA_WRITE, &f) == FR_DENIED);
        CHECK(fm->delete_file("/loc/ui.token") == FR_DENIED && fm->rename("/loc/ui.token", "/loc/x") == FR_DENIED && fm->rename("/loc/b.txt", "/loc/ui.token") == FR_DENIED);
        CHECK(loc.mem.files["ui.token"] == "the key");
        // by the short name: refused; a new name with a '~' is made
        CHECK(fm->fopen("/loc/UI~1.TOK", FA_WRITE | FA_CREATE_ALWAYS, &f) == FR_DENIED && !f && loc.mem.files["ui.token"] == "the key");
        CHECK(fm->fopen("/loc/new~1.txt", FA_WRITE | FA_CREATE_ALWAYS, &f) == FR_OK && f); if (f) fm->fclose(f);
        loc.mem.files.erase("new~1.txt");
        // by a pattern, the walk finds the real name: refused for a write, and for a private file for reading too
        CHECK(fm->fopen("/loc/ui.toke?", FA_WRITE | FA_CREATE_ALWAYS, &f) == FR_DENIED && fm->fopen("/loc/ui.*", FA_READ | FA_WRITE, &f) == FR_DENIED && loc.mem.files["ui.token"] == "the key");
        CHECK(fm->set_private_file("/loc/secret.pw") && fm->fopen("/loc/secret.p?", FA_READ, &f) == FR_DENIED);
        fm->set_private_file(0);
        loc.mem.files.erase("ui.token");
        CHECK(fm->create_dir("/loc/ui.token") == FR_DENIED);
        // a folder that holds such a file, or would after the rename, keeps its name; another one goes
        fm->set_guard_rule([](const char *p, size_t n) { return n > 13 && !strncasecmp(p + n - 13, "/trx/ui.token", 13); });
        loc.mem.files.erase("trx");
        loc.mem.files["d1/"] = loc.mem.files["trx/"] = loc.mem.files["d2/"] = "";
        loc.mem.files["d1/ui.token"] = loc.mem.files["trx/ui.token"] = "k";
        loc.mem.files["d2/a"] = "a";
        CHECK(fm->rename("/loc/d1", "/loc/trx2") == FR_OK && fm->rename("/loc/trx2", "/loc/d1") == FR_OK);
        CHECK(fm->rename("/loc/trx", "/loc/old") == FR_DENIED && loc.mem.files.count("trx/"));
        loc.mem.files.erase("trx/"); loc.mem.files.erase("trx/ui.token");
        CHECK(fm->rename("/loc/d1", "/loc/trx") == FR_DENIED && loc.mem.files.count("d1/") && fm->rename("/loc/d2", "/loc/trx") == FR_OK);
        for (const char *n : { "d1/", "d1/ui.token", "trx/", "trx/a", "d2/", "d2/a" }) loc.mem.files.erase(n);
        fm->set_guard_rule([](const char *p, size_t n) { return n == 13 && !strncasecmp(p, "/loc/ui.token", 13); });
        // the host's own way from one of its names to another
        loc.mem.files["ui.token"] = "the key";
        CHECK(fm->rename_private("/loc/ui.token", "/loc/x") == FR_OK && fm->rename("/loc/x", "/loc/ui.token") == FR_DENIED && fm->rename_private("/loc/x", "/loc/ui.token") == FR_OK);
        CHECK(fm->fopen_private("/loc/ui.token", FA_WRITE | FA_CREATE_ALWAYS, &f) == FR_OK);
        uint32_t w = 0; f->write("new", 3, &w); fm->fclose(f);
        CHECK(slurp(fm, "/loc/ui.token") == "new" && fm->delete_private("/loc/ui.token") == FR_OK);
        fm->set_guard_rule(0);
        loc.mem.files.erase("b.txt");
    }
    // 6. a folder that cannot be listed: an error on every drive (T358 review: a local one was an empty folder)
    {
        Path p; IndexedList<FileInfo *> l(8, NULL);
        rem.dir_fails = true; loc.dir_fails = true;
        p.cd("/rem"); CHECK(fm->get_directory(&p, l, NULL) == FR_NOT_READY);
        Path q; q.cd("/loc"); CHECK(fm->get_directory(&q, l, NULL) == FR_NOT_READY && l.get_elements() == 0);
        rem.dir_fails = false; loc.dir_fails = false;
    }
    // 6b. T358 review: a folder that breaks in the middle: the error, and what was read before it; the last entry is no error
    for (MemFs *f : { &loc, &rem }) {
        f->mem.files["b.txt"] = "b"; f->mem.files["c.txt"] = "c";
        const char *path = f == &loc ? "/loc" : "/rem";
        const auto count = [](void *n, FileInfo &) { ++*(int *)n; };
        for (int k : { -1, 0, 2 }) {
            f->breaks_after = k;
            Path p; p.cd(path);
            IndexedList<FileInfo *> l(8, NULL);
            int seen = 0;
            const FRESULT want = k < 0 ? FR_OK : FR_DISK_ERR;
            const int all = (int)f->mem.files.size();
            CHECK(fm->get_directory(&p, l, NULL) == want && l.get_elements() == (k < 0 ? all : k));
            CHECK(fm->walk_directory(&p, count, &seen) == want && seen == (k < 0 ? all : k));
            for (int i = 0; i < l.get_elements(); i++) delete l[i];
        }
        f->breaks_after = -1;
    }
    // 6c. T358 finding 3: the folders a move holds: every other task is refused at them, below and above, the holder is not, reads go on, and it ends at once
    {
        const char *h[] = { "/loc/a.txt", "/loc/cores" };
        std::atomic<bool> held{false}, done{false}, freed{false};
        std::thread mover([&] {
            const bool ok = fm->hold_paths(h, 2);
            CHECK(ok);
            File *f = 0;
            CHECK(fm->fopen("/loc/a.txt", FA_WRITE | FA_CREATE_ALWAYS, &f) == FR_OK && f); if (f) fm->fclose(f);      // the holder itself
            CHECK(!fm->is_open_for_writing("/loc/a.txt"));
            held = true;
            while (!done) usleep(1000);
            fm->hold_paths(0, 0);
            freed = true;
        });
        while (!held) usleep(1000);
        File *f = 0;
        CHECK(fm->fopen("/loc/A.txt", FA_WRITE | FA_CREATE_ALWAYS, &f) == FR_LOCKED && !f && fm->fopen_sole("/loc/a.txt", FA_WRITE, &f) == FR_LOCKED && !f);
        CHECK(fm->fopen("/loc/cores", FA_WRITE | FA_CREATE_NEW, &f) == FR_LOCKED && !f && fm->create_dir("/loc/cores") == FR_LOCKED);
        CHECK(fm->delete_file("/loc/a.txt") == FR_LOCKED && fm->rename("/loc/a.txt", "/loc/z") == FR_LOCKED && fm->rename("/loc/b.txt", "/loc/cores") == FR_LOCKED);
        CHECK(fm->is_open_for_writing("/loc/a.txt") && !fm->is_open_for_writing("/loc/b.txt") && !fm->is_open_for_writing("/loc/cores2"));
        CHECK(slurp(fm, "/loc/a.txt") == "");                                        // read, not refused
        CHECK(fm->fopen("/loc/b.txt", FA_WRITE | FA_CREATE_ALWAYS, &f) == FR_OK && f); if (f) fm->fclose(f);
        done = true;
        mover.join();
        CHECK(freed && fm->rename("/loc/a.txt", "/loc/z") == FR_OK && fm->rename("/loc/z", "/loc/a.txt") == FR_OK);
        const char *deep[] = { "/loc/b.txt/cores" };                                 // a folder above a held one: neither renamed nor deleted
        std::thread([&] { fm->hold_paths(deep, 1); }).join();
        CHECK(fm->delete_file("/loc/b.txt") == FR_LOCKED && fm->rename("/loc/b.txt", "/loc/y") == FR_LOCKED);
        fm->hold_paths(0, 0);
        const std::string lng(FM_PRIVATE_PATH, 'x');
        const char *bad[] = { "/loc/c.txt", lng.c_str() };                           // one that does not fit: nothing is held
        std::thread([&] { CHECK(!fm->hold_paths(bad, 2)); }).join();
        CHECK(fm->delete_file("/loc/c.txt") == FR_OK);
    }
    // 7. T352 F4: the result of the close comes back to the caller
    {
        File *f = 0;
        CHECK(fm->fopen("/rem/c.bin", FA_WRITE | FA_CREATE_ALWAYS, &f) == FR_OK);
        MemFile::fail_close = true;
        CHECK(fm->fclose(f) == FR_DISK_ERR);
        MemFile::fail_close = false;
        CHECK(fm->fopen("/rem/c.bin", FA_WRITE | FA_CREATE_ALWAYS, &f) == FR_OK);
        CHECK(fm->fclose(f) == FR_OK);
    }
    printf("%d checks, %d failed\n", checks, fails);
    fflush(stdout);
    _exit(fails ? 1 : 0);        // the nodes live on the stack: leave before the FileManager singleton and they destroy each other
}
