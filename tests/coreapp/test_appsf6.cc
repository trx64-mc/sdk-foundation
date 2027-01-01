// T324 D16, S19: F6 in a core is the applications that ask to be shown: one area with one tab, a row each, by the rule of the host's page; without one there is no area.
//
//   test_appsf6 DIR       (DIR holds page.u2a plain.u2a new.u2a, packed by run.sh)
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "check.h"
#include "cores.h"
#include "ops_glue.h"
#include "fakes.h"
#include "test_core.h"
#include "appindex.h"
#include "bundle.h"
#include "descrec.h"
#include "menutree.h"

const CoreDesc *const core_table[] = { &testcore::desc, 0 };

static std::vector<uint8_t> slurp(const std::string &p)
{
    std::ifstream f(p.c_str(), std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    const std::string t = s.str();
    return std::vector<uint8_t>(t.begin(), t.end());
}

// A route of a core's own, as the SDK's example has it (app/sdkpkg/example/app/desc.toml): one area on F1, no F6.
static const SkelTab own_tab[] = { { "example", "Example", 1, TW_INFO, 0 } };
static const SkelArea own_areas[] = { { "F1", "Example", false, own_tab, 1 }, { "F7", "APP", false, own_tab, 1 } };

// The menu of a core whose apps folder holds `files`: the dump of the merged tree. `route`: the core has the route above.
static std::string menu_of(const std::string &dir, const std::vector<const char *> &files, int *pages, bool route = false)
{
    static FakeFs *fs;
    static FakeIo io;
    delete fs;
    fs = new FakeFs;
    for (const char *f : files) {
        fs->put(std::string("/sd/cores/apps/") + f, slurp(dir + "/" + f));
    }
    CoreCtx c;
    memset(&c, 0, sizeof(c));
    c.desc = &testcore::desc;
    c.fs = fs;
    c.io = &io;
    static AppIndex idx;
    idx.clear();
    char folders[1][APP_PATH_MAX] = { "/sd/cores/apps" };
    idx.scan(fs, folders, 1, 0);
    *pages = idx.page_count();
    static BundleExtras x;
    static DescRecord own;
    memset(&own, 0, sizeof(own));
    own.has_route = true;
    own.skel.areas = own_areas;
    own.skel.nareas = 2;
    x.desc = route ? &own : 0;
    static CoreDesc merged;
    static MenuMerge mm;
    CHECK_EQ(bundle_merge(&c, &testcore::desc, &x, 0, 0, &merged, &mm, &idx), 0);
    static MenuTree t;
    menu_build(&merged, &t, true, &mm);
    static char buf[16384];
    menu_dump(&merged, &t, buf, sizeof(buf));
    return buf;
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    const std::string dir = argv[1];
    int pages = -1;
    // one application asks: the area F6 with its row; one that does not ask and one of a newer base are not on it
    std::string d = menu_of(dir, { "page.u2a", "plain.u2a", "new.u2a" }, &pages);
    printf("%s\n", d.c_str());
    CHECK_EQ(pages, 1);
    CHECK(d.find("area F6 " APPS_PAGE_TITLE) != std::string::npos);
    CHECK(d.find("node page") != std::string::npos);
    CHECK(d.find("node plain") == std::string::npos && d.find("node new") == std::string::npos);
    // none asks: no area F6
    d = menu_of(dir, { "plain.u2a", "new.u2a" }, &pages);
    CHECK_EQ(pages, 0);
    CHECK(d.find("area F6") == std::string::npos);
    d = menu_of(dir, {}, &pages);
    CHECK(d.find("area F6") == std::string::npos);
    // a core with a route of its own (the example's): the area goes in between F5 and F7; without an application the route is as it was
    d = menu_of(dir, { "page.u2a" }, &pages, true);
    printf("%s\n", d.c_str());
    CHECK(d.find("node page") != std::string::npos);
    CHECK(d.find("area F1") < d.find("area F6 " APPS_PAGE_TITLE) && d.find("area F6 " APPS_PAGE_TITLE) < d.find("area F7"));
    d = menu_of(dir, { "plain.u2a" }, &pages, true);
    CHECK(d.find("area F6") == std::string::npos && d.find("area F7") != std::string::npos);
    DONE("test_appsf6");
}
