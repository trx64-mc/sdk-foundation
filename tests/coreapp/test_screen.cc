// T335: the screen service (S1, S3, S4, S6, S7, S8) with a recorded layer and a recorded board, and the freeze's volume (D3) and hook (D7) with the functions the board's run.cc calls:
// volume_freeze (volume.cc), hooks_freeze_start (hookhost.cc), the real Settings and descriptor of the Volume item. The service is pure (screensvc.cc): the layer's registers are a PxPort.
#include <string>
#include <vector>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "check.h"
#include "fakes.h"
#include "test_core.h"
#include "screensvc.h"
#include "volume.h"
#include "regset.h"
#include "ops_glue.h"
#include "hookhost.h"
#include "core_hooks.h"
#include "settings.h"
#include "libapi.h"

const CoreDesc *const core_table[] = { 0 };

struct RecPx : PxPort {
    struct W { uint32_t reg, v; };
    std::vector<W> w;
    int flips = 0, waits = 0;
    bool wait_ok = true;
    void w32(uint32_t reg, uint32_t v) { w.push_back({ reg, v }); }
    void flip_begin(uint32_t addr) { flips++; w.push_back({ PX_BACK, addr }); }
    bool flip_wait(uint32_t) { waits++; return wait_ok; }
    int last(uint32_t reg) const { int r = -1; for (auto &x : w) if (x.reg == reg) r = (int)x.v; return r; }
    int count(uint32_t reg) const { int n = 0; for (auto &x : w) n += x.reg == reg; return n; }
};

struct RecHost : ScreenHost {
    bool is_frozen = false, is_started = true;
    int app_on = 0, app_off = 0, opens = 0, flushes = 0;
    bool fail_app = false;
    uint32_t t = 0;
    ScreenOut out = {};
    std::vector<std::string> logs;
    bool frozen() { return is_frozen; }
    bool started() { return is_started; }
    bool layer_app(bool on) { (on ? app_on : app_off)++; return !(on && fail_app); }
    void flush_text() { flushes++; }
    void out_info(ScreenOut *o) { *o = out; }
    void open_menu() { opens++; }
    uint32_t now_ms() { return t; }
    void log(const char *l) { logs.push_back(l); }
};

static int g_lost;
static void lost_cb(void *u) { ++*(int *)u; }

struct Buf {
    uint16_t *px;
    void *raw;
    SvcSurface sf;
    Buf(int w, int h)
    {
        raw = malloc((size_t)w * h * 2 + 16);
        px = (uint16_t *)(((uintptr_t)raw + 15) & ~(uintptr_t)15);
        sf = { px, (uint32_t)w * h * 2, (uint16_t)w, (uint16_t)h };
    }
    ~Buf() { free(raw); }
};

static int g_start_calls, g_closed_calls, g_order;
static int g_start_order, g_closed_order;
static void hook_start() { g_start_calls++; g_start_order = ++g_order; }
static void hook_closed() { g_closed_calls++; g_closed_order = ++g_order; }
static int hook_nop(char *, int) { return 0; }

int main()
{
    // ---- S1 / S2 (the registers): the picture is the caller's, the buffer is shown where it says, the flip is the register of the next frame start
    {
        RecPx px; RecHost h; ScreenSvc s(&px, &h);
        CHECK_EQ(s.take(1, 0, 0), SCR_E_NOSERVICE);                              // not up
        s.set_enabled(true);
        CHECK_EQ(s.take(1, 0, 0), SCR_E_NOTFROZEN);                              // the machine runs
        h.is_frozen = true;
        Buf a(480, 270), b(480, 270);
        CHECK_EQ(s.show(1, &a.sf, 0, 0, 960, 540), SCR_E_NOTHELD);               // never took it
        CHECK_EQ(s.take(1, lost_cb, &g_lost), SCR_OK);
        CHECK_EQ(h.app_on, 1);
        CHECK(s.held());
        CHECK_EQ(s.take(2, 0, 0), SCR_E_TAKEN);                                   // one owner at a time
        CHECK_EQ(s.take(1, lost_cb, &g_lost), SCR_OK);                            // the owner again: replaces lost, no second layer_app
        CHECK_EQ(h.app_on, 1);
        CHECK_EQ(px.w.size(), 0u);                                                // the layer is untouched until the first show
        CHECK_EQ(s.show(1, &a.sf, 480, 270, 960, 540), SCR_OK);
        CHECK_EQ(px.last(PX_FRONT), (int)(uint32_t)(uintptr_t)a.px);
        CHECK_EQ(px.last(PX_SIZE), (270 << 16) | 480);
        CHECK_EQ(px.last(PX_STRIDE), 960);
        CHECK_EQ(px.last(PX_POS), (270 << 16) | 480);
        CHECK_EQ(px.last(PX_OSIZE), (540 << 16) | 960);
        CHECK_EQ(px.last(PX_GALPHA), 255);
        CHECK_EQ(px.last(PX_KEY), 0);
        CHECK_EQ(px.last(PX_CTRL), (2 << 4) | 2 | 1);                             // the whole factor 2 for a layer without PX_OSIZE, RGB565, on
        CHECK_EQ(px.flips, 0);
        CHECK_EQ(h.flushes, 1);                                                   // the text calls made before are drawn
        const size_t before = px.w.size();
        CHECK_EQ(s.show(1, &b.sf, 480, 270, 960, 540), SCR_OK);                   // the same place and size: the flip alone
        CHECK_EQ(px.w.size(), before + 1);
        CHECK_EQ(px.last(PX_BACK), (int)(uint32_t)(uintptr_t)b.px);
        CHECK_EQ(px.flips, 1);
        CHECK_EQ(s.wait_flip(1, 40), SCR_OK);
        CHECK_EQ(px.waits, 1);
        CHECK_EQ(s.wait_flip(1, 40), SCR_OK);                                     // nothing pending
        CHECK_EQ(px.waits, 1);
        CHECK_EQ(s.show(1, &a.sf, 480, 270, 960, 540), SCR_OK);
        px.wait_ok = false;
        CHECK_EQ(s.wait_flip(1, 40), SCR_E_FLIP);
        px.wait_ok = true;
        const int ctrl_writes = px.count(PX_CTRL);
        CHECK_EQ(s.show(1, &b.sf, 0, 0, 480, 270), SCR_OK);                       // another place and size: off, the whole set, on
        CHECK_EQ(px.count(PX_CTRL), ctrl_writes + 2);
        CHECK_EQ(px.last(PX_POS), 0);
        CHECK_EQ(px.last(PX_OSIZE), (270 << 16) | 480);
        CHECK_EQ(s.key(1, true, 0x0841), SCR_OK);
        CHECK_EQ(px.last(PX_KEY), 0x10841);
        CHECK_EQ(s.alpha(1, 128), SCR_OK);
        CHECK_EQ(px.last(PX_GALPHA), 128);
        CHECK_EQ(s.key(2, true, 0), SCR_E_NOTHELD);
        // arguments
        CHECK_EQ(s.show(1, 0, 0, 0, 10, 10), SCR_E_ARG);
        CHECK_EQ(s.show(1, &a.sf, 0, 0, 0, 10), SCR_E_ARG);
        SvcSurface bad = a.sf;
        bad.bytes -= 2;
        CHECK_EQ(s.show(1, &bad, 0, 0, 10, 10), SCR_E_ARG);
        bad = a.sf;
        bad.px = (uint16_t *)((uintptr_t)a.px + 2);
        CHECK_EQ(s.show(1, &bad, 0, 0, 10, 10), SCR_E_ARG);                       // not 16-byte aligned
        // give_back: the layer off, the base's again, no call of `lost`
        CHECK_EQ(s.give_back(2), SCR_E_NOTHELD);
        CHECK_EQ(s.give_back(1), SCR_OK);
        CHECK_EQ(px.last(PX_CTRL) & 1, 0);
        CHECK_EQ(h.app_off, 1);
        CHECK_EQ(g_lost, 0);
        CHECK(!s.held());
        CHECK_EQ(s.show(1, &a.sf, 0, 0, 10, 10), SCR_E_NOTHELD);
    }
    // ---- S3 (D6): the menu key takes the picture back and tells the caller; once only
    {
        RecPx px; RecHost h; ScreenSvc s(&px, &h);
        s.set_enabled(true);
        h.is_frozen = true;
        Buf a(320, 200);
        g_lost = 0;
        CHECK_EQ(s.take(7, lost_cb, &g_lost), SCR_OK);
        CHECK_EQ(s.show(7, &a.sf, 10, 10, 640, 400), SCR_OK);
        CHECK(s.menu_key());
        CHECK_EQ(g_lost, 1);
        CHECK_EQ(h.app_off, 1);
        CHECK_EQ(px.last(PX_CTRL) & 1, 0);                                        // the layer is off before the base draws
        CHECK(!s.held());
        CHECK_EQ(s.show(7, &a.sf, 10, 10, 640, 400), SCR_E_NOTHELD);              // the caller is told by the result as well
        CHECK(!s.menu_key());                                                      // nothing held: the key is the menu's
        CHECK_EQ(g_lost, 1);
        // the menu closes for another reason: the same take-back, and `lost` too
        CHECK_EQ(s.take(7, lost_cb, &g_lost), SCR_OK);
        CHECK(s.menu_closing());
        CHECK_EQ(g_lost, 2);
    }
    // ---- S4 (D1): the owner ends (a released library, an application that returns): the base takes the picture back, no call
    {
        RecPx px; RecHost h; ScreenSvc s(&px, &h);
        s.set_enabled(true);
        h.is_frozen = true;
        Buf a(320, 200);
        g_lost = 0;
        CHECK_EQ(s.take(3, lost_cb, &g_lost), SCR_OK);
        CHECK_EQ(s.show(3, &a.sf, 0, 0, 640, 400), SCR_OK);
        s.drop_owner(4);                                                           // another image: nothing
        CHECK(s.held());
        s.drop_owner(3);
        CHECK(!s.held());
        CHECK_EQ(h.app_off, 1);
        CHECK_EQ(px.last(PX_CTRL) & 1, 0);
        CHECK_EQ(g_lost, 0);
        CHECK_EQ(s.take(5, 0, 0), SCR_OK);                                         // free again
        s.set_enabled(false);                                                      // the core ends: dropped too
        CHECK(!s.held());
    }
    // ---- S8 (D7): a library starts a freeze: the menu key's open, then (SCR_FREEZE_TAKE) the picture
    {
        RecPx px; RecHost h; ScreenSvc s(&px, &h);
        h.is_started = false;
        CHECK_EQ(s.freeze(1, 0, 0, 0), SCR_E_NOSERVICE);
        s.set_enabled(true);
        CHECK_EQ(s.freeze(1, 0, 0, 0), SCR_E_NOSERVICE);                           // the core has not started
        h.is_started = true;
        CHECK_EQ(s.freeze(1, 2, 0, 0), SCR_E_ARG);
        g_lost = 0;
        CHECK_EQ(s.freeze(1, SCR_FREEZE_TAKE, lost_cb, &g_lost), SCR_OK);
        s.pass();
        CHECK_EQ(h.opens, 1);                                                      // the menu key's path
        s.pass();
        CHECK_EQ(h.opens, 1);                                                      // asked once
        CHECK(!s.held());
        h.is_frozen = true;                                                        // the machine is held: the open went through
        s.pass();
        CHECK(s.held());
        CHECK_EQ(h.app_on, 1);
        CHECK(s.menu_key());
        CHECK_EQ(g_lost, 1);                                                       // the lost of the freeze call
        // a freeze without a picture: the menu shows, nothing is taken
        CHECK_EQ(s.freeze(1, 0, 0, 0), SCR_OK);
        s.pass();
        CHECK(!s.held());
        CHECK_EQ(h.opens, 1);                                                      // frozen already: not opened again
        // a request that never becomes a freeze goes
        h.is_frozen = false;
        CHECK_EQ(s.freeze(1, SCR_FREEZE_TAKE, 0, 0), SCR_OK);
        h.t += SCR_FREEZE_WAIT_MS + 1;
        s.pass();
        CHECK_EQ(h.opens, 1);
        CHECK_EQ(h.logs.size(), 1u);
        h.is_frozen = true;
        s.pass();
        CHECK(!s.held());                                                          // dropped: nothing is taken late
        // the end of the asking library drops its request
        h.is_frozen = false;
        CHECK_EQ(s.freeze(9, SCR_FREEZE_TAKE, 0, 0), SCR_OK);
        s.drop_owner(9);
        s.pass();
        CHECK_EQ(h.opens, 1);
    }
    // ---- info
    {
        RecPx px; RecHost h; ScreenSvc s(&px, &h);
        s.set_enabled(true);
        h.out = {};
        h.out.caps = SCR_CAP_FLIP | SCR_CAP_FREE_SIZE;
        h.out.out_w = 1920; h.out.out_h = 1080; h.out.canvas_w = 960; h.out.canvas_h = 540;
        h.out.pic = true; h.out.pic_x = 160; h.out.pic_y = 0; h.out.pic_w = 1600; h.out.pic_h = 1080;
        SvcScreenInfo i;
        memset(&i, 0, sizeof(i));
        CHECK_EQ(s.info(1, &i), SCR_E_ARG);                                        // the caller names its header's size
        i.size = sizeof(i);
        CHECK_EQ(s.info(1, &i), SCR_OK);
        CHECK_EQ(i.caps, SCR_CAP_FLIP | SCR_CAP_FREE_SIZE);
        CHECK_EQ(i.out_w, 1920);
        CHECK_EQ(i.canvas_h, 540);
        CHECK_EQ(i.pic_x, 160);
        CHECK_EQ(i.pic_w, 1600);
        CHECK_EQ(i.state, 0u);
        h.is_frozen = true;
        s.take(1, 0, 0);
        i.size = sizeof(i);
        s.info(1, &i);
        CHECK_EQ(i.state, SCR_ST_FROZEN | SCR_ST_HELD);
        i.size = sizeof(i);
        s.info(2, &i);
        CHECK_EQ(i.state, SCR_ST_FROZEN | SCR_ST_OTHER);
        h.out.pic = false;
        i.size = sizeof(i);
        s.info(1, &i);
        CHECK_EQ(i.pic_w, 0);                                                      // the base does not know where the picture lies
    }
    // ---- the layer's hand-over fails: take() answers SCR_E_LAYER, nothing is held, show() writes no register
    {
        RecPx px; RecHost h; ScreenSvc s(&px, &h);
        s.set_enabled(true);
        h.is_frozen = true;
        h.fail_app = true;
        Buf a(480, 270);
        CHECK_EQ(s.take(1, lost_cb, &g_lost), SCR_E_LAYER);
        CHECK(!s.held());
        CHECK_EQ(h.app_off, 1);                                                    // the wish to hold is withdrawn
        CHECK_EQ(s.show(1, &a.sf, 0, 0, 960, 540), SCR_E_NOTHELD);
        CHECK_EQ(px.w.size(), 0u);
        CHECK_EQ(s.take(2, 0, 0), SCR_E_LAYER);                                    // another caller is not blocked by the failed one
        h.fail_app = false;
        CHECK_EQ(s.take(2, 0, 0), SCR_OK);
        CHECK(s.held());
    }
    // ---- S6 (D3): a freeze mutes the core's Volume register, the stored setting is never touched
    {
        // the base's own item: the host's master volume
        CoreDesc d = testcore::desc, out;
        Setting store[SETTINGS_MAX];
        CHECK(volume_extend(&d, &out, store) == 0);
        FakeIo io; FakeFs fs; CoreCtx c;
        memset(&c, 0, sizeof(c));
        c.desc = &out; c.io = &io; c.fs = &fs;
        Settings *st = new Settings(out.settings, out.nsettings, out.store, &fs, "/sd/cores/mute.cfg", 0);
        st->load();
        c.settings = st;
        const int vi = st->find(VOLUME_KEY);
        CHECK(vi >= 0);
        st->set(vi, 30);                                                           // the person's 150 %
        volume_freeze(&c, true);
        CHECK_EQ(io.vol_log.size(), 1u);
        CHECK_EQ(io.vol_log.back().v, 0);
        CHECK_EQ(st->value(vi), 30);                                               // nothing stored for the mute
        volume_freeze(&c, true);                                                   // once per freeze
        CHECK_EQ(io.vol_log.size(), 1u);
        volume_freeze(&c, false);
        CHECK_EQ(io.vol_log.size(), 2u);
        CHECK_EQ(io.vol_log.back().v, volume_byte(30));
        volume_freeze(&c, false);
        CHECK_EQ(io.vol_log.size(), 2u);
        // frozen, the person turns Volume in the open menu: the register stays muted, the unfreeze writes the new value
        volume_freeze(&c, true);
        st->set(vi, 10);
        OpIn vin[1] = { in_int("value", 10) };
        OpResult vr;
        CHECK_EQ(ops_call(&c, VOLUME_OP, vin, 1, &vr), 0);
        CHECK_EQ(io.vol_log.back().v, 0);                                          // still silent after the write
        CHECK_EQ(st->value(vi), 10);
        volume_freeze(&c, false);
        CHECK_EQ(io.vol_log.back().v, volume_byte(10));
        CHECK_EQ(st->value(vi), 10);
        st->set(vi, 30);
        // a crash during the freeze: the next start reads the stored value, which is the person's
        volume_freeze(&c, true);
        Settings *again = new Settings(out.settings, out.nsettings, out.store, &fs, "/sd/cores/mute.cfg", 0);
        again->load();
        CHECK_EQ(again->value(again->find(VOLUME_KEY)), 30);
        volume_freeze(&c, false);
        delete again;
        delete st;
    }
    {
        // an item bound to a register shared with another item: the mute changes the Volume bits only, and the unfreeze writes the register as the settings say
        static const uint8_t vol_bytes[4] = { 0x00, 0x04, 0x08, 0x0C };
        static const RegBind vol_bind = { 0x40, 0, 0x0F, vol_bytes };
        static const RegBind other_bind = { 0x40, 4, 0x03, 0 };
        static const char *const vv[] = { "Off", "Low", "Mid", "High" };
        static const char *const ov[] = { "0", "1", "2", "3" };
        static const Setting two[2] = {
            { "Volume", vv, 4, 3, WHEN_LIVE, 0, &vol_bind },
            { "Other", ov, 4, 2, WHEN_LIVE, 0, &other_bind },
        };
        CoreDesc d = testcore::desc;
        d.settings = two;
        d.nsettings = 2;
        FakeIo io; FakeFs fs; CoreCtx c;
        memset(&c, 0, sizeof(c));
        c.desc = &d; c.io = &io; c.fs = &fs;
        Settings *st = new Settings(d.settings, d.nsettings, d.store, &fs, "/sd/cores/mute2.cfg", 0);
        st->load();
        c.settings = st;
        const uint8_t expect_full = regset_value(&c, 0x40);
        CHECK_EQ(expect_full, 0x2C);                                               // Volume High 0x0C | Other 2 << 4 ... 0x20
        volume_freeze(&c, true);
        CHECK_EQ(io.log.size(), 1u);
        CHECK_EQ(io.log.back().reg, 0x40u);
        CHECK_EQ(io.log.back().v, 0x20);                                           // the Volume bits at their lowest, the other item's bits as they were
        CHECK_EQ(st->value(0), 3);
        volume_freeze(&c, false);
        CHECK_EQ(io.log.size(), 2u);
        CHECK_EQ(io.log.back().v, expect_full);
        // frozen, a commit of the register (any write bound to it) keeps the Volume bits at their lowest; the unfreeze writes the new value
        volume_freeze(&c, true);
        st->set(0, 2);
        regset_commit(&c, 0x40);
        CHECK_EQ(io.log.back().v, 0x20);
        volume_freeze(&c, false);
        CHECK_EQ(io.log.back().v, 0x28);
        CHECK_EQ(st->value(0), 2);
        volume_reset();
        CHECK(!volume_muted());
        delete st;
    }
    {
        // a core with no Volume item has nothing to mute, and the pair of calls leaves the state clean
        FakeIo io; FakeFs fs; CoreCtx c;
        memset(&c, 0, sizeof(c));
        c.desc = &testcore::desc; c.io = &io; c.fs = &fs;
        Settings *st = new Settings(testcore::desc.settings, testcore::desc.nsettings, testcore::desc.store, &fs, "/sd/cores/mute3.cfg", 0);
        st->load();
        c.settings = st;
        volume_freeze(&c, true);
        CHECK_EQ(io.vol_log.size(), 0u);
        CHECK_EQ(io.log.size(), 0u);
        volume_freeze(&c, false);
        CHECK(!volume_muted());
        delete st;
    }
    // ---- S7 (D7): the hook runs at every start of a freeze, menu_closed at every close; a table that ends before it is no call
    {
        CoreHooks t;
        memset(&t, 0, sizeof(t));
        t.size = sizeof(t);
        t.init = hook_nop;
        t.freeze_start = hook_start;
        t.menu_closed = hook_closed;
        CHECK_EQ(hooks_attach_table(&t, sizeof(t), 0, 0, 0), 0);
        // the board's order in run.cc: the machine stops, the hook, the volume (volume_freeze), the menu; at the close: menu_closed, the volume back, the machine runs
        for (int freeze = 1; freeze <= 3; freeze++) {                              // the menu key, a library's request, a hotkey: one path
            CHECK(hooks_freeze_start());
            CHECK_EQ(g_start_calls, freeze);
            CHECK(hooks_menu_closed());
            CHECK_EQ(g_closed_calls, freeze);
            CHECK(g_start_order < g_closed_order);
        }
        hooks_detach();
        CHECK(!hooks_freeze_start());                                              // no table: no call
        CoreHooks old;
        memset(&old, 0, sizeof(old));
        old.size = (uint32_t)offsetof(CoreHooks, freeze_start);                    // a library built before 4.4
        old.menu_closed = hook_closed;
        CHECK_EQ(hooks_attach_table(&old, old.size, 0, 0, 0), 0);
        CHECK(!hooks_freeze_start());
        CHECK_EQ(g_start_calls, 3);
        CHECK(hooks_menu_closed());
        hooks_detach();
    }
    DONE("test_screen");
}
