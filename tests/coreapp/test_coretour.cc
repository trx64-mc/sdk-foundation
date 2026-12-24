// T299 S4, S29 (P3, D12, D13): a core plays its own tour over its live menu. The tour file is found beside the .cor (the core's folder on the card) and in its .cor
// (record 8); it plays by itself at the first start (no settings file yet) and not at the second; F8's row "Menu tour" plays it again; RETURN goes on, a key the
// step does not take only says which key works, the waited key acts for real and the step goes on, <- (ESC) ends. No per-core code: the made-up core TEST of test_core.h.
// Happy path only (coordinator brief 2026-12-12).  argv[1] = the bundles of tests/coreapp/gen_bundle.py (tour.cor)
#include <string>
#include <vector>
#include "check.h"
#include "model_grid.h"
#include "fakes.h"
#include "test_core.h"
#include "contrib.h"
#include "menuctl.h"
#include "ops_glue.h"
#include "keyboard.h"
#include "coretour.h"
#include "instfiles.h"

const CoreDesc *const core_table[] = { &testcore::desc, 0 };

struct Host : MenuHost {
    void info(int, char *out, int) { out[0] = 0; }
    bool return_to_host(char *msg, int n) { snprintf(msg, n, "no"); return false; }
};

static std::vector<uint8_t> slurp(const std::string &p)
{
    std::vector<uint8_t> b;
    FILE *f = fopen(p.c_str(), "rb");
    if (!f) return b;
    uint8_t buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) b.insert(b.end(), buf, buf + n);
    fclose(f);
    return b;
}

static const char *CARD_TOUR =
    "title = \"Card tour\"\n"
    "[[step]]\ntype = \"mark\"\ngoto = \"F1\"\nanchor = \"row:sel\"\ntext = [\"Each row is part of the machine.\"]\n"
    "[[step]]\ntype = \"do\"\nanchor = \"nav:F8\"\nwait = [\"area:8\"]\nallow = [\"move\"]\ntext = [\"Press F8 for the system page.\"]\n"
    "[[step]]\ntype = \"mark\"\nanchor = \"title\"\ntext = [\"This is the system page.\"]\n";

struct Rig {
    FakeIo io; Host host; CoreCtx c; Settings *st; Video *vid; MenuCtl *m; CoreDesc merged; MenuMerge *mm; PxRec px;
    FakeFs &fs;
    explicit Rig(FakeFs &f, const char *cor) : fs(f)
    {
        memset(&c, 0, sizeof(c));
        c.desc = &testcore::desc; c.io = &io; c.fs = &fs;
        snprintf(c.cor_path, sizeof(c.cor_path), "%s", cor);
        c.cor_file = core_file_from_cor;
        snprintf(c.settings_path, sizeof(c.settings_path), "/usb0/cores/test/test.cfg");
        OpRegistry *reg = ops_of(&c);
        reg->contributor("t");
        mm = new MenuMerge;
        contrib_merge(&testcore::desc, 0, 0, 0, 0, reg, &merged, mm);
        c.desc = &merged; c.merge = mm;
        st = new Settings(merged.settings, merged.nsettings, testcore::desc.store, &fs, "/usb0/cores/test/test.cfg", 0);
        st->load();
        c.settings = st;
        vid = new Video(testcore::desc.video, &px, &io);
        c.video = vid;
        m = new MenuCtl(&c, &host);
        m->rebuild();                                                  // as run.cc after the merge: it looks for the core's tour
    }
    ~Rig() { delete m; delete mm; delete st; delete vid; delete c.ops; }
    bool first_start() { return coretour_first_start(&c); }          // run.cc's test, the same function
    std::string foot() { char b[240]; m->footer_legend(b, sizeof(b)); return b; }
    int row_of(const char *label)
    {
        for (int i = 0; i < m->rows(); i++) { char l[96], v[96]; bool a; m->row(i, l, sizeof(l), v, sizeof(v), &a); if (!strcmp(l, label)) return i; }
        return -1;
    }
};

int main(int argc, char **argv)
{
    const std::string dir = argc > 1 ? argv[1] : ".";
    {   // P11: the core app's names - a key a tour may not pass is dropped with its line (S13), an anchor of the host's grammar the core has not is too; the item anchor is the UI service's id
        const char *t = "[[step]]\ntype = \"do\"\ntitle = \"T\"\nwait = [\"return\", \"area:3\"]\nanchor = \"key:entry.default\"\n[[step]]\ntype = \"mark\"\ntitle = \"U\"\nanchor = \"item:set:speed\"\ngoto = \"F5/nosuch\"\n";
        static TourFlow f;
        char why[120];
        CHECK(tour_parse(t, (int)strlen(t), coretour_app(), &f, why, sizeof(why)));
        CHECK_EQ(f.n, 2);
        CHECK_EQ(f.step[0].nwait, 1);
        CHECK_STR(f.step[0].wait[0], "area:3");
        CHECK_STR(f.step[0].anchor, "");
        CHECK_STR(f.step[1].anchor, "item:set:speed");
        CHECK_STR(f.step[1].go, "F5/nosuch");
        CHECK_EQ(f.nwarn, 2);
        for (int i = 0; i < f.nwarn; i++) printf("T299 S13 core line %d: %s; the step runs without it\n", f.warn[i].line, f.warn[i].why);
    }
    {   // no tour: no row, nothing plays
        FakeFs fs;
        fs.put_size("/usb0/cores/test.cor", 64);
        Rig r(fs, "/usb0/cores/test.cor");
        CHECK(!r.m->tour_have());
        r.m->tour_first_start(r.first_start());
        CHECK(!r.m->tour_due());
        CHECK(!r.m->tour_start());
    }
    {   // S4: the tour beside the .cor (the core's folder on the card): the first start plays it by itself, the keys walk it
        FakeFs fs;
        fs.put_size("/usb0/cores/test.cor", 64);
        fs.put_text("/usb0/cores/test/tours/menu.toml", CARD_TOUR);
        Rig r(fs, "/usb0/cores/test.cor");
        CHECK(r.m->tour_have());
        CHECK(r.first_start());
        r.m->tour_first_start(r.first_start());
        CHECK(r.m->tour_due());
        r.m->open();
        r.m->pump(true);                                               // the first quiet pass of the open menu
        CHECK(r.m->tour_open() && !r.m->tour_due());
        MenuCtl::TourView v;
        CHECK(r.m->tour_view(&v));
        CHECK_STR(v.title, "Card tour");
        CHECK_STR(v.pos, "1/3");
        CHECK_STR(v.anchor, "row:sel");
        CHECK_STR(r.foot().c_str(), "RETURN next    LEFT back    <- ends");   // S19: the keys of a mark step
        printf("T299 S4 card tour, step 1: \"%s\" %s, keys: %s\n", v.title, v.pos, r.foot().c_str());
        CHECK(!r.first_start());                                       // the first start's tour leaves the settings file: the next start is not a first start
        const int a0 = r.m->area();
        r.m->key(KEY_RETURN);                                          // D6: next, never the view's RETURN
        CHECK(r.m->tour_view(&v) && !strcmp(v.pos, "2/3"));
        CHECK_STR(r.foot().c_str(), "UP/DOWN select    F8 System    RETURN skip    LEFT back    <- ends");   // S19: the passed key, the waited one with its area's name (R6), skip; back is <- (T307 D4)
        printf("T299 S19 core do step: %s\n", r.foot().c_str());
        r.m->key('x');                                                 // S16: a key the step does not take: nothing happens, the panel says which key works
        CHECK(r.m->tour_view(&v) && v.hinting && !strcmp(v.pos, "2/3") && r.m->area() == a0);
        CHECK_STR(v.hint, "Press F8 to go on, or RETURN to skip this step.");
        r.m->key(KEY_DOWN);                                            // passed: the cursor moves, the step stays
        CHECK(r.m->tour_view(&v) && !v.hinting && !strcmp(v.pos, "2/3"));
        r.m->key(KEY_F8);                                              // S15: the waited key acts for real, the step goes on by itself
        CHECK(r.m->tour_view(&v) && !strcmp(v.pos, "3/3"));
        CHECK(r.m->area() != a0 && !strcmp(r.m->tree().a[r.m->area()].key, "F8"));
        printf("T299 S15 core: F8 ran, area %s, step %s\n", r.m->tree().a[r.m->area()].key, v.pos);
        r.m->key(KEY_LEFT);                                            // S16: LEFT goes back a step
        CHECK(r.m->tour_view(&v) && !strcmp(v.pos, "2/3"));
        r.m->key(KEY_RETURN);                                          // RETURN skips the do step
        CHECK(r.m->tour_view(&v) && !strcmp(v.pos, "3/3"));
        r.m->key(KEY_RETURN);                                          // the last step: the tour ends (P12)
        CHECK(!r.m->tour_open());
        CHECK(r.foot().find("<- ends") == std::string::npos);
    }
    {   // D12: a medium that does not answer is no first start; a settings file that appeared since is not written over
        FakeFs fs;
        fs.put_size("/usb0/cores/test.cor", 64);
        fs.put_text("/usb0/cores/test/tours/menu.toml", CARD_TOUR);
        Rig r(fs, "/usb0/cores/test.cor");
        fs.gone = true;
        CHECK(!r.first_start());
        fs.gone = false;
        fs.slow_dir = "/usb0/cores/test";                              // the settings file's folder is there but its listing fails once: no first start
        fs.slow_why = "busy";
        CHECK(!r.first_start());
        CHECK(fs.slow_asked == 1 && fs.slow_why.empty());
        CHECK(r.first_start());
        r.m->tour_first_start(r.first_start());
        fs.put_text("/usb0/cores/test/test.cfg", "[Test Settings]\nkept = 1\n");
        r.m->open();
        r.m->pump(true);
        CHECK(r.m->tour_open());
        std::vector<uint8_t> kept = fs.files["/usb0/cores/test/test.cfg"];
        CHECK(std::string(kept.begin(), kept.end()).find("kept = 1") != std::string::npos);
        printf("T299 D12: medium gone or the settings folder there but not listable: no first start; a settings file there before the tour's save: kept\n");
    }
    {   // S4: the second start (a settings file is there) plays nothing by itself; D12: F8's row "Menu tour" plays it; ESC ends it
        FakeFs fs;
        fs.put_size("/usb0/cores/test.cor", 64);
        fs.put_text("/usb0/cores/test/tours/menu.toml", CARD_TOUR);
        fs.put_text("/usb0/cores/test/test.cfg", "[Test Settings]\n");
        Rig r(fs, "/usb0/cores/test.cor");
        r.m->tour_first_start(r.first_start());
        CHECK(!r.m->tour_due());
        r.m->open();
        r.m->pump(true);
        CHECK(!r.m->tour_open());
        r.m->key(KEY_F8);
        const int at = r.row_of("Menu tour"), help = r.row_of("Keys and help");
        CHECK(at >= 0 && at == help + 1);
        printf("T299 D12: F8 row %d \"Menu tour\" after \"Keys and help\"\n", at);
        CHECK(r.m->select_index(at));
        r.m->key(KEY_RETURN);
        CHECK(r.m->tour_open());
        r.m->key(KEY_ESCAPE);                                          // ESC ends the tour, the menu stays
        CHECK(!r.m->tour_open());
    }
    {   // S4, D13: the tour in the .cor (record 8), no copy on the card
        FakeFs fs;
        fs.put("/usb0/cores/test.cor", slurp(dir + "/tour.cor"));
        CoreCtx c;
        memset(&c, 0, sizeof(c));
        c.desc = &testcore::desc;
        c.fs = &fs;
        snprintf(c.cor_path, sizeof(c.cor_path), "/usb0/cores/test.cor");
        c.cor_file = core_file_from_cor;
        static TourFlow f;
        char why[120];
        const char *from = "";
        CHECK_EQ(coretour_read(&c, &f, why, sizeof(why), &from), TFR_FILE);
        CHECK_STR(from, "cor");
        CHECK_EQ(f.n, 3);
        CHECK_STR(f.title, "Test tour");
        printf("T299 S4 tour in the .cor: \"%s\", %d steps, from the %s\n", f.title, f.n, from);
        Rig r(fs, "/usb0/cores/test.cor");
        CHECK(r.m->tour_have());
        r.m->tour_first_start(r.first_start());
        r.m->open();
        r.m->pump(true);
        CHECK(r.m->tour_open());
    }
    DONE("test_coretour");
}
