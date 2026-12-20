// T316 (app package, video): the picture window of each family (fbwin.h fbwin_spec). A descriptor names the spec of the 60 Hz family beside its own
// (CoreDesc::fbwin60, TOML [fbwin60]); fbwin_poll picks it at every call by the machine's family (Video::machine_sys) and never keeps one. The specs are the
// A1200's numbers (PAL: origin 27, 286 stream lines, the largest window 270 lines; NTSC: origin 22, 241, 231), the display window the standard NTSC screen
// (0x81..0x1C1 x 0x2C..0xF4): the PAL spec centres it at line 0 with 234 lines, the NTSC spec at line 7 with 230. A service that kept the spec it started with
// would stay at 0 / 234 after the switch to NTSC. A descriptor with one spec (fbwin60 null) keeps it in both families, as before. The same descriptor made
// from a record (golden/desc_fam60.toml, compiled by the real tool, read by the real reader) carries both specs and the 60 Hz shape of its picture; the
// same record with h60 alone (DESC_H60.bin, 21 words) is a 60 Hz shape too.
//
//   test_fbwin_family DESC_FAM60.bin DESC_H60.bin
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include "check.h"
#include "fakes.h"
#include "engines.h"
#include "fbwin.h"
#include "video.h"
#include "videomode.h"
#include "descrec.h"

enum { FEAT = 0x0C, CTRL = 0xA0, DIW_H = 0xC0, DIW_V = 0xC4, SKIP_X = 0xD0, SKIP_Y = 0xD2, COLS = 0xD4, LINES = 0xD6, LATEST = 0x10, SEQ = 0x11 };

static const FbWinSpec pal = { FEAT, 0x08, CTRL, 0x02, DIW_H, DIW_V, SKIP_X, SKIP_Y, COLS, LINES, 2, 182, 27, 753, 286, 36, 10, 90, 270, 100, 60, 1000, 2000 };
static const FbWinSpec ntsc = { FEAT, 0x08, CTRL, 0x02, DIW_H, DIW_V, SKIP_X, SKIP_Y, COLS, LINES, 2, 182, 22, 753, 241, 36, 10, 90, 231, 100, 60, 1000, 2000 };
static const VideoDesc picture = { 720, 540, 2, 240, 0, 0x01000000u, 0x100000u, 3, LATEST, SEQ, 0, 0, 2 };

struct Rig {
    FakeIo io; PxRec px; CoreDesc d; CoreCtx c; Video vid;
    Rig(const FbWinSpec *f60) : vid(picture, &px, &io)
    {
        memset(&d, 0, sizeof(d));
        d.video = picture;
        d.fbwin = &pal;
        d.fbwin60 = f60;
        memset(&c, 0, sizeof(c));
        c.desc = &d; c.io = &io; c.video = &vid;
        io.regs[FEAT] = 0x08;
        uint32_t h = 0x81 | (0x1C1u << 16), v = 0x2C | (0xF4u << 16);       // the standard NTSC screen's display window
        for (int i = 0; i < 4; i++) {
            io.regs[DIW_H + i] = (uint8_t)(h >> (8 * i));
            io.regs[DIW_V + i] = (uint8_t)(v >> (8 * i));
        }
        engines_of(&c);
        vid.init();
        vid.show();
        io.delay_ms(1000);
        fbwin_poll(&c);                                                    // initialises: the window the gateware powers up with
    }
    // a look every 100 ms and a frame each poll, for `ms`: long enough for ten agreeing looks, the 2 s between two moves, the settle and the frames
    void run(int ms)
    {
        for (int t = 0; t < ms; t += 50) {
            io.delay_ms(50);
            io.regs[SEQ]++;
            fbwin_poll(&c);
        }
    }
    int skip_y() const { return io.regs[SKIP_Y]; }
    int lines() const { return io.regs[LINES] | io.regs[LINES + 1] << 8; }
};

typedef std::vector<uint8_t> Bytes;
static uint32_t rd(const Bytes &b, uint32_t o) { return b[o] | b[o + 1] << 8 | b[o + 2] << 16 | (uint32_t)b[o + 3] << 24; }
static Bytes slurp(const std::string &p)
{
    std::ifstream f(p.c_str(), std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    std::string t = s.str();
    return Bytes(t.begin(), t.end());
}

// the reader on a copy of the bytes (it keeps pointers into them); why gets its refusal
static int parse(const Bytes &b, DescRecord *rec, char *why, size_t n)
{
    uint8_t *x = new uint8_t[b.size()];
    memcpy(x, b.data(), b.size());
    why[0] = 0;
    return descrec_parse(x, (uint32_t)b.size(), rec, why, n);
}

// the offset of section 2 ([video] with [freeze]) in a record, 0 when it has none
static uint32_t video_section(const Bytes &b)
{
    const uint32_t sec = rd(b, DESCREC_HEADER_V5), end = sec + rd(b, DESCREC_HEADER_V5 + 4);
    for (uint32_t o = sec; o + 8 <= end; o += 8 + rd(b, o + 4)) {
        if (rd(b, o) == 2) {
            return o;
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    // the two computes the service must reach (fbwin_compute is pure)
    {
        FbWin w;
        CHECK(fbwin_compute(pal, 720, 270, 0x81, 0x1C1, 0x2C, 0xF4, &w));
        CHECK(w.skip_x == 36 && w.skip_y == 0 && w.cols == 90 && w.lines == 234);
        CHECK(fbwin_compute(ntsc, 720, 270, 0x81, 0x1C1, 0x2C, 0xF4, &w));
        CHECK(w.skip_x == 36 && w.skip_y == 7 && w.cols == 90 && w.lines == 230);
    }

    // the spec in force: the 60 Hz family's while the machine runs one (NTSC 60, PAL 60), else the descriptor's own; one spec serves both
    {
        Rig r(&ntsc);
        CHECK(fbwin_spec(&r.c) == &pal);                                   // the machine's family was never told: the HDMI row's, PAL before any mode
        r.vid.set_machine_sys(VID_SYS_NTSC60);
        CHECK(fbwin_spec(&r.c) == &ntsc);
        r.vid.set_machine_sys(VID_SYS_PAL60);
        CHECK(fbwin_spec(&r.c) == &ntsc);
        r.vid.set_machine_sys(VID_SYS_NTSC50);
        CHECK(fbwin_spec(&r.c) == &pal);
        r.c.video = 0;
        CHECK(fbwin_spec(&r.c) == &pal);                                   // no video service: the descriptor's own
        Rig o(0);
        o.vid.set_machine_sys(VID_SYS_NTSC60);
        CHECK(fbwin_spec(&o.c) == &pal);
        o.d.fbwin = 0;
        CHECK(fbwin_spec(&o.c) == 0);
    }

    // the service follows the family at its next polls: PAL 0 / 234, NTSC 7 / 230, PAL again; never the spec it started with
    {
        Rig r(&ntsc);
        r.run(3000);
        CHECK_EQ(r.skip_y(), 0);
        CHECK_EQ(r.lines(), 234);
        CHECK_EQ(r.px.last(PX_SIZE), (468u << 16) | 720u);                // the layer is cut to the new size (90 words x 234 lines)
        r.vid.set_machine_sys(VID_SYS_NTSC60);
        r.run(3000);
        CHECK_EQ(r.skip_y(), 7);
        CHECK_EQ(r.lines(), 230);
        CHECK_EQ(r.px.last(PX_SIZE), (460u << 16) | 720u);
        r.vid.set_machine_sys(VID_SYS_PAL50);
        r.run(3000);
        CHECK_EQ(r.skip_y(), 0);
        CHECK_EQ(r.lines(), 234);
    }

    // one spec (fbwin60 null): the same System Mode change moves nothing, as before T316
    {
        Rig r(0);
        r.run(3000);
        CHECK(r.skip_y() == 0 && r.lines() == 234);
        size_t n = r.io.log.size();
        r.vid.set_machine_sys(VID_SYS_NTSC60);
        r.run(3000);
        CHECK(r.skip_y() == 0 && r.lines() == 234);
        CHECK_EQ(r.io.log.size(), n);                                      // not a register written: the looks agree with the window that is up
    }

    // the record: [fbwin60] next to [fbwin], and the 60 Hz shape of [video] (w60, h60, aspect_x60 : aspect_y60), made into a descriptor by the reader
    {
        CHECK(argc > 1);
        if (argc > 1) {
            Bytes b = slurp(argv[1]);
            CHECK(!b.empty());
            uint8_t *exact = new uint8_t[b.size()];
            memcpy(exact, b.data(), b.size());
            DescRecord *rec = new DescRecord;
            char why[200] = "";
            CHECK_EQ(descrec_parse(exact, (uint32_t)b.size(), rec, why, sizeof(why)), 0);
            if (why[0]) printf("%s\n", why);
            CoreDesc d;
            CHECK_EQ(descrec_core(rec, 0, &d, why, sizeof(why)), 0);
            CHECK(d.fbwin && d.fbwin60);
            if (d.fbwin && d.fbwin60) {
                CHECK(d.fbwin->y_origin == 27 && d.fbwin->src_h == 286 && d.fbwin->def_lines == 270);
                CHECK(d.fbwin60->y_origin == 22 && d.fbwin60->src_h == 241 && d.fbwin60->def_lines == 231 && d.fbwin60->x_origin == 182);
            }
            CHECK(d.video.w == 224 && d.video.h == 283 && d.video.aspect_x == 5 && d.video.aspect_y == 3);
            CHECK(d.video.w60 == 200 && d.video.h60 == 244 && d.video.aspect_x60 == 3 && d.video.aspect_y60 == 2);
            // a damaged shape is refused by the section's name: w60 wider than w, h60 taller than h, and 25 words that carry neither w60 nor the 60 Hz pixel
            // (h60 alone is word 14 of the 19, 21 and 22-word forms, below)
            const uint32_t at = video_section(b);
            CHECK(at != 0 && rd(b, at + 4) == 100 && rd(b, at + 8) == 224 && rd(b, at + 8 + 4 * 22) == 200);
            if (at) {
                struct { uint32_t word, value; } dmg[] = { { 22, 255 }, { 14, 300 }, { 22, 0 } };
                for (unsigned i = 0; i < sizeof(dmg) / sizeof(dmg[0]); i++) {
                    Bytes bad = b;
                    for (uint32_t k = 0; k < 4; k++) {
                        bad[at + 8 + 4 * dmg[i].word + k] = (uint8_t)(dmg[i].value >> (8 * k));
                    }
                    if (i == 2) {
                        memset(&bad[at + 8 + 4 * 23], 0, 8);                   // and no 60 Hz pixel: h60 alone in 25 words
                    }
                    DescRecord *r2 = new DescRecord;
                    CHECK(parse(bad, r2, why, sizeof(why)) != 0);
                    CHECK(strstr(why, "section video") != 0);
                }
            }
        }
    }

    // T316: h60 alone (the picture shorter in the 60 Hz family, its width and pixel the same) is a 60 Hz shape too: the real tool writes it in the 21 words,
    // the real reader takes it, and the layer shows 224 x 244 of the buffers in NTSC, 224 x 283 in PAL
    {
        CHECK(argc > 2);
        if (argc > 2) {
            Bytes b = slurp(argv[2]);
            CHECK(!b.empty());
            const uint32_t at = b.empty() ? 0 : video_section(b);
            CHECK(at != 0 && rd(b, at + 4) == 84 && rd(b, at + 8 + 4 * 14) == 244);
            DescRecord *rec = new DescRecord;
            char why[200] = "";
            CHECK_EQ(parse(b, rec, why, sizeof(why)), 0);
            if (why[0]) printf("%s\n", why);
            CoreDesc d;
            CHECK_EQ(descrec_core(rec, 0, &d, why, sizeof(why)), 0);
            CHECK(d.video.w == 224 && d.video.h == 283 && d.video.h60 == 244 && d.video.aspect_x == 5 && d.video.aspect_y == 3);
            CHECK(d.video.w60 == 0 && d.video.aspect_x60 == 0 && d.video.aspect_y60 == 0);
            PxRec px; FakeIo io;
            Video v(d.video, &px, &io);
            v.set_machine_sys(VID_SYS_NTSC60);
            CHECK(v.view_w() == 224u && v.view_h() == 244u);
            v.set_machine_sys(VID_SYS_PAL50);
            CHECK(v.view_w() == 224u && v.view_h() == 283u);
        }
    }
    DONE("fbwin_family");
}
