// T93 D11 / S6: the hand-over page and the .cfg path that follows the .cor.
#include <string.h>
#include <stddef.h>
#include "check.h"
#include "handover.h"

int main()
{
    CHECK(sizeof(Handover) <= 4096);
    CHECK_EQ(HANDOVER_ADDR & 0xFFF, 0);
    // the page lies outside what the spec names: the application's load range, the staging areas, the trampoline
    CHECK(HANDOVER_ADDR >= 0x03C00000u && HANDOVER_ADDR + 4096 <= 0x03F00000u);

    Handover h;
    handover_fill(&h, "/USB1/cores/dummy800.cor", "Dummy 800 XL", "0.0.1", 0x9bf12877u);
    CHECK(handover_valid(&h));
    const uint8_t *raw = (const uint8_t *)&h;
    CHECK(raw[0] == 'T' && raw[1] == 'R' && raw[2] == 'X' && raw[3] == 'H');     // the bytes DDR2 holds
    CHECK_STR(h.path, "/USB1/cores/dummy800.cor");
    CHECK_STR(h.core_name, "Dummy 800 XL");
    CHECK_STR(h.core_version, "0.0.1");
    CHECK_STR(h.host_build, "9bf12877");

    // noise is not a block: every single flipped byte is seen (the version-1 bytes; the id behind them has its own check below)
    int missed = 0;
    for (unsigned i = 0; i < offsetof(Handover, id_sum); i++) {
        Handover g = h;
        ((uint8_t *)&g)[i] ^= 0x04;
        if (handover_valid(&g)) {
            missed++;
        }
    }
    CHECK_EQ(missed, 0);
    Handover z;
    memset(&z, 0, sizeof(z));
    CHECK(!handover_valid(&z));
    memset(&z, 0xFF, sizeof(z));
    CHECK(!handover_valid(&z));

    // T115 7 H3, I6: the core's id. No id: "". With an id: read back; version 1 and the same sum, so a reader of before accepts the block
    CHECK_STR(handover_core_id(&h), "");
    Handover g;
    handover_fill(&g, "/SD/demo_core.cor", "Amiga 1200 (AGA)", "0.3.0", 0, 0, "demo_core");
    CHECK(handover_valid(&g));
    CHECK_EQ(g.version, 1u);
    CHECK_STR(handover_core_id(&g), "demo_core");
    {   // the old layout: the same block without the id fields has the same sum (what the version-1 reader computes over its 360 bytes)
        Handover f;
        handover_fill(&f, "/SD/demo_core.cor", "Amiga 1200 (AGA)", "0.3.0", 0, 0);
        CHECK_EQ(f.sum, g.sum);
        CHECK(offsetof(Handover, id_sum) == 360);
    }
    // an id that was damaged or belongs to another block is never read as a different id
    int wrong = 0;
    for (unsigned i = offsetof(Handover, id_sum); i < sizeof(g); i++) {
        for (int bit = 0; bit < 8; bit++) {
            Handover x = g;
            ((uint8_t *)&x)[i] ^= (uint8_t)(1 << bit);
            wrong += strcmp(handover_core_id(&x), "") && strcmp(handover_core_id(&x), "demo_core");
            wrong += !strcmp(handover_core_id(&x), "demo_core") && i < offsetof(Handover, core_id) + 9;   // a flip inside the id text must not survive
        }
    }
    CHECK_EQ(wrong, 0);
    {   // bytes left behind by an earlier start (a block with another id, then an old host that fills only the old size)
        Handover old;
        handover_fill(&old, "/SD/dummyam.cor", "Dummy", "0.2.0", 0, 0, "dummyam");
        Handover mixed = g;
        memcpy(&mixed, &old, offsetof(Handover, id_sum));          // the old host wrote its version-1 bytes over this block
        CHECK(handover_valid(&mixed));
        CHECK_STR(handover_core_id(&mixed), "");                   // the id behind belongs to g's sum, not to this one
    }
    memset(&z, 0xFF, sizeof(z));
    CHECK_STR(handover_core_id(&z), "");
    memset(&z, 0, sizeof(z));
    CHECK_STR(handover_core_id(&z), "");

    // a long path is cut and stays terminated; the block is still valid
    char longp[600];
    memset(longp, 'x', sizeof(longp) - 1);
    longp[sizeof(longp) - 1] = 0;
    handover_fill(&h, longp, longp, longp, 0);
    CHECK(handover_valid(&h));
    CHECK_EQ(strlen(h.path), HANDOVER_PATH_MAX - 1);
    CHECK_STR(h.host_build, "");

    // S6: the .cfg lies beside the .cor, whichever medium it is on, never in a fixed place
    char out[300];
    CHECK(handover_cfg_path("/USB1/cores/demo.cor", out, sizeof(out)));
    CHECK_STR(out, "/USB1/cores/demo.cfg");
    CHECK(handover_cfg_path("/SD/cores/demo.cor", out, sizeof(out)));
    CHECK_STR(out, "/SD/cores/demo.cfg");
    CHECK(handover_cfg_path("/Flash/Cores/A.COR", out, sizeof(out)));
    CHECK_STR(out, "/Flash/Cores/A.cfg");
    // T112: a core in its own folder keeps its .cfg in that folder
    CHECK(handover_cfg_path("/USB1/cores/demo/demo.cor", out, sizeof(out)));
    CHECK_STR(out, "/USB1/cores/demo/demo.cfg");
    CHECK(!handover_cfg_path("/USB1/cores/demo.bin", out, sizeof(out)));
    CHECK(!handover_cfg_path("/USB1/cores/.cor", out, sizeof(out)) || strcmp(out, "/USB1/cores/.cfg") == 0);
    CHECK(!handover_cfg_path("", out, sizeof(out)));
    CHECK(!handover_cfg_path("/a/b.cor", out, 8));       // does not fit: refused, not cut

    // T198 S7, D7: "start with this config" is a tail field behind the time; the version-1 bytes and the older checks do not move
    {
        Handover c;
        handover_fill(&c, "/SD/demo_core.cor", "Amiga 1200 (AGA)", "0.3.0", 0, 0, "demo_core");
        CHECK_STR(handover_config(&c), "");                              // a block without one starts plain
        uint32_t sum0 = c.sum;
        CHECK(handover_set_config(&c, "Workbench 3.1 HD"));
        CHECK_STR(handover_config(&c), "Workbench 3.1 HD");
        CHECK_EQ(c.sum, sum0);                                           // outside handover_sum(): an old reader still accepts the block
        CHECK(handover_valid(&c));
        CHECK_STR(handover_core_id(&c), "demo_core");
        CHECK(offsetof(Handover, config_sum) > offsetof(Handover, time_time));
        CHECK(sizeof(c.config) > HANDOVER_CONFIG_MAX);
        // an old reader: it computes the sum over the same 360 bytes, whatever follows
        Handover o = c;
        memset((uint8_t *)&o + offsetof(Handover, config_sum), 0, sizeof(Handover) - offsetof(Handover, config_sum));
        CHECK(handover_valid(&o));
        CHECK_STR(handover_config(&o), "");                              // a block of an older host: no config, plain start
        // names: empty, too long, and the longest that fits
        CHECK(!handover_set_config(&c, ""));
        CHECK_STR(handover_config(&c), "");
        CHECK(!handover_set_config(&c, "0123456789012345678901234567890123"));
        CHECK_STR(handover_config(&c), "");
        CHECK(handover_set_config(&c, "01234567890123456789012345678901"));
        CHECK_EQ(strlen(handover_config(&c)), 32);
        // a damaged or stale tail is never read as a name: every flipped bit is a plain start or the very name
        CHECK(handover_set_config(&c, "Demo collection"));
        int wrongc = 0;
        for (unsigned i = offsetof(Handover, config_sum); i < offsetof(Handover, safe_sum); i++) {   // the config's own field: its check word and its 48 bytes
            for (int bit = 0; bit < 8; bit++) {
                Handover x = c;
                ((uint8_t *)&x)[i] ^= (uint8_t)(1 << bit);
                wrongc += strcmp(handover_config(&x), "") != 0;
            }
        }
        CHECK_EQ(wrongc, 0);
        // the same for the host version (T221) and the safe flag (T224): a flipped bit in their own field is never read as the value
        {
            Handover v = c;
            CHECK(handover_set_host_version(&v, "0.2.0-dev+1a2b3c4d"));
            handover_set_safe(&v, true);
            CHECK(handover_safe(&v));
            int wrongv = 0, wrongs = 0;
            for (unsigned i = offsetof(Handover, safe_sum); i < offsetof(Handover, joymenu_sum); i++) {   // T287: the joystick flag has its own block below
                for (int bit = 0; bit < 8; bit++) {
                    Handover x = v;
                    ((uint8_t *)&x)[i] ^= (uint8_t)(1 << bit);
                    if (i < offsetof(Handover, hostver_sum)) {
                        wrongs += handover_safe(&x) ? 1 : 0;
                    } else {
                        wrongv += strcmp(handover_host_version(&x), "") != 0;
                    }
                }
            }
            CHECK_EQ(wrongs, 0);
            CHECK_EQ(wrongv, 0);
        }
        // a config left in the page by another start (the other block has another path, hence another sum) is not this block's
        Handover n2;
        handover_fill(&n2, "/SD/other.cor", "Other", "1.0", 0, 0, "other");
        memcpy(n2.config, c.config, sizeof(c.config));
        n2.config_sum = c.config_sum;
        CHECK_STR(handover_config(&n2), "");
        // the time field does not disturb it
        handover_set_time(&c, 2026, 11, 10, 12, 0, 0);
        CHECK_STR(handover_config(&c), "Demo collection");
        int y, mo, d, hh, mm, ss;
        CHECK(handover_time(&c, &y, &mo, &d, &hh, &mm, &ss));
    }
    // T224 D2: the safe-graphics flag is a tail field of its own: set, read back, never from noise or from another block, independent of the config
    {
        Handover s;
        handover_fill(&s, "/SD/cores/demo_core.cor", "Amiga 1200", "0.1.0", 0x12345678u, 0, "demo_core");
        CHECK(!handover_safe(&s));                                    // a page nobody asked
        handover_set_config(&s, "Demo collection");
        handover_set_safe(&s, true);
        CHECK(handover_safe(&s) && handover_valid(&s));
        CHECK_STR(handover_config(&s), "Demo collection");
        handover_set_safe(&s, false);
        CHECK(!handover_safe(&s));
        handover_set_safe(&s, true);
        Handover o;
        handover_fill(&o, "/SD/other.cor", "Other", "1.0", 0, 0, "other");
        o.safe_sum = s.safe_sum;                                      // left behind by another start: its sum is another one
        CHECK(!handover_safe(&o));
        Handover z;
        memset(&z, 0xA5, sizeof(z));
        CHECK(!handover_safe(&z));                                    // noise
    }
    // T287 D3 (S3): the joystick-menu flag is a tail field of its own after the host version: Off for a page nobody set, for noise and for another block's check word;
    // On round-trips and does not disturb the neighbours; a flipped bit of its own word is never read as On
    {
        Handover j;
        handover_fill(&j, "/SD/cores/demo_core.cor", "Amiga 1200", "0.1.0", 0x12345678u, 0, "demo_core");
        CHECK(!handover_joymenu(&j));                                 // a page nobody set: Off
        handover_set_host_version(&j, "0.3.4");
        handover_set_safe(&j, true);
        handover_set_joymenu(&j, true);
        CHECK(handover_joymenu(&j) && handover_valid(&j) && handover_safe(&j) && !strcmp(handover_host_version(&j), "0.3.4"));
        CHECK(offsetof(Handover, joymenu_sum) >= offsetof(Handover, host_version) + sizeof(j.host_version));
        handover_set_joymenu(&j, false);
        CHECK(!handover_joymenu(&j) && j.joymenu_sum == 0);
        handover_set_joymenu(&j, true);
        Handover o;
        handover_fill(&o, "/SD/other.cor", "Other", "1.0", 0, 0, "other");
        o.joymenu_sum = j.joymenu_sum;                                // left behind by another start: its sums are other ones
        CHECK(!handover_joymenu(&o));
        Handover z;
        memset(&z, 0xA5, sizeof(z));
        CHECK(!handover_joymenu(&z));                                 // noise
        int wrongj = 0;
        for (int bit = 0; bit < 32; bit++) {
            Handover x = j;
            x.joymenu_sum ^= 1u << bit;
            wrongj += handover_joymenu(&x) ? 1 : 0;
        }
        CHECK_EQ(wrongj, 0);
        // the policy of the core application (T287 D4, P6): the scan is keyboard-only unless the setting is On and no test with menu_input = "keyboard" is running
        CHECK(joymenu_keyboard_only(false, true) && joymenu_keyboard_only(false, false) && joymenu_keyboard_only(true, false) && !joymenu_keyboard_only(true, true));
    }
    // T223 D4: the start file of a large core: path on the .cor's medium, text round trip, refusals
    {
        char p[96], t[STARTFILE_MAX], cor[HANDOVER_PATH_MAX], cfg[HANDOVER_CONFIG_MAX + 2];
        bool safe;
        CHECK(startfile_path("/SD/cores/demo.cor", p, sizeof(p)));
        CHECK_STR(p, "/SD/trx64-start.txt");
        CHECK(startfile_path("/USB0/cores/c20.cor", p, sizeof(p)) && !strcmp(p, "/USB0/trx64-start.txt"));
        CHECK(startfile_path("/SD/Part2/TRX64/My Cores/cores/x.cor", p, sizeof(p)) && !strcmp(p, "/SD/Part2/trx64-start.txt"));          // T358 D15: the root of the volume
        CHECK(startfile_path("/USB1/Part0/cores/x.cor", p, sizeof(p)) && !strcmp(p, "/USB1/Part0/trx64-start.txt") && !startfile_path("/SD/Part2", p, sizeof(p)));
        CHECK(!startfile_path("c.cor", p, sizeof(p)) && !startfile_path("/c.cor", p, sizeof(p)));
        int n = startfile_format(t, sizeof(t), "/SD/cores/demo.cor", "Demo collection", true);
        CHECK(n > 0 && startfile_parse(t, n, cor, sizeof(cor), cfg, sizeof(cfg), &safe));
        CHECK_STR(cor, "/SD/cores/demo.cor");
        CHECK_STR(cfg, "Demo collection");
        CHECK(safe);
        n = startfile_format(t, sizeof(t), "/SD/cores/demo.cor", "", false);
        CHECK(n > 0 && startfile_parse(t, n, cor, sizeof(cor), cfg, sizeof(cfg), &safe) && !cfg[0] && !safe);
        CHECK(!startfile_parse("TRXSTART2\ncor=/SD/x.cor\n", 25, cor, sizeof(cor), cfg, sizeof(cfg), &safe));      // another version
        CHECK(!startfile_parse("TRXSTART1\nconfig=a\n", 19, cor, sizeof(cor), cfg, sizeof(cfg), &safe));           // no cor=
        CHECK(!startfile_parse("noise", 5, cor, sizeof(cor), cfg, sizeof(cfg), &safe));
        CHECK(startfile_format(t, sizeof(t), "/SD/x.cor", "0123456789012345678901234567890123", false) == 0);         // 34 characters: over HANDOVER_CONFIG_MAX
        // T287 D3: the file carries the F8 setting as a line of its own; a file without it (an older host) reads as Off, and a reader without the argument skips the line
        bool jm = true;
        n = startfile_format(t, sizeof(t), "/SD/cores/demo.cor", "", false, true);
        CHECK(n > 0 && startfile_parse(t, n, cor, sizeof(cor), cfg, sizeof(cfg), &safe, &jm) && jm && !safe);
        n = startfile_format(t, sizeof(t), "/SD/cores/demo.cor", "", true, false);
        CHECK(n > 0 && startfile_parse(t, n, cor, sizeof(cor), cfg, sizeof(cfg), &safe, &jm) && !jm && safe);
        jm = true;
        CHECK(startfile_parse("TRXSTART1\ncor=/SD/x.cor\nconfig=\nsafe=0\n", 39, cor, sizeof(cor), cfg, sizeof(cfg), &safe, &jm) && !jm);   // the file of an older host
        n = startfile_format(t, sizeof(t), "/SD/cores/demo.cor", "", false, true);
        CHECK(startfile_parse(t, n, cor, sizeof(cor), cfg, sizeof(cfg), &safe));                                       // no joymenu pointer: the line is skipped
    }
    {   // T366 D4: a core asks to be started again with a config
        static uint32_t page[1024];
        char cor[HANDOVER_PATH_MAX], name[48], cfg[48], t[STARTFILE_MAX];
        bool safe, jm, rs = false;
        handover_restart_request(page, "/SD/cores/amiga1200.cor", "Amiga 1200", "amiga1200", "AmigaVision");
        CHECK(!handover_menu_take(page));                                                                            // the menu's reader does not take it for its own
        handover_restart_request(page, "/SD/cores/amiga1200.cor", "Amiga 1200", "amiga1200", "AmigaVision");
        CHECK(handover_restart_take(page, cor, sizeof(cor), name, sizeof(name), cfg, sizeof(cfg)));
        CHECK_STR(cor, "/SD/cores/amiga1200.cor");
        CHECK_STR(name, "Amiga 1200");
        CHECK_STR(cfg, "AmigaVision");
        CHECK(!handover_restart_take(page, cor, sizeof(cor), name, sizeof(name), cfg, sizeof(cfg)));                    // once
        handover_menu_request(page);
        CHECK(!handover_restart_take(page, cor, sizeof(cor), name, sizeof(name), cfg, sizeof(cfg)) && handover_menu_take(page));     // the menu's request stays the menu's
        handover_restart_request(page, "/SD/cores/x.cor", "X", "x", "");
        ((Handover *)page)->path[3] ^= 1;
        CHECK(!handover_restart_take(page, cor, sizeof(cor), name, sizeof(name), cfg, sizeof(cfg)));                    // a damaged page starts nothing
        // #519: the token beside the request, once, whole
        char tk[HANDOVER_TOKEN_LEN + 1];
        CHECK(!handover_token_take(page, tk) && !tk[0]);
        CHECK(handover_token_text_ok("0123456789abcdef0123456789abcdef\n", 33) && handover_token_text_ok("0123456789abcdef0123456789abcdef", 32));      // what a token file holds
        CHECK(!handover_token_text_ok("", 0) && !handover_token_text_ok("0123456789abcdef0123456789ABCDEF\n", 33) && !handover_token_text_ok("0123456789abcdef0123456789abcdef0", 33));
        handover_token_put(page, "0123456789abcdef0123456789abcdef");
        handover_restart_request(page, "/SD/cores/x.cor", "X", "x", "");
        CHECK(handover_restart_take(page, cor, sizeof(cor), name, sizeof(name), cfg, sizeof(cfg)));
        CHECK(handover_token_take(page, tk) && !strcmp(tk, "0123456789abcdef0123456789abcdef"));
        CHECK(!handover_token_take(page, tk));
        handover_token_put(page, "0123456789abcdef0123456789abcdef");
        ((char *)page)[HANDOVER_TOKEN_OFFSET + 20] ^= 1;
        CHECK(!handover_token_take(page, tk));
        {   // T366 D5: the line of the start file
            char st[STARTFILE_MAX], co[HANDOVER_PATH_MAX], cf[HANDOVER_CONFIG_MAX + 2];
            bool sa, jo, re;
            int ag = 7;
            int l = startfile_format(st, sizeof(st), "/SD/cores/demo.cor", "", false, false, true);
            CHECK(startfile_parse(st, l, co, sizeof(co), cf, sizeof(cf), &sa, &jo, &re, &ag) && ag == -1 && re);
            l = startfile_format(st, sizeof(st), "/SD/cores/demo.cor", "", false, false, true, 1);
            CHECK(startfile_parse(st, l, co, sizeof(co), cf, sizeof(cf), &sa, &jo, &re, &ag) && ag == 1 && re);
            l = startfile_format(st, sizeof(st), "/SD/cores/demo.cor", "", false, false, true, 0);
            CHECK(startfile_parse(st, l, co, sizeof(co), cf, sizeof(cf), &sa, &jo, &re, &ag) && ag == 0 && re);
            char lp[HANDOVER_PATH_MAX];
            memset(lp, 'a', sizeof(lp)); lp[0] = '/'; lp[sizeof(lp) - 1] = 0;
            CHECK(startfile_format(st, sizeof(st), lp, "01234567890123456789012345678901", true, true, true, 1) > 0);       // the longest one fits
        }
        int n = startfile_format(t, sizeof(t), "/SD/cores/demo.cor", "a", false, true, true);
        CHECK(n > 0 && startfile_parse(t, n, cor, sizeof(cor), cfg, sizeof(cfg), &safe, &jm, &rs) && jm && rs);
        n = startfile_format(t, sizeof(t), "/SD/cores/demo.cor", "a", false, true);
        CHECK(n > 0 && startfile_parse(t, n, cor, sizeof(cor), cfg, sizeof(cfg), &safe, &jm, &rs) && !rs);              // an older host says nothing
    }
    DONE("test_handover");
}
