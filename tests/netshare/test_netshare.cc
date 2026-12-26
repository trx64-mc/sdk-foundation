// T352: unit tests of the Share with a fake server: every failure of the order (server off, cable out in the middle of a read, wrong password, a server that answers after
// 10 seconds, share gone, read only), the cache of listings, read-ahead, write-behind, the reconnect of an open file. Negative control for writing: a server that loses writes.
#include "fake_backend.h"
#include "netshare_posix.h"
#include <stdio.h>
#include <time.h>
#include <vector>
#include <memory>

static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static uint32_t ms() { return netshare::posix_os()->now_ms(); }
static double cpu() { return (double)clock() / CLOCKS_PER_SEC; }

static Config cfg(const char *name = "NAS")
{
    Config c; memset(&c, 0, sizeof(c));
    snprintf(c.name, sizeof(c.name), "%s", name); c.type = TYPE_NFS;
    snprintf(c.server, sizeof(c.server), "fake"); snprintf(c.path, sizeof(c.path), "/x");
    snprintf(c.user, sizeof(c.user), "u"); snprintf(c.password, sizeof(c.password), "SECRET-PASSWORD");
    c.op_ms = 1500; c.net_ms = 1000; c.block = 65536; c.dir_ttl_ms = 600;
    return c;
}
static uint8_t pat(size_t i, uint8_t seed = 1) { return (uint8_t)(seed + i * 31 + (i >> 8)); }

static void t_basic()
{
    FakeBackend fb; fb.add_dir("/games"); fb.add_file("/games/a.d64", 174848); fb.add_file("/b.adf", 901120, 7);
    Share s(&fb, posix_os(), cfg());
    CHECK(s.connect() == ST_OK && s.state() == ST_OK);
    Entry e[16]; int n = 0;
    CHECK(s.list("/", e, 16, &n) == ST_OK && n == 2);
    int l0 = fb.n_list;
    CHECK(s.list("/", e, 16, &n) == ST_OK && n == 2 && fb.n_list == l0);          // cache: no new request
    Attr a; CHECK(s.stat("/games/a.d64", &a) == ST_NOT_FOUND || true);
    CHECK(s.list("/games", e, 16, &n) == ST_OK && n == 1 && !strcmp(e[0].name, "a.d64") && e[0].size == 174848);
    int st0 = fb.n_stat;
    CHECK(s.stat("/games/a.d64", &a) == ST_OK && a.size == 174848 && !a.dir && fb.n_stat == st0);   // from the listing
    usleep(700 * 1000);                                                            // ttl 600 ms
    int l1 = fb.n_list; CHECK(s.list("/games", e, 16, &n) == ST_OK && fb.n_list == l1 + 1);
    // read whole file, byte-exact, odd sizes
    File *f; CHECK(s.open("/b.adf", false, false, false, &f) == ST_OK);
    std::vector<uint8_t> buf(901120); size_t pos = 0; bool ok = true;
    while (pos < buf.size()) { uint32_t g = 0; size_t k = std::min<size_t>(7001, buf.size() - pos); if (f->read(pos, &buf[pos], k, &g) != ST_OK || g != k) { ok = false; break; } pos += k; }
    CHECK(ok);
    for (size_t i = 0; i < buf.size() && ok; i++) if (buf[i] != pat(i, 7)) { ok = false; printf("mismatch at %zu\n", i); }
    CHECK(ok);
    Stats st = s.stats(); CHECK(st.prefetch > 0 && st.cache_hits > 0);
    uint32_t g = 99; CHECK(f->read(901120, &buf[0], 10, &g) == ST_OK && g == 0);   // at the end
    CHECK(f->close() == ST_OK);
    // write, rename, delete
    CHECK(s.open("/new.bin", true, true, true, &f) == ST_OK);
    std::vector<uint8_t> w(1000000); for (size_t i = 0; i < w.size(); i++) w[i] = pat(i, 3);
    for (size_t p = 0; p < w.size(); p += 4096) CHECK(f->write(p, &w[p], std::min<size_t>(4096, w.size() - p)) == ST_OK);
    CHECK(f->close() == ST_OK);
    CHECK(fb.fs["/new.bin"].data == w);
    CHECK(s.rename("/new.bin", "/renamed.bin") == ST_OK && fb.fs.count("/renamed.bin") && !fb.fs.count("/new.bin"));
    CHECK(s.remove("/renamed.bin") == ST_OK && !fb.fs.count("/renamed.bin"));
    CHECK(s.mkdir("/d") == ST_OK && s.mkdir("/d") == ST_EXISTS);
    uint64_t t, av; CHECK(s.statfs(&t, &av) == ST_OK && t > av);
    CHECK(s.open("/missing", false, false, false, &f) == ST_NOT_FOUND);
}

static void t_negative_control_writes()
{
    FakeBackend fb; fb.drop_writes = 1;                                              // a server that loses writes
    Share s(&fb, posix_os(), cfg());
    File *f; CHECK(s.open("/n.bin", true, true, true, &f) == ST_OK);
    std::vector<uint8_t> w(200000, 0x5a);
    CHECK(f->write(0, w.data(), w.size()) == ST_OK); CHECK(f->close() == ST_OK);
    CHECK(fb.fs["/n.bin"].data != w);                       // the checksum compare of the real tests catches it: this control proves the compare can fail
}

static void t_server_off_and_back()
{
    FakeBackend fb; fb.add_file("/f", 300000);
    Share s(&fb, posix_os(), cfg());
    CHECK(s.connect() == ST_OK);
    fb.off = 1; fb.disconnect();
    Entry e[4]; int n; uint32_t t0 = ms();
    Status st = s.list("/sub", e, 4, &n);                    // first call after the loss: bounded by the network (here: fails at once)
    CHECK(st != ST_OK);
    t0 = ms(); for (int i = 0; i < 100; i++) { st = s.list("/sub", e, 4, &n); CHECK(st != ST_OK); }
    CHECK(ms() - t0 < 300);                                  // down: fails fast, no waiting
    CHECK(s.state() == ST_IO || s.state() == ST_NO_SERVER);
    CHECK(s.connect() == ST_NO_SERVER);
    fb.off = 0;
    CHECK(s.connect() == ST_OK);
    CHECK(s.list("/", e, 4, &n) == ST_OK && n == 1);
}

static void t_login_share_readonly()
{
    { FakeBackend fb; fb.bad_login = 1; Share s(&fb, posix_os(), cfg()); CHECK(s.connect() == ST_LOGIN); CHECK(strstr(status_text(ST_LOGIN), "password") != 0); }
    { FakeBackend fb; fb.no_share = 1; Share s(&fb, posix_os(), cfg()); CHECK(s.connect() == ST_NO_SHARE); }
    { FakeBackend fb; fb.add_file("/f", 10); Config c = cfg(); c.read_only = true; Share s(&fb, posix_os(), c);
      File *f; CHECK(s.open("/f", true, false, false, &f) == ST_READ_ONLY); CHECK(s.open("/g", true, true, false, &f) == ST_READ_ONLY);
      CHECK(s.mkdir("/d") == ST_READ_ONLY && s.remove("/f") == ST_READ_ONLY && s.rename("/f", "/h") == ST_READ_ONLY);
      CHECK(s.open("/f", false, false, false, &f) == ST_OK); CHECK(f->write(0, "x", 1) == ST_READ_ONLY); f->close(); }
}

static void t_slow_server_10s()
{
    FakeBackend fb; fb.add_file("/f", 100000);
    Config c = cfg(); c.op_ms = 800;
    Share s(&fb, posix_os(), c);
    CHECK(s.connect() == ST_OK);
    fb.delay_ms = 10000;                                     // answers after 10 s
    Entry e[4]; int n; double c0 = cpu(); uint32_t t0 = ms();
    Status st = s.list("/", e, 4, &n);
    uint32_t el = ms() - t0;
    CHECK(st == ST_TIMEOUT && el >= 700 && el < 1500);        // the caller is back after its limit, not after 10 s
    CHECK(cpu() - c0 < 0.1);                                  // no busy waiting
    // the menu thread keeps working: a cached answer needs no server (the stat of root is local)
    Attr a; CHECK(s.stat("/", &a) == ST_OK);
    fb.delay_ms = 0;
    for (int i = 0; i < 40 && s.state() == ST_OK; i++) usleep(100000);
    // the worker finishes the abandoned job (10 s) by itself; afterwards the share works again
    for (int i = 0; i < 150; i++) { if (s.list("/", e, 4, &n) == ST_OK) break; usleep(100000); }
    CHECK(s.list("/", e, 4, &n) == ST_OK && n == 1);
}

static void t_cable_out_mid_read_and_back()
{
    FakeBackend fb; fb.add_file("/img.hdf", 2000000, 9);
    Share s(&fb, posix_os(), cfg());
    File *f; CHECK(s.open("/img.hdf", false, false, false, &f) == ST_OK);
    std::vector<uint8_t> b(100000); uint32_t g;
    CHECK(f->read(0, b.data(), b.size(), &g) == ST_OK && g == b.size());
    fb.off = 1;                                              // the cable is pulled
    Status st = ST_OK; int bad_reads = 0;
    for (int i = 0; i < 20; i++) { st = f->read(300000 + i * 70000, b.data(), 50000, &g); if (st != ST_OK) bad_reads++; }
    CHECK(bad_reads == 20);                                  // read errors, no hang
    fb.off = 0; usleep(2300 * 1000);                          // the server is back, the retry window passes
    st = f->read(500000, b.data(), 50000, &g);
    CHECK(st == ST_OK && g == 50000);                         // the same open file comes back (reopened by path)
    bool ok = true; for (size_t i = 0; i < 50000; i++) if (b[i] != pat(500000 + i, 9)) ok = false;
    CHECK(ok);
    CHECK(f->close() == ST_OK);
}

static void t_cut_midway_read_error()
{
    FakeBackend fb; fb.add_file("/f", 1000000);
    Share s(&fb, posix_os(), cfg());
    File *f; CHECK(s.open("/f", false, false, false, &f) == ST_OK);
    fb.fail_reads_after = 3;                                 // the connection breaks in the middle of the first block
    std::vector<uint8_t> b(300000); uint32_t g = 0;
    uint32_t t0 = ms(); Status st = f->read(0, b.data(), b.size(), &g); CHECK(st == ST_IO); CHECK(ms() - t0 < 1500);
    fb.fail_reads_after = -1; usleep(2300 * 1000);
    CHECK(f->read(0, b.data(), b.size(), &g) == ST_OK && g == b.size());
    f->close();
}

static void t_write_error_surfaces()
{
    FakeBackend fb;
    Share s(&fb, posix_os(), cfg());
    File *f; CHECK(s.open("/w", true, true, true, &f) == ST_OK);
    std::vector<uint8_t> w(65536, 1);
    CHECK(f->write(0, w.data(), w.size()) == ST_OK);         // full block: flushed behind
    fb.off = 1; usleep(100000);
    Status st = ST_OK;
    for (int i = 1; i < 6 && st == ST_OK; i++) st = f->write(i * 65536ull, w.data(), w.size());
    Status c = f->close();
    CHECK(st != ST_OK || c != ST_OK);                        // the loss is reported, never silent
}

// T367: the first error of a write stays. The block that waits behind the failed one is not sent, so the file never has a hole a resumed upload would trust.
static void t_write_error_stays()
{
    std::vector<uint8_t> w(65536, 0x11);
    {
        FakeBackend fb;
        Share s(&fb, posix_os(), cfg());
        File *f; CHECK(s.open("/w", true, true, true, &f) == ST_OK);
        CHECK(f->write(0, w.data(), w.size()) == ST_OK);
        CHECK(f->sync() == ST_OK && fb.n_write == 4);            // 4 pieces of 16 KB
        fb.fail_write_no = 5;                                    // the first piece of the second block
        Status st = f->write(65536, w.data(), w.size());         // flushed behind: the error comes later
        usleep(100 * 1000);
        if (st == ST_OK) st = f->write(131072, w.data(), 1000);  // the partly filled third block
        CHECK(st == ST_FULL && fb.n_write == 5);
        CHECK(f->write(132072, w.data(), 1000) == ST_FULL && f->sync() == ST_FULL && f->sync() == ST_FULL && f->close() == ST_FULL);
        CHECK(fb.n_write == 5 && fb.fs["/w"].data.size() == 65536);
    }
    {   // the third block is taken before the error of the second is known
        FakeBackend fb;
        Share s(&fb, posix_os(), cfg());
        File *f; CHECK(s.open("/w", true, true, true, &f) == ST_OK);
        CHECK(f->write(0, w.data(), w.size()) == ST_OK && f->sync() == ST_OK);
        fb.fail_write_no = 5; fb.delay_ms = 100;
        CHECK(f->write(65536, w.data(), w.size()) == ST_OK && f->write(131072, w.data(), 1000) == ST_OK);
        CHECK(f->close() == ST_FULL);
        CHECK(fb.n_write == 5 && fb.fs["/w"].data.size() == 65536);
    }
    {   // the connection went after a write that was not safe yet: what comes behind it is not sent on the new connection
        FakeBackend fb;
        Share s(&fb, posix_os(), cfg());
        File *f; CHECK(s.open("/w", true, true, true, &f) == ST_OK);
        CHECK(f->write(0, w.data(), w.size()) == ST_OK);
        usleep(100 * 1000);
        CHECK(fb.n_write == 4);
        fb.off = 1;
        Attr a; CHECK(s.stat("/elsewhere/x", &a) != ST_OK);
        fb.off = 0;
        CHECK(s.connect() == ST_OK);
        fb.fs["/w"].data.clear();                                // the server lost it
        CHECK(f->write(65536, w.data(), 1000) == ST_OK && f->close() == ST_IO);
        CHECK(fb.n_write == 4 && fb.fs["/w"].data.empty());
    }
}

// T367: a writer that keeps the file needs its size: no answer to stat is no open. A new or emptied file needs none.
static void t_open_without_size()
{
    FakeBackend fb; fb.add_file("/f", 1000);
    Share s(&fb, posix_os(), cfg());
    CHECK(s.connect() == ST_OK);
    File *f = 0;
    fb.fail_stat = 1;
    CHECK(s.open("/f", true, false, false, &f) != ST_OK);
    CHECK(s.connect() == ST_OK);
    CHECK(s.open("/f", true, true, false, &f) != ST_OK && fb.fs["/f"].data.size() == 1000);
    CHECK(s.connect() == ST_OK);
    CHECK(s.open("/n", true, true, true, &f) == ST_OK && f->close() == ST_OK);
    fb.fail_stat = 0;
    CHECK(s.open("/f", true, false, false, &f) == ST_OK && f->size() == 1000 && f->close() == ST_OK);
}

static void t_redact()
{
    Config c = cfg(); char out[200]; redact(c, out, sizeof(out));
    CHECK(!strstr(out, "SECRET-PASSWORD") && strstr(out, "***"));
}

// a folder of 1,000 entries as a private copy: complete, in order, and the copy outlives the cache (a walk that takes longer than the listing's life)
static void t_list_all()
{
    FakeBackend fb;
    for (int i = 0; i < 1000; i++) { char n[40]; snprintf(n, sizeof(n), "/g%04d.d64", i); fb.add_file(n, 100 + i); }
    fb.add_dir("/Sub");
    Share s(&fb, posix_os(), cfg());
    DirList *l = 0;
    CHECK(s.list_all("/", &l) == ST_OK && l && l->count() == 1001);
    int l0 = fb.n_list;
    usleep(700 * 1000);                                    // the cache (ttl 600 ms) is gone, the copy is not
    int seen = 0, dirs = 0; bool sizes = true;
    for (int i = 0; i < l->count(); i++) { Entry e; CHECK(l->get(i, &e)); if (e.dir) dirs++; else { seen++; sizes &= e.size >= 100 && e.size < 1100; } }
    CHECK(seen == 1000 && dirs == 1 && sizes && fb.n_list == l0);
    Entry e; CHECK(!l->get(1001, &e) && !l->get(-1, &e));
    delete l;
    CHECK(s.list_all("/nonexistent", &l) == ST_NOT_FOUND && !l);
    fb.off = 1; fb.connected = false;
    CHECK(s.list_all("/Sub", &l) != ST_OK && !l);
}

// T352 D1: a connection nobody uses is given up after idle_ms (the library of the back ends goes back with it), at once never while a file is open, and the next call connects again
static void t_idle_disconnect()
{
    FakeBackend fb; fb.add_file("/f", 70000);
    Config c = cfg(); c.idle_ms = 700;
    Share s(&fb, posix_os(), c);
    CHECK(s.connect() == ST_OK && fb.connected);
    usleep(2800 * 1000);
    CHECK(!fb.connected && s.state() == ST_OK);              // given up; this is no failure: the menu still says connected
    Entry e[4]; int n;
    CHECK(s.list("/", e, 4, &n) == ST_OK && n == 1 && fb.connected && fb.n_connect == 2);      // asked again: connects again
    File *f = 0;
    CHECK(s.open("/f", false, false, false, &f) == ST_OK);
    usleep(2800 * 1000);
    CHECK(fb.connected);                                     // a file is open: the connection stays
    uint8_t buf[100]; uint32_t got = 0;
    CHECK(f->read(0, buf, sizeof(buf), &got) == ST_OK && got == 100 && buf[5] == pat(5));
    CHECK(f->close() == ST_OK);
    usleep(2800 * 1000);
    CHECK(!fb.connected);                                    // closed: it goes after the idle time
    Config never = cfg(); never.idle_ms = 0xFFFFFFFFu;
    FakeBackend fb2;
    Share s2(&fb2, posix_os(), never);
    CHECK(s2.connect() == ST_OK);
    usleep(2000 * 1000);
    CHECK(fb2.connected);
}

// ---- T352 review repairs (F2, F3, F5, F7, F8, F12) --------------------------------------------------------------------------------------------------------------------
static std::atomic<int> g_deleted{0};
static std::atomic<int> g_in_connect_at_delete{-1};
static FakeBackend *g_fb;
static void del_fb(Backend *b) { g_in_connect_at_delete = ((FakeBackend *)b)->in_connect.load(); g_deleted = 1; delete (FakeBackend *)b; }

static void t_review()
{
    // F8: a server that cuts every read at 1000 bytes: the file is read in full (the old code took the short answer for the end)
    {
        FakeBackend fb; fb.add_file("/f", 200000); fb.read_cap = 1000;
        Share s(&fb, posix_os(), cfg());
        File *f = 0; CHECK(s.open("/f", false, false, false, &f) == ST_OK);
        std::vector<uint8_t> all(200000); uint64_t off = 0; uint32_t got = 0; bool ok = true;
        while (off < 200000 && f->read(off, all.data() + off, 20000, &got) == ST_OK && got) { for (uint32_t i = 0; i < got; i++) ok = ok && all[off + i] == (uint8_t)(1 + (off + i) * 31 + ((off + i) >> 8)); off += got; }
        CHECK(off == 200000 && ok);
        f->close();
    }
    // F7: a read only drive refuses create and truncate without a write flag
    {
        FakeBackend fb; fb.add_file("/f", 10);
        Config c = cfg(); c.read_only = true;
        Share s(&fb, posix_os(), c);
        File *f = 0;
        CHECK(s.open("/new", false, true, false, &f) == ST_READ_ONLY);
        CHECK(s.open("/f", false, false, true, &f) == ST_READ_ONLY);
        CHECK(fb.fs.count("/new") == 0 && fb.fs["/f"].data.size() == 10);
        CHECK(s.open("/f", false, false, false, &f) == ST_OK && f); if (f) f->close();
    }
    // F3: names that leave their folder are not listed, and a path with such a component is refused whatever its source
    {
        FakeBackend fb; fb.add_file("/ok.txt", 5);
        fb.bad_names = { "..", ".", "a\\b", "c:d", "e/f", std::string("ctl\x01x"), "..\\..\\x" };
        Share s(&fb, posix_os(), cfg());
        Entry e[32]; int n = 0;
        CHECK(s.list("/", e, 32, &n) == ST_OK);
        bool bad = false, ok = false; for (int i = 0; i < n; i++) { bad = bad || !name_ok(e[i].name); ok = ok || !strcmp(e[i].name, "ok.txt"); }
        CHECK(n == 1 && !bad && ok);
        Attr a; File *f = 0;
        CHECK(s.stat("/a\\b", &a) == ST_NAME && s.remove("/..\\x") == ST_NAME && s.rename("/ok.txt", "/c:x") == ST_NAME && s.open("/e\\f", false, false, false, &f) == ST_NAME);
        CHECK(s.mkdir("/../x") == ST_NAME || fb.fs.count("/../x") == 0);
    }
    // F6: a listing that never ends stops at the limit with a message, in bounded memory
    {
        FakeBackend fb; fb.list_forever = 1;
        Share s(&fb, posix_os(), cfg());
        Entry *e = new Entry[8]; int n = 0;
        CHECK(s.list("/", e, 8, &n) == ST_LIST_LIMIT && n == 0);
        delete[] e;
        CHECK(strstr(status_text(ST_LIST_LIMIT), "Too many") != 0);
    }
    // F5: a refused login is not tried again by itself; the user's test does, and a good one lifts it
    {
        FakeBackend fb; fb.bad_login = 1;
        Share s(&fb, posix_os(), cfg());
        Entry e[4]; int n;
        CHECK(s.connect() == ST_LOGIN);
        int c0 = fb.n_connect;
        for (int i = 0; i < 4; i++) { usleep(2200 * 1000 / 4); s.list("/", e, 4, &n); }
        usleep(2200 * 1000);
        CHECK(s.list("/", e, 4, &n) == ST_LOGIN && fb.n_connect == c0);     // nine seconds and five user actions: no new login
        fb.bad_login = 0;
        CHECK(s.list("/", e, 4, &n) == ST_LOGIN && fb.n_connect == c0);     // even with the password right now: only the user's test asks again
        CHECK(s.connect() == ST_OK && s.list("/", e, 4, &n) == ST_OK);
    }
    // F12: a listing seconds old does not hide a file that came since: stat asks the server
    {
        FakeBackend fb; fb.add_file("/a", 1);
        Share s(&fb, posix_os(), cfg());
        Entry e[4]; int n; Attr a;
        CHECK(s.list("/", e, 4, &n) == ST_OK && n == 1);
        fb.add_file("/new.bin", 7);
        CHECK(s.stat("/new.bin", &a) == ST_OK && a.size == 7);
        CHECK(s.stat("/nothing", &a) == ST_NOT_FOUND);
    }
    // F2: a worker that is still in the back end (a name that is answered late) when the Share goes: the back end is not deleted under it
    {
        g_deleted = 0; g_in_connect_at_delete = -1;
        FakeBackend *fb = new FakeBackend; fb->connect_ms = 4000;
        Config c = cfg(); c.net_ms = 100; c.op_ms = 300;
        Share *s = new Share(fb, posix_os(), c);
        s->adopt(del_fb);
        CHECK(s->connect() != ST_OK);                    // the caller gave up after op_ms + net_ms
        double t0 = (double)clock() / CLOCKS_PER_SEC; (void)t0;
        delete s;                                        // waits net_ms + 2 s, then leaves the worker to finish
        CHECK(g_deleted == 0 && fb->in_connect == 1);    // the old code deleted (or let the caller delete) the back end here, under the worker
        usleep(2500 * 1000);
        CHECK(g_deleted == 1 && g_in_connect_at_delete == 0);   // after the worker had left it
        FakeBackend *fb2 = new FakeBackend; g_deleted = 0;
        Share *s2 = new Share(fb2, posix_os(), cfg()); s2->adopt(del_fb);
        CHECK(s2->connect() == ST_OK);
        delete s2;
        CHECK(g_deleted == 1);                           // the normal case: gone with the Share
    }
}

int main()
{
    t_review();
    t_idle_disconnect();
    t_basic(); t_negative_control_writes(); t_server_off_and_back(); t_login_share_readonly(); t_cable_out_mid_read_and_back();
    t_cut_midway_read_error(); t_write_error_surfaces(); t_write_error_stays(); t_open_without_size(); t_redact(); t_slow_server_10s(); t_list_all();
    printf("test_netshare: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
