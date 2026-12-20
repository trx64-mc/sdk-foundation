// T268 B3 (TRX64-Ultimate U24 rows 4, 5, §5): machine:input over the base's own Keyboard_USB, JoystickOutput (host-app/software, the files the board links) and a
// virtual mouse of the bench. A batch is checked whole before anything is applied; press and release hold until released, a tap is queued and timed by the
// keyboard's 20 ms tick; with the menu open the keys go to the menu's key queue; release_all and restinput_release_all (a reset) let everything go; the mouse
// queue refuses a batch it has no room for (429).
// T333: a library's calls (restinput_keys_*, restinput_joy_*, restinput_held) on the same sources: taps with their own hold and gap in one queue with REST's,
// press and release, the keys let go without the joysticks and the other way round, a port set and let go, and the reset's release of what a library holds.
#include <string>
#include <vector>                                                  // the std headers first: keyboard_usb.h brings Gideon's integer.h, whose max() macro breaks them
#include "check.h"
#include "restinput.h"
#include "keyboard_usb.h"
#include "joystick_output.h"

extern "C" void wait_ms(int) { }                                   // Keyboard_C64 waits through it; nothing to wait for here
extern "C" uint16_t getMsTimer(void) { return 0; }                 // the USB keyboard's repeat clock (no USB report comes here)
extern "C" void outbyte(int c) { char ch = (char)c; fwrite(&ch, 1, 1, stdout); }   // small_printf's console (the JSON parser's text stream links it)

static std::vector<std::string> g_rep;
static bool g_att;
static bool m_attached(void) { return g_att; }
static void m_attach(void) { g_att = true; }
static void m_detach(void) { g_att = false; }
static uint8_t g_btn;
static void m_report(uint8_t b, int dx, int dy, int w, int p) { g_btn = b; g_rep.push_back(std::to_string(b) + " " + std::to_string(dx) + " " + std::to_string(dy) + " " + std::to_string(w) + " " + std::to_string(p)); }
static uint8_t m_buttons(void) { return g_btn; }
static const RestInputMouse g_mouse = { m_attached, m_attach, m_detach, m_report, m_buttons };

struct R { int status; std::string body; };
static R post(const std::string &b, bool menu = false, const char *ctype = "application/json")
{
    static char out[8192];
    R r;
    int n = restinput_serve(true, ctype, b.data(), (int)b.size(), menu, out, sizeof(out), &r.status);
    r.body = n >= 0 ? std::string(out, n) : "";
    return r;
}
static R get(bool menu = false)
{
    static char out[8192];
    R r;
    int n = restinput_serve(false, "", 0, 0, menu, out, sizeof(out), &r.status);
    r.body = n >= 0 ? std::string(out, n) : "";
    return r;
}
static bool has(const std::string &s, const char *p) { return s.find(p) != std::string::npos; }
// T333: one key of the matrix (input_api.h's row = byte, col = bit), and the key the REST matrix holds now as one letter for the tap timeline
static void key(uint8_t m[8], int row, int col) { memset(m, 0, 8); m[row] = (uint8_t)(1 << col); }
static char down_char(void)
{
    static const struct { int row, col; char ch; } k[] = { { 2, 1, 'R' }, { 3, 6, 'U' }, { 4, 7, 'N' }, { 0, 1, 'E' }, { 1, 2, 'A' }, { 3, 4, 'B' } };
    uint8_t m[8];
    bool rs;
    system_usb_keyboard.restSnapshot(m, rs);
    int bits = 0, n = 0;
    char got = '.';
    for (int r = 0; r < 8; r++) for (int c = 0; c < 8; c++) bits += (m[r] >> c) & 1;
    for (auto &x : k) if ((m[x.row] >> x.col) & 1) { got = x.ch; n++; }
    if (rs) { got = '*'; n++; }
    return n > 1 || bits > n - (rs ? 1 : 0) ? '?' : got;
}
static bool key_down(int row, int col)
{
    uint8_t m[8];
    bool rs;
    system_usb_keyboard.restSnapshot(m, rs);
    return (m[row] >> col) & 1;
}

int main()
{
    setvbuf(stdout, 0, _IONBF, 0);
    restinput_set_mouse(&g_mouse);
    static const char idle[] = "{\"keyboard\":{\"inputs\":[]},\"joysticks\":[{\"port\":1,\"inputs\":[]},{\"port\":2,\"inputs\":[]}],"
                               "\"mouse\":{\"attached\":false,\"inputs\":[],\"pending\":0},\"errors\":[]}";
    R g = get();
    CHECK_EQ(g.status, 200); CHECK_STR(g.body.c_str(), idle);

    // T333 S5, before any request: what a library holds is let go by the reset's restinput_release_all (the library's call marked the path used)
    uint8_t km[8], jl[2];
    bool krs;
    key(km, 1, 2);
    restinput_keys_press(km);
    restinput_joy_set(2, 0x10);
    CHECK(key_down(1, 2)); CHECK(has(get().body, "{\"port\":2,\"inputs\":[\"fire\"]}"));
    restinput_release_all();
    CHECK(!key_down(1, 2)); CHECK_STR(get().body.c_str(), idle);

    // refused before anything is applied: the type, an empty body, JSON that is not, one bad event of a batch (the first two are not applied either)
    CHECK_EQ(post("{}", false, "text/plain").status, 400);
    CHECK(has(post("{}", false, "text/plain").body, "Content type should be 'application/json'."));
    CHECK_EQ(post("").status, 400);
    CHECK_EQ(post("{\"events\":[").status, 400);
    R bad = post("{\"events\":[{\"kind\":\"keyboard\",\"inputs\":[\"a\"],\"transition\":\"press\"},"
                 "{\"kind\":\"joystick\",\"port\":2,\"inputs\":[\"fire\"],\"transition\":\"press\"},"
                 "{\"kind\":\"keyboard\",\"inputs\":[\"no_such_key\"],\"transition\":\"press\"}]}");
    CHECK_EQ(bad.status, 400); CHECK(has(bad.body, "{\"errors\":[\"events[2]: ")); CHECK(has(bad.body, "no_such_key"));
    CHECK(!key_down(1, 2));
    CHECK_STR(get().body.c_str(), idle);

    // press and release hold until released; `a` is row 1, column 2 (input_api.h)
    R p = post("{\"events\":[{\"kind\":\"keyboard\",\"inputs\":[\"a\"],\"transition\":\"press\"},{\"kind\":\"joystick\",\"port\":2,\"inputs\":[\"up\",\"fire\"],\"transition\":\"press\"}]}");
    CHECK_EQ(p.status, 200);
    CHECK(has(p.body, "\"keyboard\":{\"inputs\":[\"a\"]}") && has(p.body, "{\"port\":2,\"inputs\":[\"up\",\"fire\"]}") && has(p.body, "{\"port\":1,\"inputs\":[]}"));
    CHECK(key_down(1, 2));
    uint8_t j1, j2;
    JoystickOutput::instance().snapshot(j1, j2);
    CHECK_EQ(j2 & 0x11, 0); CHECK_EQ(j1 & 0x1F, 0x1F);
    for (int i = 0; i < 10; i++) system_usb_keyboard.tickRestOverlays();
    CHECK(key_down(1, 2));                                          // a press does not time out
    R rl = post("{\"events\":[{\"kind\":\"keyboard\",\"inputs\":[\"a\"],\"transition\":\"release\"},{\"kind\":\"joystick\",\"port\":2,\"inputs\":[\"up\"],\"transition\":\"release\"}]}");
    CHECK_EQ(rl.status, 200); CHECK(!key_down(1, 2)); CHECK(has(rl.body, "{\"port\":2,\"inputs\":[\"fire\"]}"));

    // a tap: queued, named in the answer, down for the keyboard's ticks, then up
    R t = post("{\"events\":[{\"kind\":\"keyboard\",\"inputs\":[\"return\"],\"transition\":\"tap\"}]}");
    CHECK_EQ(t.status, 200); CHECK(has(t.body, "\"keyboard\":{\"inputs\":[\"return\"]}"));
    bool seen_down = false;
    for (int i = 0; i < 8; i++) { system_usb_keyboard.tickRestOverlays(); seen_down |= key_down(0, 1); }
    CHECK(seen_down); CHECK(!key_down(0, 1));

    // the menu is open: a key goes to the menu's queue, not to the matrix (route_input_menu.h); the joystick still goes to the lines
    while (system_usb_keyboard.getch() >= 0) { }
    R m = post("{\"events\":[{\"kind\":\"keyboard\",\"inputs\":[\"return\"],\"transition\":\"tap\"}]}", true);
    CHECK_EQ(m.status, 200);
    CHECK_EQ(system_usb_keyboard.getch(), KEY_RETURN);
    for (int i = 0; i < 8; i++) { system_usb_keyboard.tickRestOverlays(); CHECK(!key_down(0, 1)); }

    // release_all in a batch, and the reset's restinput_release_all: nothing held afterwards
    post("{\"events\":[{\"kind\":\"keyboard\",\"inputs\":[\"a\"],\"transition\":\"press\"},{\"kind\":\"joystick\",\"port\":1,\"inputs\":[\"left\"],\"transition\":\"press\"}]}");
    CHECK(key_down(1, 2));
    R ra = post("{\"events\":[{\"kind\":\"release_all\"}]}");
    CHECK_EQ(ra.status, 200); CHECK_STR(ra.body.c_str(), idle); CHECK(!key_down(1, 2));
    post("{\"events\":[{\"kind\":\"keyboard\",\"inputs\":[\"a\"],\"transition\":\"press\"},{\"kind\":\"joystick\",\"port\":2,\"inputs\":[\"down\"],\"transition\":\"press\"}]}");
    restinput_release_all();
    CHECK_STR(get().body.c_str(), idle); CHECK(!key_down(1, 2));

    // the mouse: attached by its first event, the reports paced by the tick, a tap holds the button, release_all detaches it
    R mb = post("{\"events\":[{\"kind\":\"mouse\",\"inputs\":[\"left\"],\"transition\":\"tap\"},{\"kind\":\"mouse\",\"move\":{\"x\":5,\"y\":-3}}]}");
    CHECK_EQ(mb.status, 200); CHECK(has(mb.body, "\"attached\":true")); CHECK(restinput_mouse_pending() > 0);
    for (int i = 0; i < 400 && restinput_mouse_pending(); i++) restinput_tick(1);
    CHECK(!g_rep.empty() && g_rep[0].substr(0, 2) == "1 ");           // the button first
    bool moved = false;
    for (auto &s : g_rep) moved |= s.find(" 5 -3 ") != std::string::npos;
    CHECK(moved); CHECK_EQ(g_btn, 0);                                // and let go at the end
    std::string path = "{\"events\":[{\"kind\":\"mouse\",\"path\":[";
    for (int i = 0; i < 256; i++) path += i ? ",[1,1]" : "[1,1]";
    path += "]}]}";
    for (int i = 0; i < 4; i++) CHECK_EQ(post(path).status, 200);
    R full = post(path);
    CHECK_EQ(full.status, 429); CHECK(has(full.body, "wait for `mouse.pending` to fall"));
    R gm = get();
    CHECK(has(gm.body, "\"pending\":1024"));
    post("{\"events\":[{\"kind\":\"release_all\"}]}");
    CHECK_EQ(restinput_mouse_pending(), 0); CHECK(!g_att);

    // ---- T333: a library's calls
    // S1: taps in one queue, in the order of the calls: R U N RETURN with REST's hold and gap (0 0: 2 and 1 ticks), A with hold 3 and gap 4, B, RESTORE alone,
    // then a REST tap of RETURN, which keeps its 2 + 1. One letter per tick of the 20 ms timer: the key the REST matrix holds after it ('*' RESTORE, '.' none)
    static const int seq[][2] = { { 2, 1 }, { 3, 6 }, { 4, 7 }, { 0, 1 } };
    for (auto &q : seq) { key(km, q[0], q[1]); CHECK(restinput_keys_tap(km, false, 0, 0)); }
    key(km, 1, 2); CHECK(restinput_keys_tap(km, false, 3, 4));
    key(km, 3, 4); CHECK(restinput_keys_tap(km, false, 0, 0));
    CHECK(restinput_keys_tap(0, true, 0, 0));
    CHECK_EQ(post("{\"events\":[{\"kind\":\"keyboard\",\"inputs\":[\"return\"],\"transition\":\"tap\"}]}").status, 200);
    CHECK_EQ(down_char(), '.');                                       // queued: nothing is down before the timer's next tick
    std::string tl;
    for (int i = 0; i < 29; i++) { system_usb_keyboard.tickRestOverlays(); tl += down_char(); }
    CHECK_STR(tl.c_str(), "RR.UU.NN.EE.AAA....BB.**.EE..");
    // the queue holds 127 taps (one slot of the ring stays empty); the next is refused, nothing queued; the keys' release-all empties it
    key(km, 1, 2);
    int queued = 0;
    while (queued < 200 && restinput_keys_tap(km, false, 0, 0)) queued++;
    CHECK_EQ(queued, REST_TAP_QUEUE_SIZE - 1);
    restinput_keys_release_all();
    for (int i = 0; i < 8; i++) { system_usb_keyboard.tickRestOverlays(); CHECK_EQ(down_char(), '.'); }

    // S2: a held key stays over the ticks, the library's input_held and REST's GET name it, the release lets go
    key(km, 1, 7);                                                    // left_shift
    restinput_keys_press(km);
    for (int i = 0; i < 10; i++) system_usb_keyboard.tickRestOverlays();
    CHECK(key_down(1, 7));
    uint8_t hm[8];
    CHECK(restinput_held(hm, &krs, jl)); CHECK_EQ(hm[1], 0x80); CHECK(!krs); CHECK_EQ(jl[0], 0); CHECK_EQ(jl[1], 0);
    CHECK(has(get().body, "\"keyboard\":{\"inputs\":[\"left_shift\"]}"));
    restinput_keys_release(km);
    CHECK(!key_down(1, 7));

    // S3: the keys let go, the joystick lines stay
    key(km, 1, 2);
    restinput_keys_press(km);
    restinput_joy_set(2, 0x11);                                       // up + fire
    restinput_keys_release_all();
    CHECK(!key_down(1, 2));
    JoystickOutput::instance().snapshot(j1, j2);
    CHECK_EQ(j2 & 0x1F, 0x1F & ~0x11); CHECK_EQ(j1 & 0x1F, 0x1F);
    R s3 = get();
    CHECK(has(s3.body, "\"keyboard\":{\"inputs\":[]}") && has(s3.body, "{\"port\":2,\"inputs\":[\"up\",\"fire\"]}"));
    CHECK(restinput_held(hm, &krs, jl)); CHECK_EQ(jl[1], 0x11); CHECK_EQ(jl[0], 0);

    // S4: port 2 set to nothing lets go of it; port 1 untouched; a port that is not 1 or 2 changes nothing; fire2 of REST stays; the joysticks' release-all keeps the keys
    restinput_joy_set(2, 0);
    JoystickOutput::instance().snapshot(j1, j2);
    CHECK_EQ(j2 & 0x7F, 0x7F); CHECK_EQ(j1 & 0x7F, 0x7F);
    restinput_joy_set(3, 0x1F); restinput_joy_set(0, 0x1F);
    JoystickOutput::instance().snapshot(j1, j2);
    CHECK_EQ(j1 & 0x7F, 0x7F); CHECK_EQ(j2 & 0x7F, 0x7F);
    post("{\"events\":[{\"kind\":\"joystick\",\"port\":2,\"inputs\":[\"fire2\"],\"transition\":\"press\"}]}");
    restinput_joy_set(2, 0x01);                                       // up; fire2 stays REST's
    CHECK(restinput_held(0, 0, jl)); CHECK_EQ(jl[1], 0x21);
    restinput_joy_set(1, 0x04);
    restinput_keys_press(km);
    restinput_joy_release_all();
    CHECK(restinput_held(hm, &krs, jl)); CHECK_EQ(jl[0], 0); CHECK_EQ(jl[1], 0); CHECK_EQ(hm[1], 0x04);
    CHECK(key_down(1, 2));
    restinput_keys_release_all();
    CHECK_STR(get().body.c_str(), idle);
    DONE("test_restinput");
}
