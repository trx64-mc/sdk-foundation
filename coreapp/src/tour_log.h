// T299 S10, S11: every tour_place call as one line of integers, for the menu simulator (--tour-layouts FILE), whose lines are the real screens the unit
// plays again (tests/coreapp/tour_layouts.inc in test_tour.cc). Null on the board: the player costs one test of a pointer. Not a header of the SDK.
#ifndef COREAPP_TOUR_LOG_H
#define COREAPP_TOUR_LOG_H

// "found ex ey ew eh  ax ay aw ah  cx cy cw ch  nsizes {w h}*  side cover cover_page size  navoid {x y w h}*  nlabels {x y w h page}*"
// (elem, markarea, content, the sizes offered, the result's side, cover, cover_page and size, the rectangles to avoid, the labels with their page-line flag)
extern void (*tour_place_log)(const char *line);

// The label visits of the last tour_place call: preparing and sorting them once, then the searches and scans for every candidate it weighed (test_tour's
// bound on its cost, T299 §5)
extern unsigned long tour_place_iters;

#endif
