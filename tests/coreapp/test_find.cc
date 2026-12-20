// T192.4: the search overlay's logic (find.h) and the key table that owns the keys for it (menukeytab.cc). No negative control: not a flash or persistence operation.
//   S2   the chord is a row of KS_MAIN only (no letter opens it); the overlay's stage is the first and swallows every key
//   S5   the index: what is added is found, nothing is added by the matcher
//   S8   matching and order: case-insensitive, all tokens, label prefix > word prefix > substring > path only, the page the chord was pressed on first among equals
//   S9   the empty query lists the recents; the window pages like every list; + and - page, they are not query characters
//   S3   the overlay's keys: every key is taken (FA_NONE or an action), the query changes only by printable keys and DEL
#include "check.h"
#include "find.h"
#include "menuintent.h"
#include <string>

static std::string order(FindState &s)
{
    std::string o;
    for (int i = 0; i < s.nhit; i++) { o += std::string(i ? "|" : "") + s.e[s.hit[i]].label; }
    return o;
}

static void type(FindState *s, const char *t) { for (; *t; t++) { find_key(s, *t); } }

int main()
{
    // ---- the key table (S2) ----
    {
        int n;
        const KeyRow *rows = menu_keymap(&n);
        int chord = 0, find_rows = 0;
        for (int i = 0; i < n; i++) {
            if (rows[i].intent == MI_FIND_OPEN) { chord++; CHECK_EQ(rows[i].stage, KS_MAIN); CHECK_EQ(rows[i].lo, KEY_CBM_SPACE); CHECK_EQ(rows[i].hi, KEY_CBM_SPACE); }
            if (rows[i].stage == KS_FIND) { find_rows++; CHECK_EQ(rows[i].intent, MI_FIND_KEY); CHECK(rows[i].lo < 0); }
        }
        CHECK_EQ(chord, 1);                                   // the chord is the only entry
        CHECK_EQ(find_rows, 1);
        CHECK(KS_FIND == 0 && menu_stage_swallows(KS_FIND));   // first in the walk, takes everything
        int c = 0;
        const KeyRow *r = menu_keymap_next(KS_MAIN, 'f', &c, 0, 0);
        CHECK(r && r->intent == MI_CHAR);                        // a letter is the quick seek / a node's letter as before, not the search
        c = 0;
        CHECK(menu_keymap_next(KS_MAIN, KEY_SPACE, &c, 0, 0)->intent == MI_SPACE);    // SPACE alone is not the chord
        CHECK(menu_intent_by_name("find_open") > 0 && menu_intent_by_name("find_key") > 0);
    }
    // ---- the index and the matcher (S5, S8) ----
    FindRecent rec[FIND_RECENT];
    int nrec = 0;
    FindState s;
    CHECK(find_begin(&s, 64, 1024, rec, &nrec));
    const char *pg = find_keep(&s, "F5 Machine > Video");
    find_add(&s, "Video", "F5 Machine", "", 0, FK_PG, 2, 1, -1);
    find_add(&s, "Overscan (video)", pg, "Off", 0, FK_SET, 2, 1, 3);
    find_add(&s, "Restart core", "F8 System", "", 0, FK_ACT, 4, 0, 0);
    find_add(&s, "Video Mode", pg, "1080p", 0, FK_SET, 2, 1, 0);
    find_add(&s, "Sound", "F5 Machine > Audio", "", find_keep(&s, "needs a card"), FK_SET, 2, 2, 0);
    CHECK_EQ(s.n, 5);
    CHECK(!find_add(&s, "", "x", "", 0, FK_SET, 0, 0, 0));                         // no label, no entry
    s.here_a = 4; s.here_b = 0;
    s.open = true;
    find_run(&s);
    CHECK_EQ(s.nhit, 0);                                                           // empty query, no recents
    type(&s, "vid");
    CHECK_STR(order(s).c_str(), "Video|Video Mode|Overscan (video)");                       // prefix (page first by index), prefix, word prefix
    type(&s, "e");                                                                 // "vide": still the three, then a fourth letter narrows
    CHECK_EQ(s.nhit, 3);
    type(&s, "o m");                                                               // "video m": two tokens, AND
    CHECK_STR(order(s).c_str(), "Video Mode|Video|Overscan (video)");                      // the second token is a word start in one label, only in the path of the others
    while (s.qn) { find_key(&s, KEY_BACK); }
    type(&s, "MACHINE");                                                           // only in the path, any case
    CHECK_EQ(s.nhit, 4);
    for (int i = 0; i < s.nhit; i++) { CHECK(!strcmp(s.e[s.hit[i]].label, "Restart core") == false); }
    while (s.qn) { find_key(&s, KEY_BACK); }
    type(&s, "re");
    CHECK_STR(order(s).c_str(), "Restart core");                                            // here-page first is a tie rule only: rank 0 beats a substring hit
    CHECK(find_rank(s.e[1], "off", 3) < 0);                                        // a value is not searched
    CHECK(find_rank(s.e[1], "mach", 4) == 3);                                      // the path alone is rank 3
    // the page the chord was pressed on first among equals
    while (s.qn) { find_key(&s, KEY_BACK); }
    s.here_a = 2; s.here_b = 1;
    type(&s, "o");
    CHECK(s.e[s.hit[0]].a == 2 && s.e[s.hit[0]].b == 1);
    // ---- the keys (S3, S9) ----
    while (s.qn) { find_key(&s, KEY_BACK); }
    CHECK_EQ(find_key(&s, '+'), FA_NONE);                                          // + and - page, they are no query characters
    CHECK_EQ(s.qn, 0);
    CHECK_EQ(find_key(&s, KEY_F3), FA_NONE);
    CHECK_EQ(find_key(&s, KEY_F8), FA_NONE);
    CHECK_EQ(find_key(&s, KEY_BREAK), FA_CLOSE);
    CHECK_EQ(find_key(&s, KEY_ESCAPE), FA_CLOSE);
    CHECK_EQ(find_key(&s, 0x60), FA_CLOSE);                                        // the C64 left arrow
    CHECK_EQ(find_key(&s, KEY_CBM_SPACE), FA_CLOSE);                               // the chord again
    CHECK_EQ(find_key(&s, KEY_LEFT), FA_NONE);                                     // D7: CRSR LEFT does nothing
    CHECK_EQ(find_key(&s, KEY_RIGHT), FA_NONE);
    CHECK_EQ(find_key(&s, KEY_RETURN), FA_NONE);                                   // nothing selected
    type(&s, "snd");
    CHECK_EQ(s.nhit, 0);
    type(&s, "");
    while (s.qn) { find_key(&s, KEY_BACK); }
    type(&s, "sound");
    CHECK_EQ(s.nhit, 1);
    CHECK_EQ(find_key(&s, KEY_RETURN), FA_NONE);                                   // a row that cannot run now: its reason is in the row, RETURN does nothing
    while (s.qn) { find_key(&s, KEY_BACK); }
    type(&s, "vid");
    CHECK_EQ(find_key(&s, KEY_DOWN), FA_REDRAW);
    CHECK_EQ(s.sel, 1);
    CHECK_EQ(find_key(&s, KEY_RETURN), FA_GO);
    CHECK(!strcmp(find_selected(&s)->label, "Video Mode"));
    find_note_recent(&s, *find_selected(&s));
    find_note_recent(&s, s.e[0]);
    CHECK_EQ(nrec, 2);
    CHECK(rec[0].kind == FK_PG && rec[1].kind == FK_SET);                          // newest first
    find_note_recent(&s, s.e[3]);                                                  // the same entry again: moves up, no duplicate
    CHECK_EQ(nrec, 2);
    CHECK(rec[0].kind == FK_SET && !strcmp(rec[0].label, "Video Mode") && !strcmp(rec[0].path, "F5 Machine > Video"));
    while (s.qn) { find_key(&s, KEY_BACK); }
    CHECK_EQ(s.nhit, 2);                                                           // the empty query: the recents
    CHECK(!strcmp(s.e[s.hit[0]].label, "Video Mode"));
    find_end(&s);
    // ---- the window pages like every list (S9) ----
    {
        FindState w;
        FindRecent r2[FIND_RECENT];
        int n2 = 0;
        CHECK(find_begin(&w, 40, 512, r2, &n2));
        char names[30][12];
        for (int i = 0; i < 30; i++) { snprintf(names[i], sizeof(names[i]), "Row %02d", i); find_add(&w, names[i], "P", "", 0, FK_ACT, 0, 0, i); }
        w.open = true;
        type(&w, "row");
        CHECK_EQ(w.nhit, 30);
        CHECK_EQ(find_key(&w, '+'), FA_REDRAW);
        CHECK_EQ(w.first, FIND_ROWS);                                              // one page = the window's rows
        CHECK_EQ(find_key(&w, KEY_PAGEDOWN), FA_REDRAW);
        CHECK_EQ(w.first, 2 * FIND_ROWS);
        CHECK_EQ(find_key(&w, '-'), FA_REDRAW);
        CHECK_EQ(w.first, FIND_ROWS);
        CHECK_EQ(find_key(&w, KEY_END), FA_REDRAW);
        CHECK_EQ(w.sel, 29);
        struct V { const char *query; bool empty; int total, selected, first, nrow; const char *reason; struct { const char *tag, *label, *path, *value; bool dim; } row[FIND_ROWS]; } v;
        find_fill(&w, &v);
        CHECK_EQ(v.total, 30);
        CHECK_EQ(v.nrow, FIND_ROWS);
        CHECK(!strcmp(v.row[v.nrow - 1].label, "Row 29"));
        find_end(&w);
    }
    DONE("test_find");
}
