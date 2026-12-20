// T299 §5 (review of step 6/7): tour_place over the recorded screens (tests/coreapp/tour_layouts.inc) and N random layouts, one line per placement with every
// field of TourPlace, and the labels each call visited in a second file. placecmp.sh builds it against two tour.cc and compares the first files.
// Usage: placecmp OUT VISITS [N]
#include "tour.h"
#include "tour_layouts.inc"
#include <stdio.h>
#include <stdlib.h>

__attribute__((weak)) unsigned long tour_place_iters;             // a tour.cc without the counter: its visits read 0

static unsigned rs = 12345;
static int rnd(int n)
{
    rs = rs * 1103515245u + 12345u;
    return (int)((rs >> 8) % (unsigned)n);
}

static void dump(FILE *f, FILE *g, const char *name, const TourPlace &p)
{
    fprintf(f, "%s mark %d %d %d %d panel %d %d %d %d conn %d %d %d %d side %d cover %d page %d size %d\n", name, p.mark.x, p.mark.y, p.mark.w, p.mark.h,
            p.panel.x, p.panel.y, p.panel.w, p.panel.h, p.conn.x, p.conn.y, p.conn.w, p.conn.h, p.side, p.cover, p.cover_page, p.size);
    fprintf(g, "%s %lu\n", name, tour_place_iters);
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: placecmp OUT VISITS [N]\n");
        return 2;
    }
    FILE *f = fopen(argv[1], "w"), *g = fopen(argv[2], "w");
    if (!f || !g) {
        return 2;
    }
    const int nrand = argc > 3 ? atoi(argv[3]) : 20000;
    const int nlay = (int)(sizeof(TOUR_LAYOUTS) / sizeof(TOUR_LAYOUTS[0]));
    for (int li = 0; li < nlay; li++) {                           // the recorded screens, read as test_tour reads them
        const int *d = TOUR_LAYOUTS[li].d;
        const TRect elem = { d[1], d[2], d[3], d[4] }, markarea = { d[5], d[6], d[7], d[8] }, content = { d[9], d[10], d[11], d[12] };
        const int ns = d[13] < TOUR_SIZES ? d[13] : TOUR_SIZES;
        TourSize sz[TOUR_SIZES];
        for (int i = 0; i < ns; i++) {
            sz[i] = { d[14 + 2 * i], d[15 + 2 * i] };
        }
        const int *r = d + 14 + 2 * d[13];
        const int na = r[4];
        TRect avoid[8], labels[200];
        unsigned char pg[200];
        for (int i = 0; i < na && i < 8; i++) {
            avoid[i] = { r[5 + 4 * i], r[6 + 4 * i], r[7 + 4 * i], r[8 + 4 * i] };
        }
        const int *l = r + 5 + 4 * na, nl = l[0] < 200 ? l[0] : 200;
        for (int i = 0; i < nl; i++) {
            labels[i] = { l[1 + 5 * i], l[2 + 5 * i], l[3 + 5 * i], l[4 + 5 * i] };
            pg[i] = (unsigned char)l[5 + 5 * i];
        }
        TourPlace p;
        tour_place(elem, d[0] != 0, markarea, content, avoid, na < 8 ? na : 8, labels, pg, nl, sz, ns, &p);
        dump(f, g, TOUR_LAYOUTS[li].name, p);
    }
    for (int k = 0; k < nrand; k++) {                             // random pages: 20-160 labels, a page line in five, a rail item, a selected row, 1-3 sizes
        const TRect markarea = { 0, 40, 960, 500 };
        const TRect content = rnd(3) == 0 ? TRect{ 120, 40, 840, 470 } : TRect{ 170, 40, 790, 470 };
        TRect avoid[3];
        int na = 0;
        avoid[na++] = { 0, 510, 960, 30 };
        if (rnd(2)) {
            avoid[na++] = { content.x, 480, content.w, 16 };
        }
        static TRect labels[160];
        static unsigned char pg[160];
        const int nl = 20 + rnd(141);
        for (int i = 0; i < nl; i++) {
            labels[i] = { content.x + rnd(content.w - 6), content.y + rnd(content.h - 14), 6 + rnd(300), 14 + rnd(6) };
            pg[i] = (unsigned char)(rnd(5) == 0);
        }
        const bool found = rnd(6) != 0;
        TRect elem = labels[rnd(nl)];
        if (rnd(3) == 0) {
            elem = { 0, 40 + rnd(400), 120, 30 };
        }
        if (rnd(4) == 0) {
            avoid[na++] = { content.x + 20, elem.y - 4, content.w - 40, elem.h + 8 };
        }
        const int ns = 1 + rnd(3);
        TourSize sz[TOUR_SIZES];
        sz[0] = { 200 + rnd(200), 60 + rnd(120) };
        if (ns > 1) {
            sz[1] = { content.w - 24, 50 + rnd(40) };
        }
        if (ns > 2) {
            sz[2] = { 200, 100 + rnd(200) };
        }
        TourPlace p;
        tour_place(elem, found, markarea, content, avoid, na, labels, pg, nl, sz, ns, &p);
        char name[32];
        snprintf(name, sizeof(name), "rand-%d", k);
        dump(f, g, name, p);
    }
    fclose(f);
    fclose(g);
    return 0;
}
