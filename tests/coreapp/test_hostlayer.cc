// T294 D7, D8: the core application's host layer over /Flash/trx/host.cfg (HostCfgLayer, hostshare.h) and the fallback start (settings_start SS_FALLBACK,
// then picture_safe), over the fake medium, with the functions run.cc calls. Happy path only (coordinator brief, 2026-12-12).
#include <string>
#include "check.h"
#include "setloc.h"
#include "fakes.h"
#include "settings.h"
#include "hostshare.h"
#include "picture.h"
#include "videomode.h"
#include "ops.h"
#include "ops_glue.h"

static const char *const SYS[] = { "PAL", "NTSC", "PAL-60", "NTSC-50" };
static const char *const ONOFF[] = { "Off", "On" };
static const char *const SCALE[] = { "Integer", "Fit", "Fill" };              // VID_SCALE_*
static Setting items[3];

static void items_init(void)
{
    memset(items, 0, sizeof(items));
    items[0].key = "System Mode";
    items[0].values = SYS;
    items[0].nvalues = 4;
    items[0].def = 0;                                          // PAL, as the C128's record
    items[1].key = "Persist medium mounts";
    items[1].values = ONOFF;
    items[1].nvalues = 2;
    items[1].def = 1;
    items[2].key = SCALE_KEY;
    items[2].apply = SCALE_OP;
    items[2].values = SCALE;
    items[2].nvalues = VID_SCALE_COUNT;
    items[2].def = VID_SCALE_FIT;                              // the VIC path's default; the fallback start overrides it with Integer (picture_safe)
}

// What run.cc does after settings_start(SS_FALLBACK): picture_safe's overrides for this start. fb_ctx is the core's context of it (an operation runs on it).
static CoreDesc fb_desc;
static CoreCtx fb_ctx;
static int fallback_start(Settings &s)
{
    memset(&fb_desc, 0, sizeof(fb_desc));
    memset(&fb_ctx, 0, sizeof(fb_ctx));
    fb_desc.settings = items;
    fb_desc.nsettings = 3;
    fb_ctx.desc = &fb_desc;
    fb_ctx.settings = &s;
    return picture_safe(&fb_ctx);
}

// The C128's two items with the Picture and the Scale the VIC path adds (picture_extend over a screen of `mask`), the context run.cc makes, and the fallback
// start over the .cfg of `fs` as run.cc makes it (settings_start, picture_safe, picture_start)
struct PicRun {
    CoreDesc d, ext;
    Setting merged[SETTINGS_MAX];
    FakeIo io;
    PxRec px;
    Video *vid = 0;
    CoreCtx c;
    Settings *s = 0;
    int pi = -1;
    PicRun(uint16_t mask, uint32_t edid)
    {
        memset(&d, 0, sizeof(d));
        d.store = "C128";
        d.settings = items;
        d.nsettings = 2;
        PictureEnv env;
        memset(&env, 0, sizeof(env));
        env.mask = mask;
        env.edid_id = edid;
        env.gateware = true;
        env.vic_scale = true;
        env.sys = VID_SYS_PAL50;
        CHECK(!picture_extend(&d, &ext, merged, &env));
        pi = picture_index(&ext);
    }
    void start(FakeFs &fs)
    {
        s = new Settings(ext.settings, ext.nsettings, "C128", &fs, "/SD/cores/mach/mach.cfg", 0);
        settings_start(s, SS_FALLBACK);
        vid = new Video(ext.video, &px, &io);
        memset(&c, 0, sizeof(c));
        c.desc = &ext;
        c.io = &io;
        c.fs = &fs;
        c.settings = s;
        c.video = vid;
        picture_safe(&c);
        picture_start(&c, VID_SYS_NTSC60, VID_HDMI_1080P);
    }
    ~PicRun() { delete vid; delete s; }
};

static const char *HOSTCFG = "[Video]\nMode=From the screen\nSystem=PAL 60 Hz\n\n[Setup]\nWizard=none\n";
static const char *CFG = "/SD/cores/mach/mach.cfg";

static int sysval(Settings &s) { return s.value(s.find("System Mode")); }

int main()
{
    items_init();
    {   // T385 S4: the host's LED rows: [LED] LED 1=Drive, LED 2=Audio filter give 0x84 and 0x91; a row not named, an unknown value, no section and no file give 0x00
        FakeFs fs;
        fs.put_text(setloc_cpath(SETF_HOST_CFG), "[Video]\nSystem=PAL 60 Hz\n\n[LED]\nLED 1=Drive\nLED 2=Audio filter\n");
        HostCfgLayer hl(&fs);
        CHECK_EQ(hl.led(0), 0x84);
        CHECK_EQ(hl.led(1), 0x91);
        CHECK_EQ(hl.led(2), 0x00);
        Settings s(items, 2, "C128", &fs, CFG, &hl);                    // the settings' own read of the file afterwards gives the same
        settings_start(&s, SS_NORMAL);
        CHECK_STR(SYS[sysval(s)], "PAL-60");
        CHECK_EQ(hl.led(0), 0x84);
        fs.put_text(setloc_cpath(SETF_HOST_CFG), "[LED]\nLED 1=Rainbow\n");
        HostCfgLayer bad(&fs);
        CHECK_EQ(bad.led(0), 0x00);
        FakeFs none;
        HostCfgLayer empty(&none);
        CHECK_EQ(empty.led(0), 0x00);
        printf("T385 S4: the host's LED rows\n");
    }
    {   // T403 S6: the host's home folder ([File Browser]) is no core's Home Directory
        static const char *const TXT[] = { " ", "Not set" };
        Setting home[1];
        memset(home, 0, sizeof(home));
        home[0].key = "Home Directory";
        home[0].values = TXT;
        home[0].nvalues = 2;
        home[0].kind = 4;
        FakeFs fs;
        fs.put_text(setloc_cpath(SETF_HOST_CFG), "[File Browser]\nHome directory=/SD/games\n");
        HostCfgLayer hl(&fs);
        char v[80];
        CHECK(!hl.get("C128", "Home Directory", v, sizeof(v)));
        Settings s(home, 1, "C128", &fs, CFG, &hl);
        settings_start(&s, SS_NORMAL);
        CHECK_STR(s.text(0), " ");
        CHECK_EQ(s.layer(0), Settings::L_DEFAULT);
        printf("T403 S6: the host's home folder is not a core's\n");
    }
    {   // a core without a .cfg takes the host's PAL-60; its layer is the host's
        FakeFs fs;
        fs.put_text(setloc_cpath(SETF_HOST_CFG), HOSTCFG);
        HostCfgLayer hl(&fs);
        Settings s(items, 2, "C128", &fs, CFG, &hl);
        settings_start(&s, SS_NORMAL);
        CHECK_STR(SYS[sysval(s)], "PAL-60");
        CHECK_EQ(s.layer(s.find("System Mode")), Settings::L_HOST);
        char v[40];
        CHECK(!hl.get("C128", "Persist medium mounts", v, sizeof(v)));     // a key the host does not have gives nothing
        CHECK_EQ(s.layer(s.find("Persist medium mounts")), Settings::L_DEFAULT);
        printf("no .cfg: System Mode %s (host layer)\n", SYS[sysval(s)]);
    }
    {   // a core with its own saved PAL keeps it
        FakeFs fs;
        fs.put_text(setloc_cpath(SETF_HOST_CFG), HOSTCFG);
        fs.put_text(CFG, "[C128]\nSystem Mode=PAL\n");
        HostCfgLayer hl(&fs);
        Settings s(items, 2, "C128", &fs, CFG, &hl);
        settings_start(&s, SS_NORMAL);
        CHECK_STR(SYS[sysval(s)], "PAL");
        CHECK_EQ(s.layer(s.find("System Mode")), Settings::L_CORE);
    }
    {   // a host value the row maps to nothing gives nothing: the record's default
        FakeFs fs;
        fs.put_text(setloc_cpath(SETF_HOST_CFG), "[Video]\nSystem=SECAM\n");
        HostCfgLayer hl(&fs);
        Settings s(items, 2, "C128", &fs, CFG, &hl);
        settings_start(&s, SS_NORMAL);
        CHECK_EQ(s.layer(s.find("System Mode")), Settings::L_DEFAULT);
    }
    {   // S12 / S13 (D8): a saved PAL, a saved Scale and a persisted mount; the fallback start as run.cc makes it (settings_start, then picture_safe) runs the
        // host's PAL-60, Scale Integer and no medium, and writes nothing by itself; the next normal start has PAL, its Scale and the mount again
        FakeFs fs;
        fs.put_text(setloc_cpath(SETF_HOST_CFG), HOSTCFG);
        const std::string saved = "[C128]\nSystem Mode=PAL\nPersist medium mounts=On\nScale=Fill\nMount Drive A=/SD/games/disk.d64\n";
        fs.put_text(CFG, saved);
        HostCfgLayer hl(&fs);
        {
            Settings s(items, 3, "C128", &fs, CFG, &hl);
            settings_start(&s, SS_FALLBACK);
            CHECK_EQ(fallback_start(s), 1);                         // Scale, the one picture item here
            CHECK_STR(SYS[sysval(s)], "PAL-60");
            CHECK_STR(SCALE[s.value(s.find("Scale"))], "Integer");
            char m[200] = "";
            CHECK(!s.mount_get("Mount Drive A", m, sizeof(m)));
            CHECK(!s.safe() && s.fallback());
            CHECK_EQ(fs.writes, 0);                                 // the start wrote nothing
            printf("fallback start: System Mode %s, Scale %s, mount \"%s\", %d writes\n", SYS[sysval(s)], SCALE[s.value(s.find("Scale"))], m, fs.writes);
        }
        CHECK_EQ(fs.writes, 0);
        char back[256];
        int n = fs.load(CFG, back, sizeof(back));
        CHECK(n == (int)saved.size() && !memcmp(back, saved.data(), saved.size()));
        {
            Settings s(items, 3, "C128", &fs, CFG, &hl);
            settings_start(&s, SS_NORMAL);
            CHECK_STR(SYS[sysval(s)], "PAL");
            CHECK_STR(SCALE[s.value(s.find("Scale"))], "Fill");
            char m[200] = "";
            CHECK(s.mount_get("Mount Drive A", m, sizeof(m)));
            CHECK_STR(m, "/SD/games/disk.d64");
            printf("next start: System Mode %s, Scale %s, mount \"%s\"\n", SYS[sysval(s)], SCALE[s.value(s.find("Scale"))], m);
        }
    }
    {   // S16 (D8, review B1): in the fallback start the person sets System Mode = PAL-60: it is written at once, and every item, pad map and mount the run did
        // not change is still in the .cfg; the start's Scale Integer is not written; in the run itself value() never read the .cfg. A second change merges too.
        FakeFs fs;
        fs.put_text(setloc_cpath(SETF_HOST_CFG), "[Video]\nSystem=NTSC 60 Hz\n");
        fs.put_text(CFG, "[C128]\nSystem Mode=PAL\nPersist medium mounts=Off\nScale=Fill\nPad 1 map=abc\nMount Drive A=/SD/games/disk.d64\n");
        HostCfgLayer hl(&fs);
        {
            Settings s(items, 3, "C128", &fs, CFG, &hl);
            settings_start(&s, SS_FALLBACK);
            fallback_start(s);
            CHECK_EQ(fs.writes, 0);
            CHECK_STR(SYS[sysval(s)], "NTSC");                                  // the host's
            CHECK_STR(ONOFF[s.value(s.find("Persist medium mounts"))], "On");    // the record's default, not the saved Off
            CHECK(s.set(s.find("System Mode"), 2));
            CHECK_EQ(fs.writes, 1);                                             // the person's change: written at once
            CHECK_STR(ONOFF[s.value(s.find("Persist medium mounts"))], "On");    // the write did not bring the shadow into the run
            CHECK_STR(SCALE[s.value(s.find("Scale"))], "Integer");               // the start's override holds for the run
            char m[200] = "";
            CHECK(!s.mount_get("Mount Drive A", m, sizeof(m)));
            CHECK(s.extra_set("Pad 2 map", "xyz"));                              // a second change, merged as well
            CHECK_EQ(fs.writes, 2);
        }
        const std::string t = fs.text(CFG);
        printf("fallback, PAL-60 set:\n%s", t.c_str());
        CHECK(t.find("Scale=Integer") == std::string::npos);
        {
            Settings s(items, 3, "C128", &fs, CFG, &hl);
            settings_start(&s, SS_NORMAL);
            CHECK_STR(SYS[sysval(s)], "PAL-60");
            CHECK_STR(ONOFF[s.value(s.find("Persist medium mounts"))], "Off");
            CHECK_EQ(s.layer(s.find("Persist medium mounts")), Settings::L_CORE);
            CHECK_STR(SCALE[s.value(s.find("Scale"))], "Fill");
            char v[200] = "";
            CHECK(s.extra_get("Pad 1 map", v, sizeof(v)));
            CHECK_STR(v, "abc");
            CHECK(s.extra_get("Pad 2 map", v, sizeof(v)));
            CHECK_STR(v, "xyz");
            CHECK(s.mount_get("Mount Drive A", v, sizeof(v)));
            CHECK_STR(v, "/SD/games/disk.d64");
            printf("next start: System Mode %s, Scale %s, mount \"%s\"\n", SYS[sysval(s)], SCALE[s.value(s.find("Scale"))], v);
        }
    }
    {   // review B1: a mount the fallback run sets and removes again is gone from the file; one it never touched stays
        FakeFs fs;
        fs.put_text(CFG, "[C128]\nMount Drive A=/SD/a.d64\nMount Drive B=/SD/b.d64\n");
        Settings s(items, 2, "C128", &fs, CFG, 0);
        settings_start(&s, SS_FALLBACK);
        CHECK_EQ(fs.writes, 0);
        CHECK(s.mount_put("Mount Drive A", "/SD/new.d64"));
        CHECK(s.mount_put("Mount Drive A", 0));
        CHECK_EQ(fs.writes, 2);
        std::string t = fs.text(CFG);
        CHECK(t.find("Drive A") == std::string::npos);
        CHECK(t.find("Mount Drive B=/SD/b.d64") != std::string::npos);
    }
    {   // D8: a .cfg that could not be read at the fallback start is never written: the change runs, the file stays as it was
        FakeFs fs;
        const std::string saved = "[C128]\nSystem Mode=PAL\n";
        fs.put_text(CFG, saved);
        fs.fail_loads = 1;
        Settings s(items, 2, "C128", &fs, CFG, 0);
        settings_start(&s, SS_FALLBACK);
        CHECK(!s.set(s.find("System Mode"), 1));
        CHECK_EQ(sysval(s), 1);
        CHECK_EQ(fs.writes, 0);
        CHECK(fs.text(CFG) == saved);
    }
    {   // D19 (the known limit of D8): the fallback start keeps the .cfg's Seen EDID (T288 D5) in memory; a picture question answered in that run adds this screen
        // and the write keeps the other screens' tokens (and, through the shadow, the saved System Mode)
        FakeFs fs;
        fs.put_text(CFG, "[C128]\nSystem Mode=NTSC\nSeen EDID=11111111/50 22222222/60\n");
        static CoreDesc d;
        memset(&d, 0, sizeof(d));
        d.store = "C128";
        d.settings = items;
        d.nsettings = 2;                                                   // System Mode and Persist; the VIC path adds Picture and Scale
        PictureEnv env;
        memset(&env, 0, sizeof(env));
        env.mask = 0x0FC0;                                                 // a screen with 60 Hz rows only (rows 6-11)
        env.edid_id = 0x33333333u;
        env.gateware = true;
        env.vic_scale = true;
        env.sys = VID_SYS_PAL50;
        static Setting merged[SETTINGS_MAX];
        static CoreDesc ext;
        CHECK(!picture_extend(&d, &ext, merged, &env));
        Settings s(ext.settings, ext.nsettings, "C128", &fs, CFG, 0);
        settings_start(&s, SS_FALLBACK);
        FakeIo io;
        PxRec px;
        Video vid(ext.video, &px, &io);
        CoreCtx c;
        memset(&c, 0, sizeof(c));
        c.desc = &ext;
        c.io = &io;
        c.fs = &fs;
        c.settings = &s;
        c.video = &vid;
        picture_safe(&c);
        char v[80] = "";
        CHECK(s.extra_get("Seen EDID", v, sizeof(v)));
        CHECK_STR(v, "11111111/50 22222222/60");
        CHECK_STR(SYS[sysval(s)], "PAL");                                  // no host layer: the record's default, not the saved NTSC
        CHECK_EQ(fs.writes, 0);
        // the person picks 1280 x 720 in the core's menu: PAL's 50 Hz on a screen with 60 Hz rows only asks, with the hint; a key keeps it and stores this screen
        video_current = video_pack(VID_SYS_NTSC60, VID_HDMI_1080P);
        const int pi = picture_index(&ext);
        CHECK(s.set(pi, 3));
        picture_apply(&c, 3);
        CHECK(picture_confirm_pending());
        CHECK_EQ(picture_confirm_hint_hz(), 50);
        picture_confirm_key();
        const std::string t = fs.text(CFG);
        printf("fallback, a picture question answered:\n%s", t.c_str());
        CHECK(t.find("Seen EDID=11111111/50 22222222/60 33333333/50\n") != std::string::npos);
        CHECK(t.find("System Mode=NTSC\n") != std::string::npos);
    }
    {   // review SF1 (D8, S16): the fallback start, the .cfg holds a Picture row; the person picks another (written, asked) and nobody confirms: the start's override
        // is in force again and the file has the saved row back, not the override's "Default from Host"
        FakeFs fs;
        PicRun r(0x0FC0, 0x44444444u);
        const std::string row2 = r.ext.settings[r.pi].values[2];
        fs.put_text(CFG, "[C128]\nSystem Mode=NTSC\nPicture=" + row2 + "\n");
        r.start(fs);
        CHECK_EQ(r.s->value(r.pi), 0);                                         // the override of picture_safe
        CHECK_EQ(fs.writes, 0);
        video_current = video_pack(VID_SYS_NTSC60, VID_HDMI_1080P);
        CHECK(r.s->set(r.pi, 3));
        picture_apply(&r.c, 3);
        CHECK(picture_confirm_pending());
        CHECK_EQ(fs.writes, 1);                                                // the person's choice, written at once
        r.io.advance(60u * 1000u * 1000u);
        picture_service(&r.c);
        CHECK(!picture_confirm_pending());
        CHECK_EQ(r.s->value(r.pi), 0);                                         // the override again, for the rest of the run
        CHECK_EQ(r.s->layer(r.pi), Settings::L_DEFAULT);
        const std::string t = fs.text(CFG);
        printf("fallback, a Picture nobody confirmed (%d writes):\n%s", fs.writes, t.c_str());
        CHECK(t.find("Picture=" + row2 + "\n") != std::string::npos);
        CHECK(t.find("Default from Host") == std::string::npos);
        CHECK(t.find("System Mode=NTSC\n") != std::string::npos);
    }
    {   // review SF2 (D8): the saved Picture is a row the fallback's screen does not offer (one 60 Hz row); the person changes System Mode only: the saved Picture
        // line stays in the file
        FakeFs fs;
        PicRun r(0x0040, 0x55555555u);
        fs.put_text(CFG, "[C128]\nSystem Mode=NTSC\nPicture=1280 x 720\n");
        r.start(fs);
        CHECK(r.s->set(r.s->find("System Mode"), 2));
        const std::string t = fs.text(CFG);
        printf("fallback, a Picture row this screen does not offer, System Mode set:\n%s", t.c_str());
        CHECK(t.find("System Mode=PAL-60\n") != std::string::npos);
        CHECK(t.find("Picture=1280 x 720\n") != std::string::npos);
    }
    {   // review nit 1: Discard in the fallback start brings the start's state back (the host's defaults, the Scale override), not the .cfg's values; what the
        // person changed stays written
        FakeFs fs;
        fs.put_text(setloc_cpath(SETF_HOST_CFG), HOSTCFG);
        fs.put_text(CFG, "[C128]\nSystem Mode=PAL\nScale=Fill\n");
        HostCfgLayer hl(&fs);
        Settings s(items, 3, "C128", &fs, CFG, &hl);
        settings_start(&s, SS_FALLBACK);
        fallback_start(s);
        CHECK(s.set(s.find("System Mode"), 1));
        CHECK(s.set(s.find("Scale"), VID_SCALE_FIT));
        OpResult res;
        CHECK_EQ(ops_call(&fb_ctx, "settings.discard", 0, 0, &res), 0);
        CHECK(s.fallback());
        CHECK_STR(SYS[sysval(s)], "PAL-60");                                    // the host's, not the .cfg's PAL
        CHECK_STR(SCALE[s.value(s.find("Scale"))], "Integer");                   // the start's override again
        CHECK(fs.text(CFG).find("System Mode=NTSC\n") != std::string::npos);
        printf("fallback, Discard: System Mode %s, Scale %s (%s)\n", SYS[sysval(s)], SCALE[s.value(s.find("Scale"))], res.msg);
    }
    {   // review nit 6: the start's own Off (Persist's default) never removes the .cfg's mounts; the person's Off in the fallback start removes them, as a normal run
        FakeFs fs;
        fs.put_text(CFG, "[C128]\nPersist medium mounts=On\nMount Drive A=/SD/a.d64\n");
        Settings s(items, 2, "C128", &fs, CFG, 0);
        settings_start(&s, SS_FALLBACK);
        CHECK(s.mounts_clear(false));                                           // a reset applies the start's Off: nothing is written
        CHECK_EQ(fs.writes, 0);
        CHECK(s.set(s.find("Persist medium mounts"), 0));
        CHECK(s.mounts_clear(true));                                            // mediamounts.cc store_all: Off is the person's
        const std::string t = fs.text(CFG);
        CHECK(t.find("Mount ") == std::string::npos && t.find("Persist medium mounts=Off") != std::string::npos);
        CHECK_EQ(fs.writes, 2);
        printf("fallback, the person's Persist Off: %d writes, no Mount line left\n", fs.writes);
    }
    {   // review nit 5: a merged text over the 16 KB of a settings file is refused and the notice says so (not "read only, full or removed")
        FakeFs fs;
        std::string big = "[C128]\n";
        for (int k = 0; big.size() + 196 <= 16384; k++) {                     // lines of 196 bytes, kept by the shadow (a mount fits its slot)
            char l[220];
            snprintf(l, sizeof(l), "Mount D%03d=/SD/%s\n", k, std::string(180, 'x').c_str());
            big += l;
        }
        big += "Mount E=/SD/" + std::string(16380 - big.size() - 13, 'y') + "\n"; // 16380 bytes: a file the core reads; one item more does not fit
        CHECK(big.size() == 16380);
        fs.put_text(CFG, big);
        Settings s(items, 2, "C128", &fs, CFG, 0);
        settings_start(&s, SS_FALLBACK);
        CHECK(!s.set(s.find("System Mode"), 2));
        const char *notice = s.take_notice();
        CHECK(strstr(notice, "longer than the 16 KB") != 0);
        CHECK(fs.text(CFG) == big);
        printf("fallback, a merged text over 16 KB: %s\n", notice);
    }
    {   // T228 R21 as it was: the RESTORE start reads nothing and writes nothing; a change runs, the .cfg stays
        FakeFs fs;
        const std::string saved = "[C128]\nSystem Mode=PAL-60\nMount Drive A=/SD/a.d64\n";
        fs.put_text(CFG, saved);
        Settings s(items, 2, "C128", &fs, CFG, 0);
        settings_start(&s, SS_RESTORE);
        CHECK(s.safe() && !s.fallback());
        CHECK_STR(SYS[sysval(s)], "PAL");                                       // the default, the .cfg not read
        CHECK(s.set(s.find("System Mode"), 1));
        CHECK(s.mount_put("Mount Drive B", "/SD/b.d64"));
        CHECK_EQ(fs.writes, 0);
        CHECK(fs.text(CFG) == saved);
        printf("restore start: System Mode %s, %d writes\n", SYS[sysval(s)], fs.writes);
    }
    DONE("test_hostlayer");
}
