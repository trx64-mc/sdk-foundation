// T299: the player's pure parts (coreapp/src/tour.cc) - the reader with an app's types and names (S4, S5, S13), the occasions (S1), the anchor grammar (S28),
// a key in a coach step (S16, S17), where the mark and the panel go (S10, S11) over the rectangles of the host's three output modes. Happy path (coordinator
// brief 2026-12-12). Run by both unit runners (tests/hostapp/run.sh, tests/coreapp/run.sh): the host and the core app link the same module (S4).
#include "tour.h"
#include "tour_log.h"                       // tour_place_iters: the labels one call visited (T299 §5, the cost bound below)
#include "tour_layouts.inc"                 // T299 S10, S11: the real screens of the coach steps (the menu simulator's --tour-layouts)
#include <stdio.h>
#include <string.h>
#include <string>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

// a core app's names: its node ids as `item:` anchors, its intents (two fake ones), no goto
static bool core_intent(const char *n, char *why, int wl)
{
    if (!strcmp(n, "menu.up") || !strcmp(n, "menu.down") || !strcmp(n, "menu.open")) return true;
    snprintf(why, wl, "is not an intent of the core");
    return false;
}
static bool core_go(const char *, char *why, int wl) { snprintf(why, wl, "is not a view of the core"); return false; }
static bool core_anchor(const char *kind, const char *name, char *why, int wl)
{
    if ((!strcmp(kind, "item") || !strcmp(kind, "tab")) && name[0]) return true;      // the names are the core's data (D24)
    snprintf(why, wl, "is not an anchor of the core");
    return false;
}
static const TourApp CORE = { TOUR_TYPES_CORE, "info, mark, do", core_intent, core_go, core_anchor };
static const TourApp HOSTLIKE = { TOUR_TYPES_HOST, "info, picture, folders, roms, tour, mark, do", 0, 0, 0 };

int main()
{
    static TourFlow f;
    char why[160];
    {   // S5: one set of types; the core app plays info, mark and do
        CHECK(!strcmp(tour_type_name(TT_INFO), "info") && !strcmp(tour_type_name(TT_DO), "do") && tour_is_coach(TT_MARK) && !tour_is_coach(TT_ROMS));
        const char *t = "[[step]]\ntype = \"roms\"\ntitle = \"R\"\n";
        CHECK(tour_parse(t, (int)strlen(t), HOSTLIKE, &f, why, sizeof(why)) && f.n == 1 && f.step[0].type == TT_ROMS);
        CHECK(!tour_parse(t, (int)strlen(t), CORE, &f, why, sizeof(why)) && !strcmp(why, "line 2: type \"roms\" is not a step here (info, mark, do)"));
        printf("S5: the core app refuses: %s\n", why);
    }
    {   // S4, D12, D13: a core's tour file: its title, steps of the same keys, item: anchors of its node ids
        const char *t = "# a core's tour\ntitle = \"Demo menu\"\n[[step]]\ntype = \"mark\"\nanchor = \"item:video.system\"\ntext = [\"System Mode is here.\"]\n"
                        "[[step]]\ntype = \"do\"\nanchor = \"tab:drives\"\nwait = [\"menu.open\"]\nallow = [\"menu.up\", \"menu.down\"]\ntext = [\"Open it.\"]\n";
        CHECK(tour_parse(t, (int)strlen(t), CORE, &f, why, sizeof(why)) && f.n == 2 && !strcmp(f.title, "Demo menu") && f.nwarn == 0);
        CHECK(f.n == 2 && !strcmp(f.step[0].title, "Demo menu") && !strcmp(f.step[0].anchor, "item:video.system") && f.step[0].line == 3);
        CHECK(f.n == 2 && f.step[1].type == TT_DO && f.step[1].nwait == 1 && f.step[1].nallow == 2 && !strcmp(f.step[1].anchor, "tab:drives"));
        CHECK(f.occ == TO_DEFAULT);
        printf("S4: a core's tour \"%s\": %d steps, anchors %s and %s\n", f.title, f.n, f.step[0].anchor, f.step[1].anchor);
    }
    {   // S1: occasions
        const char *t = "occasion = [\"update\", \"hand\"]\n[[step]]\ntype = \"info\"\ntitle = \"U\"\n";
        CHECK(tour_parse(t, (int)strlen(t), HOSTLIKE, &f, why, sizeof(why)) && f.occ == (TO_UPDATE | TO_HAND));
        t = "occasion = \"new\"\n[[step]]\ntype = \"info\"\ntitle = \"N\"\n";
        CHECK(tour_parse(t, (int)strlen(t), HOSTLIKE, &f, why, sizeof(why)) && f.occ == TO_NEW);
        t = "occasion = \"boot\"\n[[step]]\ntype = \"info\"\ntitle = \"N\"\n";
        CHECK(!tour_parse(t, (int)strlen(t), HOSTLIKE, &f, why, sizeof(why)) && strstr(why, "line 1: an occasion"));
    }
    {   // S13: unknown names degrade, the step count stays; a do step without a wait runs as a mark step
        const char *t = "title = \"T\"\n[[step]]\ntype = \"do\"\nanchor = \"row:sel\"\nwait = [\"menu.nosuch\"]\n[[step]]\ntype = \"mark\"\ngoto = \"browse:/SD\"\n";
        CHECK(tour_parse(t, (int)strlen(t), CORE, &f, why, sizeof(why)) && f.n == 2 && f.step[0].type == TT_MARK && !f.step[0].anchor[0] && !f.step[1].go[0]);
        CHECK(f.nwarn == 3);
        for (int i = 0; i < f.nwarn; i++) printf("S13 line %d: %s\n", f.warn[i].line, f.warn[i].why);
        t = "[[step]]\ntype = \"do\"\ntitle = \"T\"\nwait = [\"menu.open\", \"menu.a_name_that_is_longer_than_any_intent_name_may_be\"]\n";   // a name too long to keep: told
        CHECK(tour_parse(t, (int)strlen(t), CORE, &f, why, sizeof(why)) && f.n == 1 && f.step[0].nwait == 1 && f.nwarn == 1 && strstr(f.warn[0].why, "longer than"));
        printf("S13 line %d: %s\n", f.nwarn ? f.warn[0].line : 0, f.nwarn ? f.warn[0].why : "");
    }
    {   // S28: the grammar, no names
        char k[16];
        const char *n;
        CHECK(tour_anchor_split("key:entry.default", k, sizeof(k), &n) && !strcmp(k, "key") && !strcmp(n, "entry.default"));
        CHECK(tour_anchor_split("title", k, sizeof(k), &n) && !n[0]);
        CHECK(!tour_anchor_split("area:list", k, sizeof(k), &n) && !tour_anchor_split("row:", k, sizeof(k), &n));
    }
    {   // S16, S17 (D6): RETURN next, LEFT back, ESC ends on every step; the waited intent goes on, an allowed one passes, any other key shows the hint
        const char *t = "[[step]]\ntype = \"do\"\ntitle = \"D\"\nwait = [\"menu.open\"]\nallow = [\"menu.up\"]\n";
        CHECK(tour_parse(t, (int)strlen(t), CORE, &f, why, sizeof(why)));
        const TourStep &s = f.step[0];
        CHECK(tour_coach_key(s, TC_NEXT, "menu.open") == TC_NEXT && tour_coach_key(s, TC_BACK, "") == TC_BACK && tour_coach_key(s, TC_END, "") == TC_END);
        CHECK(tour_coach_key(s, TC_NONE, "menu.open") == TC_WAIT && tour_coach_key(s, TC_NONE, "menu.up") == TC_PASS);
        CHECK(tour_coach_key(s, TC_NONE, "menu.down") == TC_HINT && tour_coach_key(s, TC_NONE, "") == TC_HINT);
        CHECK(tour_waited(s, "menu.open", true) && !tour_waited(s, "menu.open", false) && !tour_waited(s, "menu.up", true));   // S18: a refused intent does not end it
        printf("S16: RETURN %d, LEFT %d, ESC %d, waited %d, passed %d, other %d\n", tour_coach_key(s, TC_NEXT, ""), tour_coach_key(s, TC_BACK, ""),
               tour_coach_key(s, TC_END, ""), tour_coach_key(s, TC_NONE, "menu.open"), tour_coach_key(s, TC_NONE, "menu.up"), tour_coach_key(s, TC_NONE, "x"));
    }
    {   // S10, S11: over the rectangles of the host's three modes (the canvas 960x540; 480p is the compact layout: rail 120, header 34, key bar 40)
        struct Mode { const char *name; int nav, top, foot; };
        const Mode modes[3] = { { "1080p", 170, 40, 30 }, { "720p", 170, 40, 30 }, { "480p", 120, 34, 40 } };
        for (const Mode &md : modes) {
            const TRect content = { md.nav, md.top, 960 - md.nav, 540 - md.top - md.foot };
            const TRect markarea = { 0, md.top, 960, 540 - md.top };
            const TRect bar = { 0, 540 - md.foot, 960, md.foot }, status = { md.nav, 540 - md.foot - 26, 960 - md.nav, 18 }, chips = { 660, 0, 300, md.top };
            const TRect avoid[3] = { bar, status, chips };
            const TRect elems[7] = {
                { 6, md.top + 60, md.nav - 12, 30 },                       // nav: a rail item
                { 300, 540 - md.foot + 6, 60, 18 },                        // key: a segment of the key bar
                { md.nav + 20, md.top + 60, 960 - md.nav - 40, 30 },       // row: the first row
                { 800, md.top + 64, 60, 20 },                              // part: the auto badge
                { md.nav + 20, md.top + 200, 960 - md.nav - 40, 30 },      // item: an F8 row in the middle
                { md.nav + 20, 540 - md.foot - 26, 300, 18 },              // status
                { md.nav + 20, md.top + 8, 200, 28 },                      // title
            };
            TRect labels[20];
            int nl = 0;
            for (int i = 0; i < 10; i++) labels[nl++] = { md.nav + 20, md.top + 100 + i * 30, 400, 18 };
            int bad = 0;
            const TourSize sz[1] = { { 380, 110 } };
            for (int e = 0; e < 7; e++) {
                TourPlace p;
                tour_place(elems[e], true, markarea, content, avoid, 3, labels, 0, nl, sz, 1, &p);
                const TRect &m = p.mark;
                // S10: the mark's inner rectangle (3 px frame) is the element: it covers nothing of the element
                const bool inner = m.x + 3 <= elems[e].x || m.x == markarea.x;
                const bool covers = !(m.x <= elems[e].x && m.y <= elems[e].y && m.x + m.w >= elems[e].x + elems[e].w && m.y + m.h >= elems[e].y + elems[e].h);
                bool ok = inner && !covers && !trect_meets(p.panel, m);
                for (int a = 0; a < 3; a++) ok = ok && !trect_meets(p.panel, avoid[a]);   // S11
                ok = ok && p.panel.x >= content.x && p.panel.y >= content.y && p.panel.x + p.panel.w <= content.x + content.w && p.panel.y + p.panel.h <= content.y + content.h;
                if (!ok) {
                    bad++;
                    printf("FAIL %s anchor %d: mark %d,%d %dx%d panel %d,%d %dx%d side %d\n", md.name, e, m.x, m.y, m.w, m.h, p.panel.x, p.panel.y, p.panel.w, p.panel.h, p.side);
                }
            }
            CHECK(bad == 0);
            // S14: not found: centred, no mark, no connector; where the middle hides row text, the least cost instead (UX re-review)
            TourPlace p;
            tour_place(elems[0], false, markarea, content, avoid, 3, labels, 0, 0, sz, 1, &p);
            CHECK(p.side == -1 && p.mark.w == 0 && p.conn.w == 0 && p.panel.x == content.x + (content.w - 380) / 2);
            TourPlace q;
            tour_place(elems[0], false, markarea, content, avoid, 3, labels, 0, nl, sz, 1, &q);
            int row = 0;                                            // the row text the middle would hide (labels grown by TOUR_LABEL_PAD, as tour_place counts)
            for (int i = 0; i < nl; i++) {
                const TRect g = { labels[i].x - TOUR_LABEL_PAD, labels[i].y - TOUR_LABEL_PAD, labels[i].w + 2 * TOUR_LABEL_PAD, labels[i].h + 2 * TOUR_LABEL_PAD };
                const int x0 = p.panel.x > g.x ? p.panel.x : g.x, x1 = p.panel.x + p.panel.w < g.x + g.w ? p.panel.x + p.panel.w : g.x + g.w;
                const int y0 = p.panel.y > g.y ? p.panel.y : g.y, y1 = p.panel.y + p.panel.h < g.y + g.h ? p.panel.y + p.panel.h : g.y + g.h;
                row += x1 > x0 && y1 > y0 ? (x1 - x0) * (y1 - y0) : 0;
            }
            CHECK(row > 0 && q.side == TOUR_SIDE_FREE && q.mark.w == 0 && q.conn.w == 0 && q.cover < row);
            printf("S10/S11 %s: 7 anchors placed, the panel meets neither the mark, the status line, the key bar nor the chips\n", md.name);
        }
    }
    {   // S10, S11, R2 over the real screens: the host's tours (480p, 720p, 1080p) and the core app's demo tour, as the menu simulator recorded what tour_place got.
        // The panel stays TOUR_INSET inside the content, meets neither the mark nor the status line, the key bar, the chips; beside the mark only where it covers no
        // label; a connector crosses no label and joins only a mark and a panel that do not touch; the side, the cover, the page lines and the size are the
        // recorded ones (the menu simulator's tour_place placed the same). The cost: the labels one call visits stay under TOUR_VISITS_MAX (T299 §5).
        enum { TOUR_VISITS_MAX = 40000 };
        const int nlay = (int)(sizeof(TOUR_LAYOUTS) / sizeof(TOUR_LAYOUTS[0]));
        int bad = 0, clear = 0, worst = 0, pageonly = 0, other = 0;
        const char *worst_name = "", *vmax_name = "";
        unsigned long vmax = 0, vsum = 0;
        for (int li = 0; li < nlay; li++) {
            const int *d = TOUR_LAYOUTS[li].d;
            const bool found = d[0] != 0;
            const TRect elem = { d[1], d[2], d[3], d[4] }, markarea = { d[5], d[6], d[7], d[8] }, content = { d[9], d[10], d[11], d[12] };
            const int ns = d[13] < TOUR_SIZES ? d[13] : TOUR_SIZES;
            TourSize sz[TOUR_SIZES];
            for (int i = 0; i < ns; i++) sz[i] = { d[14 + 2 * i], d[15 + 2 * i] };
            const int *r = d + 14 + 2 * d[13];
            const int rec_side = r[0], rec_cover = r[1], rec_page = r[2], rec_size = r[3], na = r[4];
            TRect avoid[8], labels[200];
            unsigned char pg[200];
            for (int i = 0; i < na && i < 8; i++) avoid[i] = { r[5 + 4 * i], r[6 + 4 * i], r[7 + 4 * i], r[8 + 4 * i] };
            const int *l = r + 5 + 4 * na, nl = l[0] < 200 ? l[0] : 200;
            for (int i = 0; i < nl; i++) {
                labels[i] = { l[1 + 5 * i], l[2 + 5 * i], l[3 + 5 * i], l[4 + 5 * i] };
                pg[i] = (unsigned char)l[5 + 5 * i];
            }
            TourPlace p;
            tour_place(elem, found, markarea, content, avoid, na < 8 ? na : 8, labels, pg, nl, sz, ns, &p);
            if (tour_place_iters > vmax) {
                vmax = tour_place_iters;
                vmax_name = TOUR_LAYOUTS[li].name;
            }
            vsum += tour_place_iters;
            const TRect &q = p.panel;
            bool ok = q.x >= content.x + TOUR_INSET && q.y >= content.y + TOUR_INSET && q.x + q.w <= content.x + content.w - TOUR_INSET &&
                      q.y + q.h <= content.y + content.h - TOUR_INSET;
            ok = ok && !trect_meets(q, p.mark);                     // the mark, the key bar, the status line, the chips, the selected row, the anchor's row
            for (int a = 0; a < na && a < 8; a++) ok = ok && !trect_meets(q, avoid[a]);
            ok = ok && (p.side < 0 || p.side == TOUR_SIDE_FREE || (p.cover == 0 && p.cover_page == 0));
            ok = ok && p.side == rec_side && p.cover == rec_cover && p.cover_page == rec_page && p.size == rec_size;
            ok = ok && q.w == sz[p.size].w && q.h == sz[p.size].h;
            if (p.conn.w > 0) {                                     // R2: a connector crosses no line of text (a row) between the mark and the panel
                ok = ok && p.side >= 0 && p.side < TOUR_SIDE_FREE && !trect_meets(p.mark, q);
                const bool vert = p.side == 0 || p.side == 2;
                for (int i = 0; i < nl; i++) {
                    const bool crosses = vert ? labels[i].y < p.conn.y + p.conn.h && p.conn.y < labels[i].y + labels[i].h
                                              : labels[i].x < p.conn.x + p.conn.w && p.conn.x < labels[i].x + labels[i].w && trect_meets(labels[i], { p.conn.x, p.mark.y, p.conn.w, p.mark.h });
                    const int mx = labels[i].x + labels[i].w / 2, my = labels[i].y + labels[i].h / 2;      // the element's own label: its middle under the mark
                    const bool own = mx >= p.mark.x && mx < p.mark.x + p.mark.w && my >= p.mark.y && my < p.mark.y + p.mark.h;
                    ok = ok && (!crosses || own);
                }
            }
            if (!ok) {
                bad++;
                printf("FAIL %s: side %d cover %d page %d size %d (recorded %d %d %d %d) panel %d,%d %dx%d mark %d,%d %dx%d\n", TOUR_LAYOUTS[li].name, p.side,
                       p.cover, p.cover_page, p.size, rec_side, rec_cover, rec_page, rec_size, q.x, q.y, q.w, q.h, p.mark.x, p.mark.y, p.mark.w, p.mark.h);
            }
            clear += p.cover == 0;
            pageonly += p.cover == 0 && p.cover_page > 0;
            other += p.size > 0;
            if (p.cover > worst) {
                worst = p.cover;
                worst_name = TOUR_LAYOUTS[li].name;
            }
        }
        CHECK(bad == 0 && nlay > 0);
        CHECK(vmax <= TOUR_VISITS_MAX);
        printf("S10/S11 real screens: %d coach steps placed as recorded, the panel clear of the mark, the status line, the key bar, the chips, the selected row and "
               "the anchor's row and %d px inside the content; %d cover no row text (names, values, badges), %d of them a page line only; %d take another size; the "
               "most row text covered is %d px (%s)\n", nlay, TOUR_INSET, clear, pageonly, other, worst, worst_name);
        printf("S10/S11 cost: label visits per tour_place call: max %lu (%s), mean %lu over %d screens (bound %d)\n", vmax, vmax_name,
               nlay ? vsum / (unsigned long)nlay : 0UL, nlay, (int)TOUR_VISITS_MAX);
    }
    printf("test_tour: %s (%d failed)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
