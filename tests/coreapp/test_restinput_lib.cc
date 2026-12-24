// T354 D16: a core that leaves the Ultimate's REST routes out is linked with restinput.cc and without restinput_http.cc (the block ultimate_rest). This unit is built that way (no restinput_serve, no
// input_api.h's parser): a library's keys and joystick lines of base 4.4 (T333) still run on the same sources, and the release of a reset (restinput_release_all, boot.cc) lets go of them.
#include <string>
#include <vector>                                                  // the std headers first: keyboard_usb.h brings Gideon's integer.h, whose max() macro breaks them
#include "check.h"
#include "restinput.h"
#include "keyboard_usb.h"
#include "joystick_output.h"

extern "C" void wait_ms(int) { }
extern "C" uint16_t getMsTimer(void) { return 0; }
extern "C" void outbyte(int c) { char ch = (char)c; fwrite(&ch, 1, 1, stdout); }

static void key(uint8_t m[8], int row, int col) { memset(m, 0, 8); m[row] = (uint8_t)(1 << col); }

int main()
{
    setvbuf(stdout, 0, _IONBF, 0);
    uint8_t km[8], hm[8], jl[2];
    bool krs;
    restinput_release_all();                                       // before the first call there is nothing to release, and nothing breaks
    key(km, 1, 7);
    restinput_keys_press(km);
    restinput_joy_set(2, 0x11);                                    // up + fire
    CHECK(restinput_held(hm, &krs, jl));
    CHECK_EQ(hm[1], 0x80); CHECK_EQ(jl[1], 0x11); CHECK_EQ(jl[0], 0);
    restinput_release_all();                                       // a reset: what a library holds goes, with no REST route having run
    CHECK(restinput_held(hm, &krs, jl));
    CHECK_EQ(hm[1], 0); CHECK_EQ(jl[0], 0); CHECK_EQ(jl[1], 0);
    key(km, 2, 1);
    CHECK(restinput_keys_tap(km, false, 0, 0));                    // a library's tap queues and times on the keyboard's tick
    restinput_tick(1);
    CHECK(restinput_held(hm, &krs, jl));
    restinput_keys_release(km);
    restinput_keys_release_all();
    restinput_joy_release_all();
    CHECK(restinput_held(hm, &krs, jl));
    CHECK_EQ(jl[0], 0); CHECK_EQ(jl[1], 0);
    DONE("test_restinput_lib");
}
