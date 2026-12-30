// T389 D10, D11, S10: the list `panels` of a core: its own from record 12 ([[panel]], [[command]] as tools/descrec.py writes them), else MACHINE and MEDIA.
#include <string>
#include "check.h"
#include "cores.h"
#include "fakes.h"
#include "test_core.h"
#include "ops_glue.h"
#include "panels.h"
#include "opdesc.h"
#include "settings.h"

const CoreDesc *const core_table[] = { &testcore::desc, 0 };

static bool has(const std::string &s, const std::string &t) { return s.find(t) != std::string::npos; }
static const char *disk(CoreCtx *) { return "/sd/games/game.tst"; }
static const char *addr(CoreCtx *) { return "49152"; }

static std::string panels(CoreCtx *c)
{
    static char b[8000];
    int status = 0;
    const int n = svc_list(c, "panels", "", b, sizeof(b), &status);
    CHECK(n > 0);
    CHECK_EQ(status, 200);
    return n > 0 ? std::string(b, n) : "";
}

int main()
{
    FakeFs fs;
    FakeIo io;
    CoreCtx c;
    memset(&c, 0, sizeof(c));
    core_describe();                                               // as uiapp.cc does at the start
    static const MediaSlot slots[] = { { "Slot:", "test.disk", 0, 0, 0 } };
    CoreDesc d = testcore::desc;
    d.media = slots;
    d.nmedia = 1;
    c.desc = &d; c.io = &io; c.fs = &fs;
    snprintf(c.core_version, sizeof(c.core_version), "1.2.3");
    OpRegistry *r = ops_of(&c);
    r->add_state("test.disk", disk);
    r->add_state("test.pc", addr);
    c.settings = new Settings(d.settings, d.nsettings, d.store, &fs, "/sd/t.cfg", 0);

    std::string s = panels(&c);                                     // none of its own
    CHECK(has(s, "\"title\":\"MACHINE\""));
    CHECK(has(s, "1.2.3\""));
    CHECK(has(s, "\"title\":\"MEDIA\""));
    CHECK(has(s, "{\"label\":\"Slot\",\"value\":\"game.tst\"}"));

    static const char ui[] = "trxui 1\npanel\tEXAMPLE\nrow\tDisk\ts\ttest.disk\t0\nrow\tPC\ts\ttest.pc\t4\nrow\tSpeed\tk\tSpeed\t0\nrow\tGone\ts\tno.such\t0\n"
                             "command\texample.save\tSave the picture\tWrites the picture of the machine into a file.\t/shot\n";
    char why[160] = "";
    CHECK_EQ(uix_load(ui, (int)sizeof(ui) - 1, why, sizeof(why)), 0);
    s = panels(&c);
    CHECK(has(s, "\"title\":\"EXAMPLE\""));
    CHECK(!has(s, "MACHINE"));
    CHECK(has(s, "{\"label\":\"Disk\",\"value\":\"game.tst\"}"));    // a path is shown as the file's name
    CHECK(has(s, "{\"label\":\"PC\",\"value\":\"C000\"}"));
    CHECK(has(s, "{\"label\":\"Gone\",\"value\":null}"));
    CHECK(has(s, "\"label\":\"Speed\",\"value\":\""));
    const OpDesc *od = svc_desc("example.save");
    CHECK(od != 0);
    if (od) {
        CHECK_STR(od->title, "Save the picture");
        CHECK_STR(od->word, "/shot");
    }
    CHECK_EQ(uix_load("nonsense", 8, why, sizeof(why)), -1);
    DONE("test_panels389");
}
