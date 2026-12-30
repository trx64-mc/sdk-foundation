// #563: the bug report of F8 is the operation diag.bug_report; every core app has it, whichever way its operations are registered. The diagnostics themselves are a stand-in here
// (board_stubs.cc): what is checked is that ops_of() asks for them.
#include "check.h"
#include "cores.h"
#include "fakes.h"
#include "test_core.h"
#include "ops_glue.h"

const CoreDesc *const core_table[] = { &testcore::desc, 0 };

static void own_ops(OpRegistry &r) { r.contributor("own"); }

static void has_bug_report(const CoreDesc &d)
{
    FakeFs fs;
    FakeIo io;
    CoreCtx c;
    memset(&c, 0, sizeof(c));
    c.desc = &d; c.io = &io; c.fs = &fs;
    CHECK(ops_of(&c)->find_op("diag.bug_report") != 0);
    CHECK(!ops_of(&c)->error()[0]);
}

int main()
{
    CoreDesc d = testcore::desc;
    d.register_ops = own_ops;                                  // a core whose code registers its own operations (C264, Amiga, PET, ...)
    d.from_record = false;
    has_bug_report(d);
    d.from_record = true;                                      // the same, described by its record
    has_bug_report(d);
    d.register_ops = 0;                                        // a record core without any
    has_bug_report(d);
    d.from_record = false;                                     // a descriptor without any
    has_bug_report(d);
    DONE("test_bugreport563");
}
