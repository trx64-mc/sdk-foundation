// Video::select_picture with an alternative that is a frame buffer (format 1, RGB565): the layer is shown from the alternative's own buffer in
// the alternative's own window, and the primary's buffer and window come back. Example: the Atari ST core's Viking card, 1280 x 1024 next to
// the ST's 640 x 400. Before, the alternative kept the primary's front buffer (the ST's picture showed in the Viking's place), and a window of
// its own only when it had an h60 (the C128's capture has one): a frame buffer without h60 showed through the primary's 640 x 400.
#include "check.h"
#include "fakes.h"
#include "video.h"
#include "videomode.h"

int main()
{
    // the primary: 640 x 400, four buffers; FB_LATEST / FRAME_SEQ at 0x10 / 0x11, no FB_BASE / FB_STRIDE registers
    static const VideoDesc prim = { 640, 400, 1, 640, 340, 0x01100000u, 0x80000u, 4, 0x10, 0x11, 0, 0, 2, 0, 0 };
    // the alternative: 1280 x 1024 RGB565, one buffer of its own, no h60; x0 / y0 0: the place below comes from the layout, not from the descriptor
    static const VideoDesc alt  = { 1280, 1024, 1, 0, 0, 0x01A00000u, 0, 1, 0x10, 0x11, 0, 0, 2, 0, 0 };

    FakeIo io;
    PxRec px;
    Video v(prim, &px, &io);
    v.set_alt(&alt);
    v.init();
    v.set_mode(VID_HDMI_1080P, VID_SYS_PAL50);
    v.show();
    CHECK_EQ(v.picture(), 0);
    CHECK_EQ(px.last(PX_FRONT), 0x01100000u);
    CHECK_EQ(px.last(PX_SIZE), (400u << 16) | 640u);

    // the primary flips to buffer 2
    io.regs[0x10] = 0x82;
    io.regs[0x11] = 1;
    v.poll();
    const uint32_t b2 = 0x01100000u + 2u * 0x80000u;

    // the alternative: its buffer, its window (1280 x 1024 at 1:1, centred in 1920 x 1080: 320, 28), its row length
    v.select_picture(1);
    CHECK_EQ(v.picture(), 1);
    CHECK_EQ(px.last(PX_FRONT), 0x01A00000u);
    CHECK_EQ(px.last(PX_SIZE), (1024u << 16) | 1280u);
    CHECK_EQ(px.last(PX_STRIDE), 2560u);
    CHECK_EQ(px.last(PX_POS), (28u << 16) | 320u);

    // the primary's frames go on meanwhile: nothing is flipped on the layer
    int fronts = px.count(PX_FRONT);
    io.regs[0x10] = 0x83;
    io.regs[0x11] = 2;
    CHECK(!v.poll());
    CHECK_EQ(px.count(PX_FRONT), fronts);

    // back: the primary's buffer and window (its next flip moves it on as before)
    v.select_picture(0);
    CHECK_EQ(v.picture(), 0);
    CHECK_EQ(px.last(PX_FRONT), b2);
    CHECK_EQ(px.last(PX_SIZE), (400u << 16) | 640u);
    CHECK_EQ(px.last(PX_STRIDE), 1280u);
    // the primary's next poll catches up with the frames it missed: buffer 3
    CHECK(v.poll());
    CHECK_EQ(px.last(PX_BACK), 0x01100000u + 3u * 0x80000u);
    DONE("test_altfb");
}
