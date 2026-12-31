// T107: the application owns the picture and the person chooses it. The "Picture" setting every core gets without
// declaring it, the layout that follows a mode (scale and position), and the start-up path that has to use the same
// layout: a core that switches to 720p on its own must not keep a position computed for 1920 x 1080.
#include <string>
#include <utility>
#include "check.h"
#include "cfgfile.h"
#include "fakes.h"
#include "test_core.h"
#include "cores.h"
#include "boot.h"
#include "menuctl.h"
#include "menutree.h"
#include "keyboard.h"
#include "desc_check.h"
#include "picture.h"
#include "setloc.h"
#include "picmodes.h"
#include "videomode.h"
#include "edid.h"

// videomode.cc is built without the board (VIDEOMODE_NO_BOARD); this bench brings the one function it needs.
static std::vector<std::pair<int, int>> g_applied;
void video_apply(int sys, int hdmi) { g_applied.push_back({ sys, hdmi }); }

const CoreDesc *const core_table[] = { 0 };   // the shared unit: the frame and the made-up core (T239.5 D13, D61)

struct Lay { int w, h, hdmi, sys, bx, by, scale, x0, y0; };

static void layout_table()
{
    // every row is worked out by hand from the one frame the host puts out, 1920 x 1080, in every mode (T107 5.6): the mode
    // column is there to show that it changes nothing
    static const Lay t[] = {
        // NES 256 x 224
        { 256, 224, VID_HDMI_480_576, VID_SYS_PAL50,  0, 0, 3, 576, 204 },
        { 256, 224, VID_HDMI_480_576, VID_SYS_NTSC60, 0, 0, 3, 576, 204 },
        { 256, 224, VID_HDMI_720P,    VID_SYS_PAL50,  0, 0, 3, 576, 204 },
        { 256, 224, VID_HDMI_1080P,   VID_SYS_PAL50,  0, 0, 3, 576, 204 },
        { 256, 224, VID_HDMI_800x600,   VID_SYS_PAL50, 0, 0, 3, 576, 204 },
        { 256, 224, VID_HDMI_1280x1024, VID_SYS_PAL50, 0, 0, 3, 576, 204 },
        // Atari 384 x 288, shown 14 source pixels right of the centre
        { 384, 288, VID_HDMI_480_576, VID_SYS_PAL50,  14, 0, 3, 426, 108 },
        { 384, 288, VID_HDMI_480_576, VID_SYS_NTSC60, 14, 0, 3, 426, 108 },
        { 384, 288, VID_HDMI_720P,    VID_SYS_PAL50,  14, 0, 3, 426, 108 },
        { 384, 288, VID_HDMI_1080P,   VID_SYS_PAL50,  14, 0, 3, 426, 108 },
        // the cap: a 100 x 100 picture would fit 10 times in 1080p and still goes out at scale 3
        { 100, 100, VID_HDMI_1080P,   VID_SYS_PAL50,  0, 0, 3, 810, 390 },
        // too big for the frame even at scale 1: scale 1 at 0, 0, not off the frame
        { 2000, 1100, VID_HDMI_1080P, VID_SYS_PAL50,  0, 0, 1, 0, 0 },
        { 2000, 600, VID_HDMI_480_576, VID_SYS_PAL50, 0, 0, 1, 0, 240 },
        // an offset never pushes the picture out of the frame
        { 1900, 100, VID_HDMI_1080P,  VID_SYS_PAL50,  50, 0, 1, 20, 490 },
        { 1900, 100, VID_HDMI_1080P,  VID_SYS_PAL50, -50, 0, 1, 0, 490 },
    };
    for (const Lay &l : t) {
        int s = -1, x = -1, y = -1;
        video_layout(l.w, l.h, l.hdmi, l.sys, l.bx, l.by, &s, &x, &y);
        if (s != l.scale || x != l.x0 || y != l.y0) {
            printf("layout %dx%d mode %d sys %d: got %d at %d,%d\n", l.w, l.h, l.hdmi, l.sys, s, x, y);
        }
        CHECK_EQ(s, l.scale);
        CHECK_EQ(x, l.x0);
        CHECK_EQ(y, l.y0);
        int mw, mh;
        video_frame_size(l.hdmi, l.sys, &mw, &mh);
        CHECK(x >= 0 && y >= 0);
        if (l.w * s <= mw) CHECK(x + l.w * s <= mw);
        if (l.h * s <= mh) CHECK(y + l.h * s <= mh);
    }
}

// How a .cfg line, a web page or an older release finds its value (settings_ops.cc: the exact label, then the head before a note in brackets).
static int find_label(const Setting &st, const char *label)
{
    for (int v = 0; v < st.nvalues; v++) {
        if (cfgfile_label_equal(st.values[v], label)) return v;
    }
    for (int v = 0; v < st.nvalues; v++) {
        if (cfgfile_label_head_equal(st.values[v], label)) return v;
    }
    return -1;
}

struct Rig {
    FakeIo io; FakeFs fs; PxRec px; CoreDesc ext; Setting items[SETTINGS_MAX + 4]; CoreCtx c; Settings *st; Video *vid;
    const char *why;
    Rig(const CoreDesc *d, FakeFs *shared = 0, const char *cfg = "/usb0/cores/x.cfg", const PictureEnv *env = 0)
    {
        if (shared) fs = *shared;
        memset(&c, 0, sizeof(c));
        why = picture_extend(d, &ext, items, env);
        c.desc = &ext; c.io = &io; c.fs = &fs;
        st = new Settings(ext.settings, ext.nsettings, d->store, &fs, cfg, 0);
        st->load();
        c.settings = st;
        vid = new Video(d->video, &px, &io);
        c.video = vid;
    }
};

static void extension()
{
    const CoreDesc *all[] = { &testcore::desc, 0 };
    for (const CoreDesc *const *p = all; *p; p++) {
        const CoreDesc *d = *p;
        CoreDesc ext; Setting items[SETTINGS_MAX];
        CHECK(!picture_extend(d, &ext, items));
        CHECK_EQ(ext.nsettings, d->nsettings + 1);
        for (int i = 0; i < d->nsettings; i++) CHECK(!memcmp(&ext.settings[i], &d->settings[i], sizeof(Setting)));
        const Setting &s = ext.settings[ext.nsettings - 1];
        CHECK_STR(s.key, "Picture");
        CHECK_EQ(picture_index(&ext), ext.nsettings - 1);
        CHECK_EQ(picture_index(d), -1);                    // the table's descriptor is untouched
        CHECK_EQ(s.nvalues, PIC_DEFAULT_ROWS + VID_HDMI_COUNT);            // T259 D12: the two defaults, then the resolutions, no Hz
        CHECK_STR(s.values[0], "Default from Host");
        CHECK_STR(s.values[1], "Default from EDID");
        for (int m = 0; m < VID_HDMI_COUNT; m++) CHECK_STR(s.values[PIC_DEFAULT_ROWS + m], video_hdmi_name(m));
        CHECK_EQ(s.def, 0);
        CHECK_EQ(s.when, WHEN_LIVE);
        CHECK_STR(s.apply, PICTURE_OP);
        // it reaches the menu: one more entry in the Settings tab, with its values
        MenuTree t;
        menu_build(&ext, &t);
        static char buf[8192];
        menu_dump(&ext, &t, buf, sizeof(buf));
        CHECK(strstr(buf, "setting Picture = Default from Host | Default from EDID | 576p / 480p | 1280 x 720 | 1920 x 1080") != 0);
        CHECK(strstr(buf, "(default Default from Host, live)") != 0);
    }

    // room: a core with SETTINGS_MAX - 1 settings of its own gets the last place; a core with SETTINGS_MAX is refused with a reason, never overflowed
    static Setting own[SETTINGS_MAX + 1];
    for (int i = 0; i < SETTINGS_MAX + 1; i++) { own[i] = testcore::settings[0]; }
    static char keys[SETTINGS_MAX + 1][8];
    for (int i = 0; i < SETTINGS_MAX + 1; i++) { snprintf(keys[i], 8, "K%d", i); own[i].key = keys[i]; }
    CoreDesc d = testcore::desc, ext; Setting items[SETTINGS_MAX + 4];
    d.settings = own; d.nsettings = SETTINGS_MAX - 1;
    CHECK(!desc_check(&d));
    CHECK(!picture_extend(&d, &ext, items));
    CHECK_EQ(ext.nsettings, SETTINGS_MAX);
    d.nsettings = SETTINGS_MAX;
    const char *why = desc_check(&d);
    CHECK(why && strstr(why, "Picture") && strstr(why, "SETTINGS_MAX"));
    CHECK(picture_extend(&d, &ext, items) != 0);
    // the key is the application's
    static Setting mine[1] = { { "picture", testcore::av, 2, 0, WHEN_LIVE, "test.set_a" } };
    d = testcore::desc; d.settings = mine; d.nsettings = 1;
    why = desc_check(&d);
    CHECK(why && strstr(why, "Picture"));
    CHECK(picture_extend(&d, &ext, items) != 0);
}

static bool pos_is(Rig &r, int scale, int x0, int y0)
{
    return r.vid->scale() == scale && r.vid->x0() == x0 && r.vid->y0() == y0;
}

// T259 D12 / T235 D4: the page of a core - the two defaults, then the resolutions the screen names, no rate in the choice; the rate is the System Mode's
static void modes_page()
{
    PictureEnv env;
    memset(&env, 0, sizeof(env));
    env.mask = (uint16_t)((1u << 0) | (1u << 1) | (1u << 2));              // a PAL screen naming 576p50, 720p50 and 1080p50
    env.native = (uint16_t)(1u << 1);                                      // 720p50 is its native mode
    env.sys = VID_SYS_PAL50;
    Rig r(&testcore::desc, 0, "/usb0/cores/x.cfg", &env);
    CHECK(!r.why);
    {   // the T235 full list stored "576p (50 Hz)" and "480p (60 Hz)": both are the one row "576p / 480p" (value 2); "1280 x 720 (50 Hz)" is its resolution; Auto is unknown
        int pi = picture_index(&r.ext);
        CHECK_STR(r.ext.settings[pi].values[2], "576p / 480p");
        CHECK_EQ(find_label(r.ext.settings[pi], "576p (50 Hz)"), 2);
        CHECK_EQ(find_label(r.ext.settings[pi], "480p (60 Hz)"), 2);
        CHECK_EQ(find_label(r.ext.settings[pi], "576p"), 2);
        CHECK_EQ(find_label(r.ext.settings[pi], "576p / 480p"), 2);
        CHECK_EQ(find_label(r.ext.settings[pi], "1280 x 720 (50 Hz)"), 3);
        CHECK_EQ(find_label(r.ext.settings[pi], "720p (50 Hz)"), -1);
    }
    PictureModes pm;
    picture_modes(&r.c, &pm);
    CHECK_EQ(pm.n, PIC_DEFAULT_ROWS + 3);
    CHECK_EQ(pm.ndefault, PIC_DEFAULT_ROWS);
    CHECK_EQ(pm.cur, 0);
    CHECK(!strncmp(pm.row[0].name, "Default from Host", 17));
    CHECK_STR(pm.row[1].name, "Default from EDID (1280 x 720)");           // the native resolution, at the machine's rate
    CHECK_STR(pm.row[2].name, "576p");                                    // the page names the resolution the machine's rate gives: PAL 50 Hz is 576p
    CHECK_STR(pm.row[3].name, "1280 x 720");
    CHECK_STR(pm.row[4].name, "1920 x 1080");
    CHECK(pm.row[0].now && !pm.row[1].now && !pm.row[2].now && !pm.row[3].now && !pm.row[4].now);   // one mark, on the choice in force
    CHECK(!pm.fallback);
    char b[200];
    picmodes_info(&pm, b, sizeof(b));
    CHECK_STR(b, "Your screen offers 3 modes. Nothing changes until you pick one. The rate follows the System Mode: PAL 50 Hz.");
    {   // the same screen, an NTSC machine: the one row is 480p
        PictureEnv e2 = env;
        e2.sys = VID_SYS_NTSC60;
        e2.mask = (uint16_t)((1u << 6) | (1u << 7) | (1u << 8));
        Rig n(&testcore::desc, 0, "/usb0/cores/y.cfg", &e2);
        PictureModes pn;
        picture_modes(&n.c, &pn);
        CHECK_STR(pn.row[2].name, "480p");
    }
    r.st->set(picture_index(r.c.desc), 3);                                 // a resolution is chosen: its row is the mark, the defaults have none
    picture_modes(&r.c, &pm);
    CHECK(!pm.row[0].now && !pm.row[1].now && pm.cur == 3);
}


static void runtime_change()
{
}


// T187 D5: the shared page logic (picmodes.cc) - the info line wording of the spec, the tags, the cursor rule that never applies on a move
static void picmodes_shared()
{
    PictureModes pm;
    memset(&pm, 0, sizeof(pm));
    char b[200];
    pm.n = 5;
    picmodes_info(&pm, b, sizeof(b));
    CHECK_STR(b, "Your screen offers 4 modes. Nothing changes until you pick one.");
    pm.n = 2;
    picmodes_info(&pm, b, sizeof(b));
    CHECK_STR(b, "Your screen offers 1 mode. Nothing changes until you pick one.");
    {   // the host's own page (ndefault 0, no msys_name): the sentences it always had, also when a row keeps the other rate (review 2026-11-28)
        PictureModes h;
        memset(&h, 0, sizeof(h));
        h.n = 4;
        h.row[1].refresh_dhz = 500; h.row[2].refresh_dhz = 500; h.row[3].refresh_dhz = 600;
        picmodes_info(&h, b, sizeof(b));
        CHECK_STR(b, "Your screen offers 3 modes. The 60 Hz ones are listed too: the core runs at 50 Hz.");
        CHECK(!strstr(b, "System Mode"));
        h.sys60 = true; h.row[1].refresh_dhz = 600; h.row[2].refresh_dhz = 600; h.row[3].refresh_dhz = 500;
        picmodes_info(&h, b, sizeof(b));
        CHECK_STR(b, "Your screen offers 3 modes. The 50 Hz ones are listed too: the core runs at 60 Hz.");
    }
    pm.fallback = true;
    picmodes_info(&pm, b, sizeof(b));
    CHECK_STR(b, "This screen names no 50 Hz modes; 60 Hz modes are listed.");
    pm.sys60 = true;
    picmodes_info(&pm, b, sizeof(b));
    CHECK_STR(b, "This screen names no 60 Hz modes; 50 Hz modes are listed.");
    pm.no_edid = true;
    picmodes_info(&pm, b, sizeof(b));
    CHECK_STR(b, "The screen did not name its modes; the standard TV modes are listed.");
    pm.n = 3; pm.cur = 1;
    pm.row[1].now = true; pm.row[1].native = true; pm.row[2].native = true; pm.row[1].refresh_dhz = 500;
    picmodes_tag_text(&pm, 1, b, sizeof(b));
    CHECK_STR(b, "now  native");
    picmodes_tag_text(&pm, 2, b, sizeof(b));
    CHECK_STR(b, "native");
    picmodes_tag_text(&pm, 0, b, sizeof(b));
    CHECK_STR(b, "");
    picmodes_refresh_text(&pm, 1, b, sizeof(b));
    CHECK_STR(b, "50.0 Hz");
    picmodes_refresh_text(&pm, 0, b, sizeof(b));
    CHECK_STR(b, "");
    int sel = 1;                                               // browsing moves the cursor and asks for nothing; RETURN on the mode in force closes, on another applies
    CHECK(picmodes_key(&sel, 3, 1, PMK_DOWN) == PMA_REDRAW && sel == 2);
    CHECK(picmodes_key(&sel, 3, 1, PMK_DOWN) == PMA_REDRAW && sel == 2);
    CHECK(picmodes_key(&sel, 3, 1, PMK_OK) == PMA_APPLY);
    CHECK(picmodes_key(&sel, 3, 2, PMK_OK) == PMA_CLOSE);
    CHECK(picmodes_key(&sel, 3, 1, PMK_BACK) == PMA_CLOSE);
    sel = 1;
    CHECK(picmodes_key(&sel, 2, 0, PMK_OK) == PMA_CLOSE);          // one mode: Auto and the mode are one picture, RETURN on either closes (D5 edge case 1)
    sel = 0;
    CHECK(picmodes_key(&sel, 2, 0, PMK_OK) == PMA_CLOSE);
    sel = 2;
    CHECK(picmodes_key(&sel, 3, 1, PMK_OTHER) == PMA_NONE);
    {   // T259 D12: the foot line says the rate and which rows keep their own, named from the rows; no count of modes
        PictureModes m;
        memset(&m, 0, sizeof(m));
        m.n = 6; m.ndefault = 2; m.msys_name = "PAL 50 Hz";
        const char *nm[6] = { "Default from Host", "Default from EDID", "576p", "1280 x 720", "800 x 600", "1024 x 768" };
        const unsigned dh[6] = { 0, 0, 500, 500, 600, 600 };
        for (int i = 0; i < 6; i++) { snprintf(m.row[i].name, sizeof(m.row[i].name), "%s", nm[i]); m.row[i].refresh_dhz = dh[i]; }
        picmodes_info(&m, b, sizeof(b));
        CHECK_STR(b, "The rate follows the System Mode: PAL 50 Hz. 800 x 600 and 1024 x 768 run at 60 Hz.");
        m.n = 5;
        picmodes_info(&m, b, sizeof(b));
        CHECK_STR(b, "The rate follows the System Mode: PAL 50 Hz. 800 x 600 runs at 60 Hz.");
        m.n = 4; m.sys60 = true; m.msys_name = "NTSC 60 Hz"; m.row[2].refresh_dhz = 600; m.row[3].refresh_dhz = 500;
        picmodes_info(&m, b, sizeof(b));
        CHECK_STR(b, "The rate follows the System Mode: NTSC 60 Hz. 1280 x 720 runs at 50 Hz.");
    }
    PictureModes q;                                            // a PC mode has only a 60 Hz row: listed beside the 50 Hz television rows it is no fallback; a television row of the other family is
    memset(&q, 0, sizeof(q));
    picmodes_set_row(&q, 1, "576p / 480p", VID_HDMI_480_576, (uint16_t)((1u << 0) | (1u << 9)), 0, VID_SYS_PAL50, -1, true);
    picmodes_set_row(&q, 2, "800 x 600", VID_HDMI_800x600, (uint16_t)((1u << 0) | (1u << 9)), 0, VID_SYS_PAL50, -1, true);
    CHECK(!q.fallback);
    picmodes_set_row(&q, 3, "1280 x 720", VID_HDMI_720P, (uint16_t)(1u << 7), 0, VID_SYS_PAL50, -1, true);
    CHECK(q.fallback);
    picmodes_confirm(8, "1280 x 720, 50.0 Hz", "1920 x 1080, 50.0 Hz", b, sizeof(b));
    CHECK_STR(b, "1280 x 720, 50.0 Hz\nIn 8 s 1920 x 1080, 50.0 Hz comes back.\n\nRETURN keeps it      LEFT or <- goes back now");
    picmodes_kept_text("1280 x 720", b, sizeof(b));                // the D4 chip after the question: kept, or the mode that came back
    CHECK_STR(b, "Picture 1280 x 720");
    picmodes_back_text("1920 x 1080", b, sizeof(b));
    CHECK(strstr(b, "Picture") && strstr(b, "back to 1920 x 1080"));
    // T187 D9: one "now" mark, on the chosen row. Auto chosen: Auto's row, the row of the mode it resolved to has none; a fixed mode: its row only; the cursor opens on it
    for (int cur = 0; cur < 3; cur++) {
        PictureModes d;
        memset(&d, 0, sizeof(d));
        d.n = 3; d.cur = cur;
        const int hd[3] = { VID_HDMI_720P, VID_HDMI_1080P, VID_HDMI_720P };           // Auto resolved to 720p (the same as row 2)
        for (int i = 0; i < 3; i++) {
            picmodes_set_row(&d, i, "x", hd[i], 0xFFFF, 0, VID_SYS_PAL50, hd[cur], cur == 0);
        }
        int nm = 0;
        for (int i = 0; i < 3; i++) {
            nm += d.row[i].now;
            CHECK(d.row[i].now == (i == cur));
        }
        CHECK_EQ(nm, 1);
        PicPage dp;
        picpage_open(&dp, &d);
        CHECK_EQ(dp.sel, cur);
    }
    CHECK(strstr(picmodes_confirm_keys(), "RETURN keeps it") && !strstr(picmodes_confirm_keys(), "mode"));
    // hot-plug (PS_LIST_CHANGED): the list is rebuilt; the cursor keeps its mode by name, and goes to the mode in force when that mode is gone
    PictureModes a;
    memset(&a, 0, sizeof(a));
    a.n = 4; a.cur = 1;
    snprintf(a.row[0].name, sizeof(a.row[0].name), "Auto");
    snprintf(a.row[1].name, sizeof(a.row[1].name), "576p / 480p");
    snprintf(a.row[2].name, sizeof(a.row[2].name), "1280 x 720");
    snprintf(a.row[3].name, sizeof(a.row[3].name), "1920 x 1080");
    PicPage pg;
    picpage_open(&pg, &a);
    CHECK_EQ(pg.sel, 1);                                           // starts on the mode in force
    CHECK(picpage_key(&pg, PMK_DOWN) == PMA_REDRAW && pg.sel == 2);
    CHECK(picpage_key(&pg, PMK_DOWN) == PMA_REDRAW && pg.sel == 3);
    PictureModes b2 = a;                                           // the screen now names fewer modes: 1920 x 1080 moves to row 2
    b2.n = 3;
    snprintf(b2.row[2].name, sizeof(b2.row[2].name), "1920 x 1080");
    picpage_refresh(&pg, &b2, true);
    CHECK_EQ(pg.sel, 2);
    PictureModes b3 = a;                                           // the mode under the cursor is gone: the cursor goes to the mode in force
    b3.n = 2;
    picpage_refresh(&pg, &b3, true);
    CHECK_EQ(pg.sel, 1);
    picpage_open(&pg, &a);
    CHECK(picpage_key(&pg, PMK_OK) == PMA_CLOSE);                  // RETURN on the mode in force applies nothing
    CHECK(picpage_key(&pg, PMK_BACK) == PMA_CLOSE);
}

// T104.2 D5: a core that draws its own picture has no wish. Auto leaves the screen in the mode it is in; a chosen mode is still applied.

// T107 5.x (2026-10-20): the host's output is always 1920 x 1080 (host/overlay.v:8, host/vic_scaler.v), whatever mode the
// application asked for, so the layout is the 1080p layout in EVERY mode and system. Apple II 280 x 192 is 560 x 384 at scale 2
// in its descriptor; NES and Atari are the table rows above.
static void fixed_frame()
{
    static const struct { int w, h, bx, by; } pics[] = { { 256, 224, 0, 0 }, { 384, 288, 14, 0 }, { 280, 192, 0, 0 } };
    static const int modes[] = { VID_HDMI_480_576, VID_HDMI_720P, VID_HDMI_800x600, VID_HDMI_1024x768, VID_HDMI_1280x1024 };
    for (const auto &p : pics) {
        int rs, rx, ry;
        video_layout(p.w, p.h, VID_HDMI_1080P, VID_SYS_PAL50, p.bx, p.by, &rs, &rx, &ry);
        for (int sys = 0; sys < 2; sys++) {
            for (int m : modes) {
                int s = -1, x = -1, y = -1;
                video_layout(p.w, p.h, m, sys, p.bx, p.by, &s, &x, &y);
                if (s != rs || x != rx || y != ry) printf("fixed frame %dx%d mode %d sys %d: got %d at %d,%d, 1080p has %d at %d,%d\n", p.w, p.h, m, sys, s, x, y, rs, rx, ry);
                CHECK_EQ(s, rs);
                CHECK_EQ(x, rx);
                CHECK_EQ(y, ry);
            }
        }
        int fw, fh;
        video_frame_size(VID_HDMI_480_576, VID_SYS_PAL50, &fw, &fh);
        CHECK(fw == 1920 && fh == 1080);
        video_frame_size(VID_HDMI_480_576, VID_SYS_NTSC60, &fw, &fh);
        CHECK(fw == 1920 && fh == 1080);
    }
    // through the application: a Picture choice of 576p / 720p moves nothing on the layer
}

// T235 §5 (the defect of 2026-11-17): a valid EDID that names exactly the six television rows gives the mask EDID_LIST_NONE, but no_edid is its own flag: the page says what the screen offers
static void edid_six_rows()
{
    PictureEnv env;
    memset(&env, 0, sizeof(env));
    env.mask = EDID_LIST_NONE;
    env.sys = VID_SYS_PAL50;
    env.no_edid = false;
    Rig r(&testcore::desc, 0, "/usb0/cores/six.cfg", &env);
    PictureModes pm;
    picture_modes(&r.c, &pm);
    CHECK(!pm.no_edid);
    char b[200];
    picmodes_info(&pm, b, sizeof(b));
    CHECK(!strstr(b, "did not name"));
    CHECK(strstr(b, "Your screen offers 3 modes") != 0);
    env.no_edid = true;                                                    // no or a corrupt EDID: the same mask, the other foot
    Rig n(&testcore::desc, 0, "/usb0/cores/none.cfg", &env);
    picture_modes(&n.c, &pm);
    CHECK(pm.no_edid);
    picmodes_info(&pm, b, sizeof(b));
    CHECK(strstr(b, "The screen did not name its modes") != 0);
}

// T259 D32: the A/V colour row follows Analog where the gateware has the setting (env.av_col, the status flag: no core name), is the application's own key and operation, and its
// apply writes Auto 0 / NTSC 1 / PAL 2; without the flag there is no row and no write.
static int g_avcol_w = -1, g_avcol_n = 0;
bool video_set_av_colour_gateware(int col) { g_avcol_w = col; g_avcol_n++; return true; }
static void av_colour()
{
    PictureEnv env;
    memset(&env, 0, sizeof(env));
    env.mask = (uint16_t)(1u << 2);
    env.sys = VID_SYS_PAL50;
    env.gateware = true;
    env.av = true;
    {   // the register without the setting (the C128, the C64SCPU): Analog, no A/V colour, no write
        Rig r(&testcore::desc, 0, "/usb0/cores/av0.cfg", &env);
        CHECK(!r.why && analog_index(&r.ext) >= 0 && avcol_index(&r.ext) < 0);
        g_avcol_n = 0;
        avcol_apply(&r.c, 1);
        CHECK_EQ(g_avcol_n, 0);
    }
    env.av_col = true;
    Rig r(&testcore::desc, 0, "/usb0/cores/av1.cfg", &env);
    CHECK(!r.why);
    int ai = analog_index(&r.ext), ci = avcol_index(&r.ext);
    CHECK(ai >= 0 && ci == ai + 1);
    CHECK_STR(r.ext.settings[ci].key, "A/V colour");
    CHECK_EQ(r.ext.settings[ci].nvalues, 3);
    CHECK_STR(r.ext.settings[ci].values[0], "Auto");
    CHECK_STR(r.ext.settings[ci].values[1], "NTSC");
    CHECK_STR(r.ext.settings[ci].values[2], "PAL");
    CHECK_EQ(r.ext.settings[ci].def, 0);
    CHECK_EQ(r.st->value(ci), 0);                                          // Auto by default
    g_avcol_n = 0;
    avcol_apply(&r.c, 1); CHECK(g_avcol_w == 1 && g_avcol_n == 1);
    avcol_apply(&r.c, 2); CHECK(g_avcol_w == 2 && g_avcol_n == 2);
    avcol_apply(&r.c, 0); CHECK(g_avcol_w == 0 && g_avcol_n == 3);
    // the key and the operation are the application's: a core that declares either is refused
    static Setting mine[1] = { { "A/V colour", testcore::av, 2, 0, WHEN_LIVE, "test.set_a" } };
    CoreDesc d = testcore::desc, ext;
    Setting items[SETTINGS_MAX + 4];
    d.settings = mine; d.nsettings = 1;
    const char *why = desc_check(&d);
    CHECK(why && strstr(why, "A/V colour"));
    CHECK(picture_extend(&d, &ext, items, &env) != 0);
    static Setting op[1] = { { "Colour", testcore::av, 2, 0, WHEN_LIVE, "avcolour.apply" } };
    d.settings = op;
    why = desc_check(&d);
    CHECK(why && strstr(why, "avcolour.apply"));
}

// T288: discussion #248's screen (Dynex DX-L40-10A): its EDID names 60 Hz rows only (1080p60, 1080i60, 720p60, 480p60), no 50 Hz one
static const uint8_t k_dynex[256] = {
    0x00,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0x00,0x20,0xA3,0x29,0x00,0x01,0x00,0x00,0x00, 0x23,0x12,0x01,0x03,0x80,0x73,0x41,0x78,0x0A,0xF3,0x30,0xA7,0x54,0x42,0xAA,0x26,
    0x0F,0x50,0x54,0x25,0xC8,0x00,0x31,0x59,0x45,0x59,0x61,0x4F,0x01,0x01,0x01,0x01, 0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x1D,0x00,0x72,0x51,0xD0,0x1E,0x20,0x6E,0x28,
    0x55,0x00,0xC4,0x8E,0x21,0x00,0x00,0x1E,0x01,0x1D,0x80,0x18,0x71,0x1C,0x16,0x20, 0x58,0x2C,0x25,0x00,0xC4,0x8E,0x21,0x00,0x00,0x9E,0x00,0x00,0x00,0xFC,0x00,0x48,
    0x44,0x4D,0x49,0x0A,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x00,0x00,0x00,0xFD, 0x00,0x32,0x55,0x1F,0x45,0x0F,0x00,0x0A,0x20,0x20,0x20,0x20,0x20,0x20,0x01,0xF0,
    0x02,0x03,0x1E,0x72,0x26,0x09,0x07,0x07,0x11,0x07,0x07,0x48,0x90,0x05,0x04,0x03, 0x06,0x07,0x01,0x02,0x83,0x01,0x00,0x00,0x65,0x03,0x0C,0x00,0x10,0x00,0x8C,0x0A,
    0xD0,0x8A,0x20,0xE0,0x2D,0x10,0x10,0x3E,0x96,0x00,0x20,0xC2,0x31,0x00,0x00,0x18, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0xD7,
};

// the environment the board builds from an EDID on the VIC path (picture_env_read): the same fields, from the bytes
static PictureEnv vic_env_from(const uint8_t *edid, int len, int sys)
{
    PictureEnv env;
    memset(&env, 0, sizeof(env));
    env.mask = video_modes_offered(edid, len);
    EdidInfo info;
    bool ok = len > 0 && edid_parse(edid, len, &info);
    env.no_edid = !ok;
    env.edid_id = len > 0 ? picture_edid_id(edid, len) : 0;
    env.native = ok ? (uint16_t)(info.native & env.mask) : 0;
    env.gateware = true;
    env.vic_scale = true;
    env.sys = sys;
    return env;
}

static CoreDesc vic_core()
{
    CoreDesc d = testcore::desc;
    d.video.w = 0;                                             // a core with no frame buffer: its picture is the VIC through the gateware (T222)
    return d;
}

// a 50 Hz-only screen: 576p50, 720p50, 1080p50 (rows 0, 1, 2), native 720p50
static PictureEnv vic_env_50only(int sys)
{
    PictureEnv env;
    memset(&env, 0, sizeof(env));
    env.edid_id = 0x5050u;                                      // a valid EDID was read (its fingerprint is not 0)
    env.mask = (uint16_t)((1u << 0) | (1u << 1) | (1u << 2));
    env.native = (uint16_t)(1u << 1);
    env.gateware = true; env.vic_scale = true; env.sys = sys;
    return env;
}

// T288 S1, S2: System Mode PAL on the VIC path, a 60 Hz-only EDID: every row shows its 50 Hz rate (the defaults too), none shows 59.8; native follows the row that runs
static void vic_page_50_on_60only()
{
    PictureEnv env = vic_env_from(k_dynex, sizeof(k_dynex), VID_SYS_PAL50);
    CHECK(env.mask & (1u << 8));                                // the screen names 1080p60 ...
    CHECK(!(env.mask & 0x0007u));                               // ... and no 50 Hz row
    CHECK(!env.no_edid);
    CHECK(env.native & (1u << 8));                              // 1080p60 is its native mode
    CoreDesc d = vic_core();
    Rig r(&d, 0, "/usb0/cores/x.cfg", &env);
    CHECK(!r.why);
    video_current = video_pack(VID_SYS_PAL50, VID_HDMI_1080P);
    PictureModes pm;
    picture_modes(&r.c, &pm);
    CHECK(pm.vic);
    CHECK(pm.n > PIC_DEFAULT_ROWS);
    for (int i = 0; i < pm.n; i++) {
        char t[24];
        picmodes_refresh_text(&pm, i, t, sizeof(t));
        printf("  row %d %-34s %s %s\n", i, pm.row[i].name, t, pm.row[i].native ? "native" : "");
        if (i == 0) continue;                                   // Default from Host names no mode of its own
        CHECK(pm.row[i].refresh_dhz >= 490 && pm.row[i].refresh_dhz <= 510);    // S1: ~50 Hz, never 59.8
        CHECK(!pm.row[i].native);                               // S2: the 1080p60 row is the native one; the row that runs (1080p50) is not
    }
    CHECK(!pm.fallback);                                        // no 60 Hz fallback happens on the VIC path
    char b[200];
    picmodes_info(&pm, b, sizeof(b));
    CHECK(!strstr(b, "names no 50 Hz"));
    // S2 positive: a screen that flags a 50 Hz row native has that row native, and only that row
    PictureEnv e2 = vic_env_50only(VID_SYS_PAL50);
    Rig r2(&d, 0, "/usb0/cores/y.cfg", &e2);
    video_current = video_pack(VID_SYS_PAL50, VID_HDMI_1080P);
    PictureModes p2;
    picture_modes(&r2.c, &p2);
    for (int i = PIC_DEFAULT_ROWS; i < p2.n; i++) {
        CHECK_EQ(p2.row[i].native, !strcmp(p2.row[i].name, "1280 x 720"));
        CHECK(p2.row[i].refresh_dhz >= 490 && p2.row[i].refresh_dhz <= 510);
    }
    // the NTSC side of the System Mode: 60 Hz rows, 1080p60 flagged native
    PictureEnv e3 = vic_env_from(k_dynex, sizeof(k_dynex), VID_SYS_NTSC60);
    Rig r3(&d, 0, "/usb0/cores/z.cfg", &e3);
    video_current = video_pack(VID_SYS_NTSC60, VID_HDMI_1080P);
    PictureModes p3;
    picture_modes(&r3.c, &p3);
    for (int i = PIC_DEFAULT_ROWS; i < p3.n; i++) {
        CHECK(p3.row[i].refresh_dhz >= 590 && p3.row[i].refresh_dhz <= 600);
        CHECK_EQ(p3.row[i].native, !strcmp(p3.row[i].name, "1920 x 1080"));
    }
}

// T288 S3: a core off the VIC path takes the 60 Hz row on a 60 Hz-only screen: the page is as before (59.8, native, the fallback line)
static void off_vic_page_unchanged()
{
    PictureEnv env = vic_env_from(k_dynex, sizeof(k_dynex), VID_SYS_PAL50);
    env.vic_scale = false;
    Rig r(&testcore::desc, 0, "/usb0/cores/x.cfg", &env);
    CHECK(!r.why);
    video_current = video_pack(VID_SYS_PAL50, VID_HDMI_1080P);
    PictureModes pm;
    picture_modes(&r.c, &pm);
    CHECK(!pm.vic);
    CHECK(pm.fallback);
    int n60 = 0;
    for (int i = PIC_DEFAULT_ROWS; i < pm.n; i++) {
        CHECK(pm.row[i].refresh_dhz >= 590 && pm.row[i].refresh_dhz <= 600);
        n60++;
        CHECK_EQ(pm.row[i].native, !strcmp(pm.row[i].name, "1920 x 1080"));
    }
    CHECK(n60 > 0);
    char b[200];
    picmodes_info(&pm, b, sizeof(b));
    CHECK(strstr(b, "This screen names no 50 Hz modes; 60 Hz modes are listed."));
}

// T288 S4, S5: the question asked about a mode of a family the EDID does not name carries the hint; with a row of the family, or no EDID, it is the old text
static void question_hint()
{
    char b[300];
    picmodes_confirm_hint(8, "1280 x 720, 50.0 Hz", "1920 x 1080, 50.0 Hz", 50, b, sizeof(b));
    CHECK_STR(b, "1280 x 720, 50.0 Hz\nYour screen does not list 50 Hz - it may still work. Do you see the picture?\nIn 8 s 1920 x 1080, 50.0 Hz comes back.\n\nRETURN keeps it      LEFT or <- goes back now");
    picmodes_confirm_hint(8, "1280 x 720, 50.1 Hz", "1920 x 1080, 59.8 Hz", 50, b, sizeof(b), true);       // T288 D6: the VIC path keeps the family
    CHECK_STR(b, "1280 x 720, 50.1 Hz\nYour screen does not list 50 Hz - it may still work. Do you see the picture?\nIn 8 s the previous resolution comes back.\n\nRETURN keeps it      LEFT or <- goes back now");
    picmodes_confirm_hint(8, "1280 x 720, 50.1 Hz", "1920 x 1080, 59.8 Hz", 0, b, sizeof(b), true);        // T288 D6: the VIC path without a hint
    CHECK_STR(b, "1280 x 720, 50.1 Hz\nIn 8 s the previous resolution comes back.\n\nRETURN keeps it      LEFT or <- goes back now");
    picmodes_hint_text(60, b, sizeof(b));
    CHECK_STR(b, "Your screen does not list 60 Hz - it may still work. Do you see the picture?");
    picmodes_hint_text(0, b, sizeof(b));
    CHECK_STR(b, "");

    CoreDesc d = vic_core();
    {   // S4: PAL on the VIC path, the Dynex EDID (no 50 Hz row): the change to 720p asks with the hint
        PictureEnv env = vic_env_from(k_dynex, sizeof(k_dynex), VID_SYS_PAL50);
        Rig r(&d, 0, "/usb0/cores/x.cfg", &env);
        video_current = video_pack(VID_SYS_PAL50, VID_HDMI_1080P);
        picture_apply(&r.c, 3);                                // 1280 x 720
        CHECK(picture_confirm_pending());
        CHECK_EQ(picture_confirm_hint_hz(), 50);
        char nw[48], pv[48];
        picture_confirm_names(nw, sizeof(nw), pv, sizeof(pv));
        picmodes_confirm_hint(8, nw, pv, picture_confirm_hint_hz(), b, sizeof(b));
        CHECK(strstr(b, "Your screen does not list 50 Hz - it may still work. Do you see the picture?"));
        CHECK(strstr(b, "1280 x 720, 50."));
        picture_confirm_key();
        CHECK(!picture_confirm_pending() && picture_confirm_hint_hz() == 0);
    }
    {   // S4: an EDID with a 50 Hz row: the old text
        PictureEnv env = vic_env_50only(VID_SYS_PAL50);
        Rig r(&d, 0, "/usb0/cores/y.cfg", &env);
        video_current = video_pack(VID_SYS_PAL50, VID_HDMI_1080P);
        picture_apply(&r.c, 3);
        CHECK(picture_confirm_pending());
        CHECK_EQ(picture_confirm_hint_hz(), 0);
        picture_confirm_key();
    }
    {   // no EDID at all: the old text
        PictureEnv env;
        memset(&env, 0, sizeof(env));
        env.mask = EDID_LIST_NONE; env.no_edid = true; env.gateware = true; env.vic_scale = true; env.sys = VID_SYS_PAL50;
        Rig r(&d, 0, "/usb0/cores/n.cfg", &env);
        video_current = video_pack(VID_SYS_PAL50, VID_HDMI_1080P);
        picture_apply(&r.c, 3);
        CHECK(picture_confirm_pending());
        CHECK_EQ(picture_confirm_hint_hz(), 0);
        picture_confirm_key();
    }
    {   // S5: NTSC on the VIC path, an EDID with 50 Hz rows only: the hint names 60 Hz
        PictureEnv env = vic_env_50only(VID_SYS_NTSC60);
        Rig r(&d, 0, "/usb0/cores/m.cfg", &env);
        video_current = video_pack(VID_SYS_NTSC60, VID_HDMI_1080P);
        picture_apply(&r.c, 3);
        CHECK(picture_confirm_pending());
        CHECK_EQ(picture_confirm_hint_hz(), 60);
        picture_confirm_key();
    }
    {   // S5 control: NTSC, the Dynex EDID names 60 Hz rows: the old text
        PictureEnv env = vic_env_from(k_dynex, sizeof(k_dynex), VID_SYS_NTSC60);
        Rig r(&d, 0, "/usb0/cores/q.cfg", &env);
        video_current = video_pack(VID_SYS_NTSC60, VID_HDMI_1080P);
        picture_apply(&r.c, 3);
        CHECK(picture_confirm_pending());
        CHECK_EQ(picture_confirm_hint_hz(), 0);
        picture_confirm_key();
    }
}

// T288 D5 S8, S9: at a start the stored Picture is applied by boot_apply_settings (the host's 59.8 Hz hand-over, the PAL family now); that asks only when the EDID names no row of the family
// and the screen did not keep it before. A person's change (picture_apply from the menu, REST, web) asks as Q7 says.
static void start_and_person()
{
    CoreDesc d = vic_core();
    PictureEnv env = vic_env_from(k_dynex, sizeof(k_dynex), VID_SYS_PAL50);
    Rig r(&d, 0, "/usb0/cores/s.cfg", &env);
    int pi = picture_index(&r.ext);
    r.st->set(pi, 3);                                          // the stored Picture: 1280 x 720
    video_current = video_pack(VID_SYS_NTSC60, VID_HDMI_1080P); // the host's 59.8 Hz mode handed over
    boot_apply_settings(&r.c, true);
    CHECK(picture_confirm_pending());                          // S8: first start on this screen, no 50 Hz row in its EDID, never kept: asks, with the hint
    CHECK_EQ(picture_confirm_hint_hz(), 50);
    picture_confirm_key();                                     // a key keeps the picture: the screen is stored
    CHECK(!picture_confirm_pending());
    char v[80];
    CHECK(r.st->extra_get("Seen EDID", v, sizeof(v)));
    CHECK(picture_screen_confirmed(r.st, 50));
    CHECK(!picture_screen_confirmed(r.st, 60));
    // the same core on the same screen, started again: no question
    video_current = video_pack(VID_SYS_NTSC60, VID_HDMI_1080P);
    r.st->set(pi, 3);
    boot_apply_settings(&r.c, true);
    CHECK(!picture_confirm_pending());
    int sys = -1, hdmi = -1;
    CHECK(video_unpack(video_current, &sys, &hdmi) && sys == VID_SYS_PAL50 && hdmi == VID_HDMI_720P);   // the mode was applied all the same
    // S9: a person's change still asks, with the hint, although this screen kept the family
    r.st->set(pi, 4);
    picture_apply(&r.c, 4);                                    // 1920 x 1080
    CHECK(picture_confirm_pending());
    CHECK_EQ(picture_confirm_hint_hz(), 50);
    picture_confirm_key();
    // the stored screen is the settings' own: another core's settings ask again
    Rig r2(&d, 0, "/usb0/cores/other.cfg", &env);
    r2.st->set(picture_index(&r2.ext), 3);
    video_current = video_pack(VID_SYS_NTSC60, VID_HDMI_1080P);
    boot_apply_settings(&r2.c, true);
    CHECK(picture_confirm_pending());
    picture_confirm_key();
    {   // a valid EDID that names the family: no question at start
        PictureEnv e2 = vic_env_50only(VID_SYS_PAL50);
        Rig r3(&d, 0, "/usb0/cores/n.cfg", &e2);
        r3.st->set(picture_index(&r3.ext), 3);
        video_current = video_pack(VID_SYS_NTSC60, VID_HDMI_1080P);
        boot_apply_settings(&r3.c, true);
        CHECK(!picture_confirm_pending());
    }
    {   // D5: no EDID from the screen: the start asks as before, without the hint, and a key stores nothing
        PictureEnv e3;
        memset(&e3, 0, sizeof(e3));
        e3.mask = EDID_LIST_NONE; e3.no_edid = true; e3.gateware = true; e3.vic_scale = true; e3.sys = VID_SYS_PAL50;
        Rig r4(&d, 0, "/usb0/cores/z.cfg", &e3);
        r4.st->set(picture_index(&r4.ext), 3);
        video_current = video_pack(VID_SYS_NTSC60, VID_HDMI_1080P);
        boot_apply_settings(&r4.c, true);
        CHECK(picture_confirm_pending());
        CHECK_EQ(picture_confirm_hint_hz(), 0);
        picture_confirm_key();
        char v4[80];
        CHECK(!r4.st->extra_get("Seen EDID", v4, sizeof(v4)));
    }
}

// T170 F3: picture_set_system with the family the mode in force has already (the hand-over's family stood in the Picture list): the list follows the System Mode, nothing is asked,
// the stored Picture keeps its value
static void set_system_same_family()
{
    PictureEnv env = { EDID_ROW_MASK, 0, false, VID_SYS_NTSC60, false, false, false, false, false, false };
    Rig r(&testcore::desc, 0, "/usb0/cores/x.cfg", &env);
    CHECK(!r.why);
    int pi = picture_index(&r.ext);
    CHECK(pi >= 0);
    r.st->set(pi, 4);
    video_current = video_pack(VID_SYS_PAL50, VID_HDMI_1080P);
    PictureModes pm;
    memset(&pm, 0, sizeof(pm));
    picture_modes(&r.c, &pm);
    CHECK(pm.sys60);                                           // the hand-over's family
    picture_set_system(&r.c, VID_SYS_PAL50);
    memset(&pm, 0, sizeof(pm));
    picture_modes(&r.c, &pm);
    CHECK(!pm.sys60);                                          // the list follows the System Mode although the mode in force was PAL 50 already
    CHECK(!picture_confirm_pending());
    CHECK_EQ(r.st->value(pi), 4);
}

// T316 (3): a core whose System Mode values are rates ("50 Hz", "60 Hz": the CPC's System Mode, the PET's Refresh rate) has the rate alone on the page's foot. The value text decides,
// not the core: a row of "MHz" values, of other rates ("44100 Hz" / "48000 Hz") or of PAL / NTSC keeps the System Mode's full name.
static void rate_named_system()
{
    static const char *const hz[2] = { "60 Hz", "50 Hz" };
    static const char *const mhz[2] = { "20 MHz", "1 MHz" };
    static Setting own[3] = { testcore::settings[0], testcore::settings[1], { "Picture rate", hz, 2, 0, WHEN_LIVE, "test.set_a" } };
    CoreDesc d = testcore::desc;
    d.settings = own; d.nsettings = 3;
    PictureEnv env = { EDID_ROW_MASK, 0, false, VID_SYS_NTSC60, false, false, false, false, false, false };
    Rig r(&d, 0, "/usb0/cores/hz.cfg", &env);
    CHECK(!r.why);
    PictureModes pm;
    memset(&pm, 0, sizeof(pm));
    picture_modes(&r.c, &pm);
    CHECK_STR(pm.msys_name, "60 Hz");
    char b[200];
    picmodes_info(&pm, b, sizeof(b));
    CHECK(strstr(b, "The rate follows the System Mode: 60 Hz.") != 0);
    picture_set_system(&r.c, VID_SYS_PAL50);
    memset(&pm, 0, sizeof(pm));
    picture_modes(&r.c, &pm);
    CHECK_STR(pm.msys_name, "50 Hz");
    own[2].values = mhz;                                                   // a clock, not a rate of the picture
    Rig m(&d, 0, "/usb0/cores/mhz.cfg", &env);
    memset(&pm, 0, sizeof(pm));
    picture_modes(&m.c, &pm);
    CHECK_STR(pm.msys_name, "NTSC 60 Hz");
    static const char *const sample[2] = { "44100 Hz", "48000 Hz" };
    own[2].values = sample;                                                // rates, but not the two a System Mode has (a sample rate)
    Rig s(&d, 0, "/usb0/cores/sr.cfg", &env);
    CHECK(!s.why);
    picture_set_system(&s.c, VID_SYS_PAL50);
    memset(&pm, 0, sizeof(pm));
    picture_modes(&s.c, &pm);
    CHECK_STR(pm.msys_name, "PAL 50 Hz");
    picmodes_info(&pm, b, sizeof(b));
    CHECK(strstr(b, "The rate follows the System Mode: PAL 50 Hz.") != 0);
    own[2].values = hz;
    Rig t(&testcore::desc, 0, "/usb0/cores/t.cfg", &env);                  // PAL / NTSC values (no such row at all here): the full name
    memset(&pm, 0, sizeof(pm));
    picture_modes(&t.c, &pm);
    CHECK_STR(pm.msys_name, "NTSC 60 Hz");
}

// T316 (4): the Home panel's video line is the view the core set (Video::set_view, the VC-20's NTSC 200 x 244 of its 224 x 283), not the descriptor's size
static void home_video_line()
{
    Rig r(&testcore::desc, 0, "/usb0/cores/v.cfg");
    OpRegistry reg;
    picture_register(reg);
    const StateDef *sd = reg.find_state("video.line");
    CHECK(sd != 0);
    if (!sd) { return; }
    CHECK_STR(sd->get(&r.c), "320 x 200, scale 2");
    r.vid->set_view(300, 180);
    CHECK_STR(sd->get(&r.c), "300 x 180, scale 2");
    r.vid->set_view(0, 0);                                                 // the whole picture again
    CHECK_STR(sd->get(&r.c), "320 x 200, scale 2");
}

// T395 S4, S9: the core's reader takes the host's Sync pause and Confirm time from host.cfg [Video] (none, an unknown one: the defaults); the question waits that long, frozen
// when it began, and keys typed while the screen was dark are dropped
static void host_times()
{
    static const struct { const char *cfg; int pause; uint32_t confirm; } K[] = {
        { "[Video]\nSystem=PAL 50 Hz\n", 600, 12000 },
        { "[Video]\nSync pause=1 s\nConfirm time=20 s\n", 1000, 20000 },
        { "[Video]\nsync pause=Short\nConfirm time=8 s\n", 0, 8000 },
        { "[Video]\nSync pause=5 s\nConfirm time=never\n", 600, 12000 },
    };
    CoreDesc d = vic_core();
    for (const auto &k : K) {
        PictureEnv env = vic_env_from(k_dynex, sizeof(k_dynex), VID_SYS_PAL50);
        FakeFs fs;
        fs.put_text(setloc_cpath(SETF_HOST_CFG), k.cfg);
        Rig r(&d, &fs, "/usb0/cores/t.cfg", &env);
        video_current = video_pack(VID_SYS_PAL50, VID_HDMI_1080P);
        picture_start(&r.c, VID_SYS_PAL50, VID_HDMI_1080P);
        CHECK_EQ(video_sync_pause(), k.pause);
        CHECK_EQ(picture_confirm_ms(), k.confirm);
        picture_apply(&r.c, 3);                                // 1280 x 720
        CHECK(picture_confirm_pending());
        CHECK_EQ(picture_confirm_ms(), k.confirm);
        CHECK_EQ(r.io.keys_drops, k.pause ? 1 : 0);
        r.io.advance((k.confirm - 100) * 1000);
        picture_service(&r.c);
        CHECK(picture_confirm_pending());
        CHECK_EQ(picture_confirm_left_s(), 1);
        r.io.advance(100 * 1000);
        picture_service(&r.c);
        CHECK(!picture_confirm_pending());
    }
    video_set_sync_pause(0);
}

int main()
{
    host_times();
    rate_named_system();
    home_video_line();
    set_system_same_family();
    layout_table();
    fixed_frame();
    extension();
    modes_page();
    av_colour();
    picmodes_shared();
    edid_six_rows();
    vic_page_50_on_60only();
    off_vic_page_unchanged();
    question_hint();
    start_and_person();
    DONE("test_picture");
}
