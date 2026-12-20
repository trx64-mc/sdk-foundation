// T299 P3, D12, D13: the core application's side of the shared player (tour.h). A core ships its tour as data: the file tours/menu.toml of its install
// folder (core.toml `install_dir`), which record 8 of its .cor carries and the application writes into the core's folder at the start (instfiles.h). The
// application reads the copy on the card first (the person may have edited it, as /Flash/trx/tours/<name>.toml replaces a host tour), else the same file in
// the .cor. No core name is in this code (T192 D24): which core has a tour is its own data.
#ifndef COREAPP_CORETOUR_H
#define COREAPP_CORETOUR_H

#include "tour.h"

struct CoreCtx;                                     // ctx.h: the SDK ships this header without the context's closure

#define CORETOUR_FILE "tours/menu.toml"             // relative to the core's folder, as record 8 holds it

// What the core app knows (P11): the types info, mark, do; the intents a tour may wait for or pass: area (or area:<n>: F<n>), tab (or tab:<n>), move, page, right
// (a setting's next value or the page a row opens; never a file's action) - nothing that runs an operation, starts the machine or writes a file (S17's rule for
// the core app's names; a setting's value is written as the person's own RIGHT writes it, D5); a goto "F<n>" or "F<n>/<tab id>"; the anchors item:<id> (the row's id, as the UI service names it: uicore),
// tab:<tab id>, nav:F<n>, row:sel, row:#<n>, title, status.
const TourApp &coretour_app(void);

// The core's tour: TFR_FILE (in *out), TFR_NONE (the core ships none), TFR_BROKEN (why says so), TFR_NOMEM. *from: "card" or "cor", where it was read.
int coretour_read(CoreCtx *c, TourFlow *out, char *why, int whylen, const char **from);

// Is there a tour at all (the card's copy, else the .cor's file), without reading it whole: for the F8 row
bool coretour_exists(CoreCtx *c);

// D12: is this the core's first start? True only when its settings file (ctx_settings_path) is not there and the medium says so: a folder of its path
// can be listed. A file that is there, or a medium that does not answer (a read error, a card that is gone), is no first start. run.cc asks it before the
// settings are read; the menu asks it again right before the tour's first start writes the settings file, and writes nothing when the answer is no.
bool coretour_first_start(CoreCtx *c);

#endif
