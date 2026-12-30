// T389 S11: an operation with four arguments, written with the declarations of SDK 0.10.0 (frozen below, from its ops.h and libapi.h), registers through the loader and is
// called by svc_call; and the layouts are those of 0.10.0. The code runs on the machine of the tests: no RISC-V image of an old application is loaded here.
#include <stddef.h>
#include <string>
#include "libload.h"
#include "fakes.h"
#include "check.h"
#include "ops.h"
#include "ops_glue.h"
#include "svc.h"

const CoreDesc *const core_table[] = { 0 };

namespace sdk0100 {
struct ArgSpec { const char *name; uint8_t type; int32_t lo, hi; const char *const *labels; uint16_t maxlen; };
struct OpArgs { int n; int32_t iv[4]; const char *sv[4]; const uint8_t *pv[4]; uint32_t nv[4]; };
struct OpOut { char *msg; int msglen; bool more; uint8_t *data; int datacap; int ndata; };
typedef int (*op_fn)(CoreCtx *c, const OpArgs &a, OpOut &o);
struct OpDef { const char *name; const char *owner; const ArgSpec *args; int16_t nargs; int8_t scope; op_fn fn; };
struct LibOpDecl { const char *name; const ArgSpec *args; int nargs; op_fn fn; };
enum { AT_INT, AT_BOOL, AT_ENUM, AT_STRING, AT_PATH };

static int g_calls, g_n;
static int32_t g_num, g_mode;
static std::string g_path, g_text;
static int op_four(CoreCtx *, const OpArgs &a, OpOut &o)
{
    g_calls++;
    g_n = a.n;
    g_path = a.sv[0];
    g_num = a.iv[1];
    g_mode = a.iv[2];
    g_text = a.sv[3];
    snprintf(o.msg, o.msglen, "four");
    return 0;
}
static const char *const modes[] = { "read", "write" };
static const ArgSpec four[] = { { "file", AT_PATH, 0, 0, 0, 519 }, { "count", AT_INT, 0, 1000, 0, 0 }, { "mode", AT_ENUM, 0, 1, modes, 0 }, { "note", AT_STRING, 0, 0, 0, 40 } };
static const LibOpDecl ops[] = { { "old.four", four, 4, op_four } };
}

static int reg_old(const LibApi *, LibRecord *rec)
{
    rec->struct_size = sizeof(*rec);
    rec->ops = (const LibOpDecl *)sdk0100::ops;
    rec->nops = 1;
    return 0;
}

struct Host : LibHost {
    void *alloc(uint32_t n) override { return malloc(n); }
    void release(void *p) override { free(p); }
    uint32_t addr_of(const void *p) override { return (uint32_t)(uintptr_t)p; }
    void sync_code(void *, uint32_t) override { }
    bool has_capability(const char *) override { return false; }
    const char *core_name() override { return "Model Core"; }
    int call_register(const Entry &, const LibApi *, LibRecord *) override { return 0; }
};

#define SAME_SIZE(T) static_assert(sizeof(T) == sizeof(sdk0100::T), #T)
#define SAME(T, m) static_assert(offsetof(T, m) == offsetof(sdk0100::T, m), #T "::" #m)
static_assert(OP_ARGS_MAX == 4 && AT_PATH == (int)sdk0100::AT_PATH, "argument types");
SAME_SIZE(ArgSpec); SAME(ArgSpec, type); SAME(ArgSpec, lo); SAME(ArgSpec, hi); SAME(ArgSpec, labels); SAME(ArgSpec, maxlen);
SAME_SIZE(OpArgs); SAME(OpArgs, iv); SAME(OpArgs, sv); SAME(OpArgs, pv); SAME(OpArgs, nv);
SAME_SIZE(OpOut); SAME(OpOut, msglen); SAME(OpOut, more); SAME(OpOut, data); SAME(OpOut, datacap); SAME(OpOut, ndata);
SAME_SIZE(OpDef); SAME(OpDef, owner); SAME(OpDef, args); SAME(OpDef, nargs); SAME(OpDef, scope); SAME(OpDef, fn);
SAME_SIZE(LibOpDecl); SAME(LibOpDecl, args); SAME(LibOpDecl, nargs); SAME(LibOpDecl, fn);

int main()
{
    FakeFs fs; Host host; OpRegistry reg; CoreCtx c;
    memset(&c, 0, sizeof(c));
    c.fs = &fs;
    c.ops = &reg;
    LibLoader ld(&host, &reg, U2A_BASE_MINOR);
    ld.add_services();
    ld.set_ctx(&c);
    char err[LIB_ERR_MAX] = "";
    CHECK_EQ(ld.link("oldlib", reg_old, U2A3_BUDGET_NONE, U2A3_BUDGET_NONE, 0, 0, err, LIB_ERR_MAX), LIB_OK);
    CHECK_STR(err, "");
    CHECK(reg.find_op("old.four") && !svc_desc("old.four"));

    static const char js[] = "{\"note\":\"hello\",\"mode\":\"write\",\"count\":321,\"file\":\"/usb0/a.bin\"}";
    JsonObj o;
    char why[80];
    CHECK_EQ(json_parse_object(js, (int)strlen(js), &o, why, sizeof(why)), 0);
    OpResult r;
    memset(&r, 0, sizeof(r));
    CHECK_EQ(svc_call(&c, "old.four", &o, &r), OPE_OK);
    CHECK_STR(r.msg, "four");
    CHECK_EQ(sdk0100::g_calls, 1);
    CHECK_EQ(sdk0100::g_n, 4);
    CHECK_STR(sdk0100::g_path.c_str(), "/usb0/a.bin");
    CHECK_EQ(sdk0100::g_num, 321);
    CHECK_EQ(sdk0100::g_mode, 1);
    CHECK_STR(sdk0100::g_text.c_str(), "hello");
    DONE("test_oldop389");
}
