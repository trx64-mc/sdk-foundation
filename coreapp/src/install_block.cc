// The install block (T354 step 2): the files a core's bundle installs on the card at its start, and the reader of the bundle's files (the core's tour). The loop (run.cc) names nothing of it: libtab_files calls this.
// No global object with a constructor.
#include "libtab.h"
#include "instfiles.h"

void install_files_start(CoreCtx *c)
{
    c->install_files = core_files_install;
    c->cor_file = core_file_from_cor;
    core_files_install(c);                        // record 8 of the bundle: the files the core installs on the card, when missing; before the application scan, so that a sub-app it writes is listed at this start
}
