// T389 D3, 3.2: the lists a client asks a core for (svclists.cc) and the descriptions of the base's operations (opdesc.cc), on the made-up core TEST.
#include <dirent.h>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include "appindex.h"
#include "check.h"
#include "cores.h"
#include "fakes.h"
#include "test_core.h"
#include "libfmt.h"
#include "opdesc.h"
#include "ops_glue.h"
#include "settings.h"

const CoreDesc *const core_table[] = { &testcore::desc, 0 };

static bool has(const std::string &s, const std::string &t) { return s.find(t) != std::string::npos; }

static std::string list(CoreCtx *c, const char *name, const char *query, int cap = 8000, int want = 200)
{
    static char b[8000];
    int status = 0;
    const int n = svc_list(c, name, query, b, cap, &status);
    CHECK(n > 0);
    CHECK_EQ(status, want);
    return n > 0 ? std::string(b, n) : "";
}

static const char *in_slot(CoreCtx *) { return "game.tst"; }
static const char *locked(CoreCtx *) { return "set by the machine"; }

static std::set<std::string> registered_in_source()
{
    std::set<std::string> out;
    const std::string dir = std::string(COREAPP_DIR) + "/src";
    DIR *d = opendir(dir.c_str());
    CHECK(d != 0);
    while (dirent *e = d ? readdir(d) : 0) {
        const std::string n = e->d_name;
        if (n.size() < 3 || (n.substr(n.size() - 3) != ".cc" && n.substr(n.size() - 2) != ".h")) continue;
        std::ifstream f(dir + "/" + n);
        std::stringstream s;
        s << f.rdbuf();
        const std::string t = s.str(), k = "add_op(\"";
        for (size_t p = 0; (p = t.find(k, p)) != std::string::npos; ) {
            p += k.size();
            out.insert(t.substr(p, t.find('"', p) - p));
        }
    }
    if (d) closedir(d);
    return out;
}

int main()
{
    FakeFs fs;
    FakeIo io;
    CoreCtx c;
    memset(&c, 0, sizeof(c));
    static const char *const text0[] = { "" };
    Setting set[4];
    set[0] = testcore::settings[1];
    set[0].label = "CPU speed";
    set[1] = testcore::settings[0];
    set[1].lock_state = "test.locked";
    set[1].show_state = "set.Speed == Slow";
    memset(&set[2], 0, sizeof(set[2]));
    set[2].key = "Password";
    set[2].values = text0;
    set[2].nvalues = 1;
    set[2].base = 30;
    set[2].kind = 2;
    set[3] = set[2];
    set[3].key = "Start folder";
    set[3].kind = 4;
    static const MediaSlot slots[] = { { "Slot:", "test.disk", 0, 0, 0 }, { "Tape:", "test.slot", 0, 0, 0 } };
    CoreDesc d = testcore::desc;
    d.settings = set;
    d.nsettings = 4;
    d.media = slots;
    d.nmedia = 2;
    c.desc = &d; c.io = &io; c.fs = &fs; c.started = true;
    snprintf(c.cor_path, sizeof(c.cor_path), "/sd/cores/test.cor");
    snprintf(c.cfg_path, sizeof(c.cfg_path), "/sd/cores/test/test.cfg");
    snprintf(c.config, sizeof(c.config), "Two disks");
    OpRegistry *r = ops_of(&c);
    r->add_state("test.disk", in_slot);
    r->add_state("test.locked", locked);
    c.settings = new Settings(d.settings, d.nsettings, d.store, &fs, c.cfg_path, 0);
    c.settings->load();
    c.settings->set_text(2, "hunter2");
    c.settings->set_text(3, "/sd/games");
    core_describe();

    // ---- the lists
    std::string s = list(&c, "", "");
    CHECK_STR(s.c_str(), "{\"name\":\"\",\"items\":[\"settings\",\"configs\",\"media\",\"apps\",\"files\",\"panels\"],\"next\":null}");

    s = list(&c, "settings", "");
    printf("%s\n", s.c_str());
    CHECK(has(s, "{\"key\":\"Speed\",\"title\":\"CPU speed\",\"kind\":\"choice\",\"value\":\"Normal\",\"choices\":[\"Slow\",\"Normal\",\"Fast\"],\"enabled\":true,\"visible\":true}"));
    CHECK(has(s, "{\"key\":\"Sound\",\"title\":\"Sound\",\"kind\":\"choice\",\"value\":\"On\",\"choices\":[\"Off\",\"On\"],\"enabled\":false,\"visible\":false}"));
    CHECK(has(s, "{\"key\":\"Password\",\"title\":\"Password\",\"kind\":\"secret\",\"set\":true,\"enabled\":true,\"visible\":true}") && !has(s, "hunter2"));
    CHECK(has(s, "\"kind\":\"folder\",\"value\":\"/sd/games\""));

    fs.put_text("/sd/cores/test/configs/Two disks.cfg", "[Test Settings]\n");
    fs.put_text("/sd/cores/test/configs/Alone.cfg", "[Test Settings]\n");
    s = list(&c, "configs", "");
    printf("%s\n", s.c_str());
    CHECK(has(s, "\"items\":[{\"name\":\"Alone\",\"running\":false},{\"name\":\"Two disks\",\"running\":true}],\"next\":null"));

    s = list(&c, "media", "");
    printf("%s\n", s.c_str());
    CHECK(has(s, "{\"type\":\"slot\",\"name\":\"Slot\",\"file\":\"game.tst\"},{\"type\":\"slot\",\"name\":\"Tape\",\"file\":null}"));
    CHECK(has(s, "{\"type\":\"drive\",\"name\":\"sd\",\"path\":\"/sd\",\"writable\":true,\"free\":"));    // and what is free on it (T389 W5)

    U2a3Header h;
    memset(&h, 0, sizeof(h));
    h.magic = U2A3_MAGIC;
    h.header_size = U2A3_HEADER_SIZE;
    h.format_version = U2A3_FORMAT_VERSION;
    h.kind = U2A3_KIND_APP;
    h.version = 0x00010002;
    strcpy(h.name, "unzip");
    const std::vector<uint8_t> app((uint8_t *)&h, (uint8_t *)&h + sizeof(h));
    fs.put("/sd/cores/test/apps/unzip.u2a", app);
    fs.put("/sd/cores/apps/unzip.u2a", app);
    s = list(&c, "apps", "");
    printf("%s\n", s.c_str());
    CHECK(has(s, "\"items\":[{\"name\":\"unzip\",\"version\":\"1.2\",\"path\":\"/sd/cores/test/apps/unzip.u2a\",\"apps_page\":false}],\"next\":null"));
    // T324 D15: a file whose manifest the packer wrote apps_page into has the mark in the index
    const char mark[] = "{\"apps_page\":true}";
    h.manifest_offset = sizeof(h);
    h.manifest_size = sizeof(mark);
    strcpy(h.name, "term");
    std::vector<uint8_t> shown((uint8_t *)&h, (uint8_t *)&h + sizeof(h));
    shown.insert(shown.end(), mark, mark + sizeof(mark));
    fs.put("/sd/cores/apps/term.u2a", shown);
    // D16: the list marks what is on the page: this file has the manifest's mark and no screens
    CHECK(has(list(&c, "apps", ""), "\"path\":\"/sd/cores/apps/term.u2a\",\"apps_page\":false}"));
    AppIndex idx;
    CHECK(idx.adhoc(&fs, "/sd/cores/apps/term.u2a", 0) && idx.find("term")->apps_page);
    CHECK(idx.adhoc(&fs, "/sd/cores/apps/unzip.u2a", 0) && !idx.find("unzip")->apps_page);

    fs.put_size("/sd/my games/one.tst", 1234);
    fs.put_size("/sd/my games/sub/two.tst", 1);
    s = list(&c, "files", "path=%2Fsd%2Fmy+games");
    printf("%s\n", s.c_str());
    CHECK(has(s, "{\"name\":\"one.tst\",\"dir\":false,\"size\":1234}") && has(s, "{\"name\":\"sub\",\"dir\":true"));
    CHECK(has(list(&c, "files", "path=/"), "{\"name\":\"sd\",\"dir\":true"));
    s = list(&c, "files", "path=/sd/nowhere", 8000, 404);
    printf("%s\n", s.c_str());
    CHECK(has(s, "\"msg\":\"This folder cannot be read\""));

    // ---- a list in parts: every file once
    for (int i = 0; i < 40; i++) {
        char p[40];
        snprintf(p, sizeof(p), "/sd/many/f%02d.tst", i);
        fs.put_size(p, 10);
    }
    int from = 0, parts = 0, seen = 0;
    while (from >= 0 && parts < 50) {
        char q[60];
        snprintf(q, sizeof(q), "path=/sd/many&from=%d", from);
        s = list(&c, "files", q, 700);
        for (size_t p = 0; (p = s.find("\"name\":\"f", p)) != std::string::npos; p++) seen += s.compare(p, 13, "\"name\":\"files") != 0;
        const size_t at = s.find("\"next\":");
        from = at == std::string::npos || !s.compare(at + 7, 4, "null") ? -1 : atoi(s.c_str() + at + 7);
        parts++;
    }
    CHECK_EQ(seen, 40);
    CHECK(parts > 1 && parts < 50);

    // ---- the descriptions
    char b[2000];
    int p = 0;
    CHECK(svc_put_op(&c, b, sizeof(b), &p, *r->find_op("files.copy")));
    printf("%s\n", b);
    CHECK(has(b, "\"title\":\"Copy\"") && has(b, "\"word\":\"!copy\"") && has(b, "\"job\":true"));
    p = 0;
    CHECK(svc_put_op(&c, b, sizeof(b), &p, *r->find_op("window.mount")));
    CHECK(has(b, "\"optional\":true") && has(b, "\"word\":\"/mount\""));
    std::string ops;
    for (int at = 0; at >= 0; ) {
        static char page[8000];
        CHECK(svc_ops_page(&c, at, page, sizeof(page)) > 0);
        ops += page;
        const char *nx = strstr(page, "\"next\":");
        at = nx && strncmp(nx + 7, "null", 4) ? atoi(nx + 7) : -1;
    }
    CHECK(has(ops, "\"name\":\"files.copy\"") && !has(ops, "\"name\":\"files.nop\"") && !has(ops, "\"name\":\"settings.noop\""));

    // an operation too long for a whole page: by its name, and the list goes on behind it
    ops.clear();
    int pages = 0;
    for (int at = 0; at >= 0 && pages < 500; pages++) {
        char page[240];
        CHECK(svc_ops_page(&c, at, page, sizeof(page)) > 0);
        ops += page;
        const char *nx = strstr(page, "\"next\":");
        at = nx && strncmp(nx + 7, "null", 4) ? atoi(nx + 7) : -1;
    }
    CHECK(pages < 500 && has(ops, "\"cut\":true"));
    for (int i = 0; i < r->nops(); i++) {
        if (!svc_internal(r->op_at(i)->name)) CHECK(has(ops, (std::string("\"name\":\"") + r->op_at(i)->name + "\"").c_str()));
    }

    // ---- every operation of the base has its line, and no word stands twice
    std::set<std::string> names = registered_in_source(), words;
    CHECK(names.size() > 60);
    for (int i = 0; i < r->nops(); i++) {
        if (strcmp(r->op_at(i)->owner, "test")) names.insert(r->op_at(i)->name);
    }
    for (const std::string &n : names) {
        const OpDesc *od = svc_desc(n.c_str());
        if (!od) printf("no description: %s\n", n.c_str());
        CHECK(od != 0);
        if (od && !(od->flags & OD_INTERNAL)) CHECK(od->title && od->help);
        if (od && od->word) CHECK(words.insert(od->word).second);
    }
    // T389 S1: each of the core's 72 functions (section 1.2) is there by name. C27 is the operation of a file's action, C71 the client's own search; C26 is a route (test_webcore389).
    static const char *const fn_ops[] = {
        "machine.warm_reset", "machine.cold_reset", "machine.restart", "machine.reload_roms", "board.power_cycle", "board.power_off", "machine.read_mem", "machine.write_mem",
        "machine.to_host", "window.mount", "window.eject", "sectors.mount_folder", "disk.create", "media.flush_for_core", "config.save", "config.load",
        "files.copy", "files.move", "files.delete", "files.mkdir", "files.rename", "files.set_home",
        "settings.save", "settings.discard", "settings.reset_to_host", "settings.load_file",
        "pad.map.begin", "app.open", "stream.start", "stream.stop", "wifi.toggle", "diag.save_log", "diag.clear_log", "diag.save_edid", "diag.bug_report", "tour.start",
    };
    const std::set<std::string> there = registered_in_source();
    for (const char *n : fn_ops) {
        const bool has_it = there.count(n) || r->find_op(n);                 // some register by a macro of their name (power.cc)
        if (!has_it) printf("S1: no operation %s\n", n);
        CHECK(has_it);
    }
    DONE("test_lists389");
}
