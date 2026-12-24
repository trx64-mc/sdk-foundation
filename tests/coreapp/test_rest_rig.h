// The rig of the REST units (test_rest.cc, test_restoff.cc): a core with a settings file and a few operations, a request fed to the parser in small pieces and answered by rest_serve.
#ifndef TEST_REST_RIG_H
#define TEST_REST_RIG_H

#include <string>
#include <vector>
#include <algorithm>
#include "check.h"
#include "fakes.h"
#include "test_core.h"
#include "rest.h"
#include "restx.h"
#include "rpc.h"
#include "wsproto.h"
#include "svc.h"
#include "ops_glue.h"
#include "menuctl.h"
#include "keyboard.h"
#include "memops.h"
#include "rpccontract.h"
#include "uic.h"
#include "cbm1541_api.h"
#include <fstream>
#include <set>
#include <map>

const CoreDesc *const core_table[] = { &testcore::desc, 0 };
#define CONTRACT_LIST GOLDEN_DIR "/trx64_contract_methods.txt"

// ---- operations the adapters know nothing about ---------------------------------------------------------------------------------
static std::string g_fresh;
static int g_fresh_calls;
static int op_fresh(CoreCtx *, const OpArgs &a, OpOut &o)
{
    g_fresh_calls++;
    char b[160];
    snprintf(b, sizeof(b), "mode=%d level=%d path=%s on=%d", (int)a.i(0), (int)a.i(1), a.s(2), (int)a.i(3));
    g_fresh = b;
    snprintf(o.msg, o.msglen, "fresh %s", b);
    return OPE_OK;
}
static int op_refuse(CoreCtx *, const OpArgs &, OpOut &o) { snprintf(o.msg, o.msglen, "I will not"); return OPE_FAILED; }
// P2-1: what a linked library registers under the name of a contract method (rpccontract.cc: "session/state" is a row, "monitor/exec" a -32601 row)
static int g_lib_calls;
static int op_lib_state(CoreCtx *, const OpArgs &, OpOut &o) { g_lib_calls++; snprintf(o.msg, o.msglen, "the library's state"); return OPE_OK; }
static int op_lib_monitor(CoreCtx *, const OpArgs &, OpOut &o) { g_lib_calls++; snprintf(o.msg, o.msglen, "the library's monitor"); return OPE_OK; }
static int op_blob(CoreCtx *, const OpArgs &, OpOut &) { return OPE_OK; }
static std::string g_run_path;
static int op_run(CoreCtx *, const OpArgs &a, OpOut &) { g_run_path = a.s(0); return OPE_OK; }
static std::string g_loadreset, g_crt;
static int op_loadreset(CoreCtx *, const OpArgs &a, OpOut &) { g_loadreset = a.s(0); return OPE_OK; }
static int op_crt(CoreCtx *, const OpArgs &a, OpOut &) { g_crt = a.s(0); return OPE_OK; }
static int g_poweroff;
static int op_poweroff(CoreCtx *, const OpArgs &, OpOut &) { g_poweroff++; return OPE_OK; }
static const char *const fresh_modes[] = { "alpha", "beta", "gamma" };
static const ArgSpec fresh_args[] = { ARG_ENUM("mode", fresh_modes, 3), ARG_INT("level", -5, 5), ARG_PATH("path"), ARG_BOOL("on") };
static const ArgSpec blob_args[] = { ARG_BLOB("data") };
static const ArgSpec run_args[] = { ARG_PATH("path") };
static const ArgSpec slot_arg[] = { ARG_SLOT("slot") };
static std::string g_state_text = "one";
static const char *st_text(CoreCtx *) { return g_state_text.c_str(); }
static const char *st_none(CoreCtx *) { return 0; }

// what the contract's mapped methods call: a memory, a drive, a PRG start
static std::string g_drive;
static int op_dmount(CoreCtx *, const OpArgs &a, OpOut &) { g_drive = std::string("mount ") + a.s(0) + " " + a.s(1) + " " + std::to_string(a.i(2)); return OPE_OK; }
static int op_deject(CoreCtx *, const OpArgs &a, OpOut &) { g_drive = std::string("eject ") + a.s(0); return OPE_OK; }
static int op_dreset(CoreCtx *, const OpArgs &a, OpOut &) { g_drive = std::string("reset ") + a.s(0); return OPE_OK; }
static int op_dpower(CoreCtx *, const OpArgs &a, OpOut &) { g_drive = std::string("power ") + std::to_string(a.i(0)); return OPE_OK; }
// T268 B6: the base's stream operations (netops.cc), as calls in order
static std::string g_streams;
static int op_sstart(CoreCtx *, const OpArgs &a, OpOut &) { g_streams += "start " + std::to_string(a.i(0)) + " " + a.s(1) + " " + std::to_string(a.i(2)) + ";"; return OPE_OK; }
static int op_sstop(CoreCtx *, const OpArgs &a, OpOut &) { g_streams += "stop " + std::to_string(a.i(0)) + ";"; return OPE_OK; }
static const ArgSpec sstart_args[] = { ARG_INT("id", 0, 2), ARG_STRING("dest", 36), ARG_INT("stop_after", 0, 65535) };
static const ArgSpec sstop_args[] = { ARG_INT("id", 0, 2) };
static int op_drun(CoreCtx *, const OpArgs &a, OpOut &) { g_drive = std::string("run ") + a.s(0) + " " + a.s(1); return OPE_OK; }
static std::string g_load;
static int op_cload(CoreCtx *, const OpArgs &a, OpOut &) { g_load = std::string(a.s(0)) + " " + std::to_string(a.i(1)); return OPE_OK; }
static const char *const dmodes[] = { "rw", "ro", "unlinked" };
static const ArgSpec dmount_args[] = { ARG_SLOT("slot"), ARG_PATH("path"), ARG_ENUM("mode", dmodes, 3) };
static const ArgSpec dslot_args[] = { ARG_SLOT("slot") };
static const ArgSpec drun_args[] = { ARG_SLOT("slot"), ARG_PATH("path") };
static const ArgSpec dpower_args[] = { ARG_INT("value", 0, 1) };
static const ArgSpec cload_args[] = { ARG_PATH("path"), ARG_INT("start", 0, 65535) };
static const MemRegion t_regions[] = { { 0, 0x10000, MK_RAM, 0, 0, "RAM" } };
static const MemMap t_mem = { t_regions, 1, false, 0 };

static void extra(OpRegistry *r, bool mem)
{
    r->contributor("zz");
    if (mem) {
        MEM_OPS(*r, t_mem, 0xFFFF);
    }
    r->add_op("drive.mount", dmount_args, 3, op_dmount);
    r->add_op("drive.eject", dslot_args, 1, op_deject);
    r->add_op("drive.reset", dslot_args, 1, op_dreset);
    r->add_op("drive.set_power", dpower_args, 1, op_dpower);
    r->add_op("stream.start_to", sstart_args, 3, op_sstart);
    r->add_op("stream.stop", sstop_args, 1, op_sstop);
    r->add_op("machine.power_off", 0, 0, op_poweroff);
    r->add_op("drive.mount_run", drun_args, 2, op_drun);
    r->add_op("prg.load", cload_args, 2, op_cload);
    r->add_op("zz.fresh", fresh_args, 4, op_fresh);
    r->add_op("zz.refuse", 0, 0, op_refuse);
    r->add_op("zz.blob", blob_args, 1, op_blob);
    r->add_op("prg.run", run_args, 1, op_run);
    r->add_op("prg.load_reset", run_args, 1, op_loadreset);
    r->add_op("crt.run", run_args, 1, op_crt);
    r->add_state("zz.text", st_text);
    r->add_state("zz.none", st_none);
    r->add_event("zz.changed", slot_arg);
    r->add_event("zz.ping", 0);
}

struct Rig {
    FakeIo io; FakeFs fs; PxRec px; CoreCtx c; Settings *st; Video *vid;
    Rig(bool mem = true)
    {
        memset(&c, 0, sizeof(c));
        c.desc = &testcore::desc; c.io = &io; c.fs = &fs;
        snprintf(c.core_version, sizeof(c.core_version), "0.7");
        extra(ops_of(&c), mem);
        st = new Settings(testcore::desc.settings, testcore::desc.nsettings, testcore::desc.store, &fs, "/usb0/cores/t.cfg", 0);
        st->load();
        c.settings = st;
        vid = new Video(testcore::desc.video, &px, &io);
        c.video = vid;
    }
    ~Rig() { delete st; delete vid; delete c.ops; }
};

struct Resp {
    int status;
    std::string body, head;
    bool ws;
};

// A request as a client sends it, fed to the parser in small pieces (a socket gives what it has), answered by rest_serve.
// A request as the client sends it, fed 7 bytes at a time
static Resp http_raw(Rig &r, const std::string &raw, int cap = 16384)
{
    HttpReq *q = new HttpReq;
    http_init(q);
    q->plan = [](void *u, HttpReq *h) { return rest_body_plan((CoreCtx *)u, h); };      // as the transport asks it (T268 B1)
    q->plan_user = &r.c;
    for (size_t i = 0; i < raw.size() && (q->state == HS_HEAD || q->state == HS_BODY); i += 7) {
        http_feed(q, raw.data() + i, (int)std::min<size_t>(7, raw.size() - i));
    }
    std::vector<char> out(cap);
    Resp rs;
    rs.ws = false;
    int n = q->state == HS_READY ? rest_serve(&r.c, *q, out.data(), cap, &rs.ws) : rest_serve_bad(*q, out.data(), cap);
    http_release(q);
    delete q;
    rs.status = 0;
    if (n < 0) {
        rs.status = -1;
        return rs;
    }
    std::string all(out.data(), n);
    rs.status = atoi(all.c_str() + 9);
    size_t e = all.find("\r\n\r\n");
    rs.head = all.substr(0, e);
    rs.body = all.substr(e + 4);
    if (!rs.ws) {
        size_t cl = rs.head.find("Content-Length: ");
        CHECK(cl != std::string::npos);
        if (cl != std::string::npos) CHECK_EQ(atoi(rs.head.c_str() + cl + 16), (int)rs.body.size());
    }
    return rs;
}

static Resp http(Rig &r, const std::string &method, const std::string &target, const std::string &body = "", const std::string &ctype = "",
                 const std::string &extra_headers = "", int cap = 16384)
{
    std::string raw = method + " " + target + " HTTP/1.1\r\nHost: board\r\n" + extra_headers;
    if (!body.empty()) {
        raw += "Content-Length: " + std::to_string(body.size()) + "\r\n";
        if (!ctype.empty()) raw += "Content-Type: " + ctype + "\r\n";
    }
    raw += "\r\n" + body;
    return http_raw(r, raw, cap);
}

static bool has(const std::string &s, const char *part) { return s.find(part) != std::string::npos; }
static bool has(const std::string &s, const std::string &part) { return s.find(part) != std::string::npos; }

#endif
