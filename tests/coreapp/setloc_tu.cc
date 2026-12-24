// A second translation unit of test_setloc: the pointer and the state are ONE object for the whole image (the host.cfg reader, the start and the notice are different files). A `static inline`
// accessor gave each file a pointer of its own (found in ue2emu, T358 B step 2).
#include "setloc.h"
int setloc_tu_state(void) { return (int)setloc_state(); }
int setloc_tu_medium(void) { return (int)setloc_medium(); }
const char *setloc_tu_root(void) { return setloc_root(setloc_mc_medium()); }
