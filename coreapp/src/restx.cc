// The Ultimate's REST routes (T268), the block ultimate_rest (T354 D16, issue #505): the alias table with its machine, runner, drive, stream and config rows, GET /v1/version, GET and POST
// /v1/machine:input, GET /v1/drives and PUT /v1/apps:run_file and /v1/apps/<name>:run. The base (rest.cc) asks the block's table (restxapi.h) for every request none of its own routes took; the
// block asks the base for the answers and the arguments (restint.h). Taken by every core but one whose record has `no_ultimate_rest`: without it none of this is linked.
#include "restx.h"
#include "restint.h"
#include "svc.h"
#include "ops_glue.h"
#include "netalloc.h"
#include "cbm1541_api.h"
#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

// ---- the alias table (Q2) ------------------------------------------------------------------------------------------------------
// The paths of Gideon's REST that our own tests and scripts use, and those C64RE's c64u backend uses (T268, TRX64-Ultimate U24 D2), each pointing at an operation of
// this service layer. An alias whose operation no contributor of this core registered answers 501 and names it, so a script finds out what the core lacks instead
// of getting a 404. `machine:reset` is the CPU reset that keeps the RAM and `machine:reboot` the full restart (T79.1 PoC 3/4: reset writes the ROM images back,
// reboot initialises them all); `readmem` and `writemem` reach the core's own memory operations (machine.read_mem, machine.write_mem: a core's library registers
// them for its memory, trx64u's among them).
#define DRIVE_MAPS "mode:readwrite=rw,readonly=ro,unlinked;type:d64,g64,d71,g71,d81"
#define NO_DRIVE 0, 0, 0, 0, 0, 0, 0, 0, 400, "Invalid Drive '%s'"
#define NO_STREAM 0, 0, 0, 0, 0, 0, 0, 0, 404, "Unrecognized stream name '%s'"
const RestAlias rest_aliases[] = {
    { "PUT", "/v1/machine:reset", "machine.warm_reset", 0, 0 },                                        // T268 B7: the REST input is let go by the operation (boot.cc), as trx64g's route_machine.cc does
    { "PUT", "/v1/machine:reboot", "machine.cold_reset", 0, 0 },
    { "PUT", "/v1/machine:poweroff", "machine.power_off", 0, 0 },                                         // T268 B7: an operation of the core's library
    { "PUT", "/v1/machine:reload_roms", "machine.reload_roms", 0, 0 },
    { "GET", "/v1/machine:readmem", "machine.read_mem", 0, 0 },
    { "PUT", "/v1/machine:writemem", "machine.write_mem", 0, 0 },
    { "POST", "/v1/machine:writemem", "machine.write_mem", 0, 0 },
    // T268 B4: the runners, a file on the device (PUT, `file`) or the body (POST, an upload into a temp file); load_prg resets, loads and leaves READY with the
    // BASIC pointers set, as trx64g's (fork route_runners.cc:94-162): the operation prg.load_reset of the core's library, not prg.load (which needs `start` and runs);
    // run_crt names the generic crt.run (`path`), which a core's library registers for its cartridges (no core name in this file, T192 D24)
    { "PUT", "/v1/runners:run_prg", "prg.run", "file", "path" },
    { "POST", "/v1/runners:run_prg", "prg.run", 0, 0, REST_BODY_FILE, "prg" },
    { "PUT", "/v1/runners:load_prg", "prg.load_reset", "file", "path" },
    { "POST", "/v1/runners:load_prg", "prg.load_reset", 0, 0, REST_BODY_FILE, "prg" },
    { "PUT", "/v1/runners:run_crt", "crt.run", "file", "path" },
    { "POST", "/v1/runners:run_crt", "crt.run", 0, 0, REST_BODY_FILE, "crt" },
    // T268 B5: the drives. Drive A is the drive library's one slot (drive_a); another letter is 400 "Invalid Drive" as on trx64g (fork route_drives.cc), which a core without
    // a second drive answers there too. PUT mounts a file of the device (`image`), POST the body (an upload named upload.<type>); `type` is the image's extension, which is
    // what the drive library reads an image by; `mode` is trx64g's word for the library's rw / ro / unlinked.
    { "PUT", "/v1/drives/a:mount", "drive.mount", "image", "path", REST_BODY_INLINE, "=type", "slot=drive_a&?mode=readwrite", DRIVE_MAPS },
    { "POST", "/v1/drives/a:mount", "drive.mount", 0, 0, REST_BODY_FILE, "=type", "slot=drive_a&?mode=readwrite", DRIVE_MAPS },
    { "PUT", "/v1/drives/a:remove", "drive.eject", 0, 0, 0, 0, "slot=drive_a" },
    { "PUT", "/v1/drives/a:on", "drive.set_power", 0, 0, 0, 0, "value=1" },
    { "PUT", "/v1/drives/a:off", "drive.set_power", 0, 0, 0, 0, "value=0" },
    { "PUT", "/v1/drives/a:reset", "drive.reset", 0, 0, 0, 0, "slot=drive_a" },
    { "PUT", "/v1/drives/{drive}:mount", NO_DRIVE },
    { "POST", "/v1/drives/{drive}:mount", NO_DRIVE },
    { "PUT", "/v1/drives/{drive}:remove", NO_DRIVE },
    { "PUT", "/v1/drives/{drive}:on", NO_DRIVE },
    { "PUT", "/v1/drives/{drive}:off", NO_DRIVE },
    { "PUT", "/v1/drives/{drive}:reset", NO_DRIVE },
    // T268 B6: the streams as trx64g's (fork route_streams.cc): `ip` is the destination ("host[:port]", the port 11000 + id when none is given), the stream runs until it
    // is stopped (stop_after 0); the video stream stops the debug stream first. The name is matched without case (trx64g's StreamNameToInt compares with strcasecmp);
    // another name is 404 "Unrecognized stream name".
    { "PUT", "/v1/streams/video:start", "stream.start_to", "ip", "dest", 0, 0, "id=0&stop_after=0", 0, "stream.stop?id=2", 0, 0, REST_NAME_NOCASE },
    { "PUT", "/v1/streams/audio:start", "stream.start_to", "ip", "dest", 0, 0, "id=1&stop_after=0", 0, 0, 0, 0, REST_NAME_NOCASE },
    { "PUT", "/v1/streams/debug:start", "stream.start_to", "ip", "dest", 0, 0, "id=2&stop_after=0", 0, 0, 0, 0, REST_NAME_NOCASE },
    { "PUT", "/v1/streams/video:stop", "stream.stop", 0, 0, 0, 0, "id=0", 0, 0, 0, 0, REST_NAME_NOCASE },
    { "PUT", "/v1/streams/audio:stop", "stream.stop", 0, 0, 0, 0, "id=1", 0, 0, 0, 0, REST_NAME_NOCASE },
    { "PUT", "/v1/streams/debug:stop", "stream.stop", 0, 0, 0, 0, "id=2", 0, 0, 0, 0, REST_NAME_NOCASE },
    { "PUT", "/v1/streams/{stream}:start", NO_STREAM },
    { "PUT", "/v1/streams/{stream}:stop", NO_STREAM },
    { "GET", "/v1/configs/{_}/{key}", "settings.get", 0, 0 },
    { "PUT", "/v1/configs/{_}/{key}", "settings.set", 0, 0 },
    { "PUT", "/v1/configs:reset_to_default", "settings.reset_to_host", 0, 0 },
};
const int rest_naliases = (int)(sizeof(rest_aliases) / sizeof(rest_aliases[0]));


// T268 B5: GET /v1/drives as trx64g's (fork route_drives.cc:19-54): one {"<letter>":{...}} per drive of the core, every member always there. The drive is the drive
// library's drive A (its export "cbm1541", the hook drive_table), listed when the core has its window (image_size); `rom` is the setting that names the drive's ROM in
// Gideon's c1541 store ("ROM for 1541 mode", the one the type uses), "" when the core has none. Neither a software IEC drive nor a printer is in the base: none is listed.
// A drive the library has not made yet answers drive_info false: it is listed off, at the library's own default unit 8 (d1541_drive.cc CbmDrive::CbmDrive).
// Built in place (respond_inplace): an image path of any length fits the answer buffer or is refused 507, never cut.
static int list_drives(CoreCtx *c, char *out, int cap)
{
    char *b = out + BODY_AT;
    const int bcap = cap - BODY_AT - 1;
    int p = 0;
    bool ok = bcap > 0 && json_put(b, bcap, &p, "{\"drives\":[");
    uint32_t size = 0;
    const Cbm1541Api *api = rest_hooks().drive_table ? (const Cbm1541Api *)rest_hooks().drive_table(&size) : 0;
    if (api && size >= offsetof(Cbm1541Api, image_size) + sizeof(api->image_size) && api->drive_info && api->image_size && api->image_size(0) > 0) {
        Cbm1541Info in;
        memset(&in, 0, sizeof(in));
        in.size = sizeof(in);
        if (!api->drive_info(0, &in)) {
            memset(&in, 0, sizeof(in));
            in.unit = 8;
        }
        static const char *const types[] = { "1541", "1571", "1581", "1541" };    // UNSET: the drive behaves as a 1541 (cbm1541_api.h)
        const char *type = types[in.type >= 0 && in.type <= 3 ? in.type : 3];
        char key[32], dir[200] = "";
        snprintf(key, sizeof(key), "ROM for %s mode", type);
        const char *rom = cfg_text(c, key);
        if (in.image_name && in.image_path) {                             // trx64g's image_path is the folder of the image
            const char *slash = strrchr(in.image_path, '/');
            int dl = slash ? (int)(slash - in.image_path) : 0;
            if (dl == 0 && slash) {
                dl = 1;                                                   // an image in the root: "/"
            }
            dl = dl < (int)sizeof(dir) ? dl : (int)sizeof(dir) - 1;      // the board's printf has no "%.*s"
            memcpy(dir, in.image_path, dl);
            dir[dl] = 0;
        }
        ok = ok && json_put(b, bcap, &p, "{\"a\":{\"enabled\":%s,\"bus_id\":%d,\"type\":", in.powered ? "true" : "false", in.unit);
        ok = ok && json_put_string(b, bcap, &p, type);
        ok = ok && json_put(b, bcap, &p, ",\"rom\":");
        ok = ok && json_put_string(b, bcap, &p, rom);
        ok = ok && json_put(b, bcap, &p, ",\"image_file\":");
        ok = ok && json_put_string(b, bcap, &p, in.image_name ? in.image_name : "");
        ok = ok && json_put(b, bcap, &p, ",\"image_path\":");
        ok = ok && json_put_string(b, bcap, &p, dir);
        ok = ok && json_put(b, bcap, &p, "}}");
    }
    ok = ok && json_put(b, bcap, &p, "],\"errors\":[]}");
    return ok ? rest_respond_inplace(out, cap, 200, p) : rest_respond_text(out, cap, 507, "The answer does not fit");
}

// Sets the string argument `k` of `o` to `v` (replacing one of that name); false when it does not fit.
static bool obj_set(JsonObj *o, const char *k, const char *v)
{
    int l = (int)strlen(v) + 1, slot = -1;
    for (int i = 0; i < o->n; i++) {
        if (!strcmp(o->key[i], k)) slot = i;
    }
    if ((slot < 0 && o->n >= JSON_KV_MAX) || o->used + l > JSON_BUF_MAX || strlen(k) >= JSON_KEY_MAX) {
        return false;
    }
    if (slot < 0) {
        slot = o->n++;
        snprintf(o->key[slot], JSON_KEY_MAX, "%s", k);
    }
    memcpy(o->buf + o->used, v, l);
    memset(&o->v[slot], 0, sizeof(o->v[slot]));
    o->v[slot].t = J_STR;
    o->v[slot].s = o->buf + o->used;
    o->used += l;
    return true;
}

// The alias that matches method and path, with the segment arguments filled into `o`. Null: none.
static const RestAlias *match_alias(const char *method, const char *path, JsonObj *o)
{
    for (int a = 0; a < rest_naliases; a++) {
        const RestAlias &al = rest_aliases[a];
        if (strcmp(al.method, method)) {
            continue;
        }
        const char *pat = al.pattern, *s = path;
        const char *nc_from = 0, *nc_to = 0;                              // T268 B6: REST_NAME_NOCASE - the last segment's name, up to its ':'
        if (al.flags & REST_NAME_NOCASE) {
            nc_from = strrchr(al.pattern, '/');
            nc_to = nc_from ? strchr(nc_from, ':') : 0;
        }
        JsonObj t;
        memset(&t, 0, sizeof(t));
        bool ok = true;
        while (ok && *pat && *s) {
            if (*pat == '{') {
                const char *close = strchr(pat, '}');
                if (!close) {
                    ok = false;
                    break;
                }
                char name[JSON_KEY_MAX];
                int nl = (int)(close - pat - 1);
                if (nl <= 0 || nl >= (int)sizeof(name)) {
                    ok = false;
                    break;
                }
                memcpy(name, pat + 1, nl);
                name[nl] = 0;
                const char stop = close[1] && close[1] != '/' ? close[1] : '/';    // T268 B5: "{drive}:mount" ends the segment at the ':'
                const char *seg_end = s;
                while (*seg_end && *seg_end != '/' && *seg_end != stop) {
                    seg_end++;
                }
                int sl = (int)(seg_end - s);
                if (sl == 0) {
                    ok = false;
                    break;
                }
                if (strcmp(name, "_")) {
                    if (t.n >= JSON_KV_MAX || t.used + sl + 1 > JSON_BUF_MAX) {
                        ok = false;
                        break;
                    }
                    memcpy(t.buf + t.used, s, sl);
                    t.buf[t.used + sl] = 0;
                    memcpy(t.key[t.n], name, nl + 1);
                    t.v[t.n].t = J_STR;
                    t.v[t.n].s = t.buf + t.used;
                    t.used += sl + 1;
                    t.n++;
                }
                pat = close + 1;
                s += sl;
            } else if (*pat == *s || (nc_to && pat > nc_from && pat < nc_to && tolower((unsigned char)*pat) == tolower((unsigned char)*s))) {
                pat++;
                s++;
            } else {
                ok = false;
            }
        }
        if (ok && !*pat && !*s) {
            // hand the segment arguments to the caller's object, behind what is already there
            for (int k = 0; k < t.n && o->n < JSON_KV_MAX; k++) {
                int l = (int)strlen(t.v[k].s) + 1;
                if (o->used + l > JSON_BUF_MAX) {
                    break;
                }
                memcpy(o->buf + o->used, t.v[k].s, l);
                memcpy(o->key[o->n], t.key[k], strlen(t.key[k]) + 1);
                o->v[o->n].t = J_STR;
                o->v[o->n].s = o->buf + o->used;
                o->used += l;
                o->n++;
            }
            return &al;
        }
    }
    return 0;
}

static bool path_known(const char *path)
{
    for (int a = 0; a < rest_naliases; a++) {
        JsonObj t;
        memset(&t, 0, sizeof(t));
        // the same path under another method: the pattern with every method
        const RestAlias &al = rest_aliases[a];
        if (match_alias(al.method, path, &t)) {
            return true;
        }
    }
    return false;
}

// Gideon's clients look for "errors": an empty list is success; ours add the result of the operation
static int alias_reply(char *out, int cap, const OpResult &r)
{
    char b[OP_MSG_MAX * 2 + 96 + 400];
    int p = 0;
    json_put(b, sizeof(b), &p, "{\"errors\":[");
    if (r.code) {
        json_put_string(b, sizeof(b), &p, r.msg);
    }
    json_put(b, sizeof(b), &p, "],\"result\":");
    svc_put_result(b, sizeof(b), &p, r);
    json_put(b, sizeof(b), &p, "}");
    return rest_respond(out, cap, svc_http_status(r.code), b, p);
}

// Removes every argument named k.
static void obj_del(JsonObj *o, const char *k)
{
    int w = 0;
    for (int i = 0; i < o->n; i++) {
        if (strcmp(o->key[i], k)) {
            if (w != i) {
                memcpy(o->key[w], o->key[i], JSON_KEY_MAX);
                o->v[w] = o->v[i];
            }
            w++;
        }
    }
    o->n = w;
}

static const char *obj_str(const JsonObj *o, const char *k)
{
    const JsonVal *v = o->get(k);
    return v && v->t == J_STR ? v->s : 0;
}

// T268 B5: the row's fixed arguments ("slot=drive_a&?mode=readwrite"): each one replaces the client's, a '?' one only fills in a missing one. False when they do not fit.
static bool apply_fixed(JsonObj *o, const char *fixed)
{
    for (const char *f = fixed; f && *f;) {
        const char *amp = strchr(f, '&');
        const int len = amp ? (int)(amp - f) : (int)strlen(f);
        const char *eq = (const char *)memchr(f, '=', len);
        const bool dflt = *f == '?';
        const int ks = dflt ? 1 : 0;
        const int kl = (eq ? (int)(eq - f) : len) - ks;
        const int vl = eq ? len - (int)(eq - f) - 1 : 0;
        char k[JSON_KEY_MAX], v[64];
        if (kl <= 0 || kl >= (int)sizeof(k) || vl >= (int)sizeof(v)) {
            return false;
        }
        memcpy(k, f + ks, kl);
        k[kl] = 0;
        if (vl) {
            memcpy(v, eq + 1, vl);
        }
        v[vl] = 0;
        if (!dflt || !o->get(k)) {
            obj_del(o, k);
            if (!obj_set(o, k, v)) {
                return false;
            }
        }
        f = amp ? amp + 1 : f + len;
    }
    return true;
}

// T268 B5: the values the row's arguments may take ("mode:readwrite=rw,unlinked;type:d64,g64"), compared without case. A listed "a=b" becomes b; a value that is not
// listed is refused with trx64g's words in why ("Invalid Type 'xyz'"). An argument the client did not give is not looked at.
static bool apply_maps(JsonObj *o, const char *maps, char *why, int whylen)
{
    for (const char *m = maps; m && *m;) {
        const char *semi = strchr(m, ';');
        const char *end = semi ? semi : m + strlen(m);
        const char *colon = (const char *)memchr(m, ':', end - m);
        char name[JSON_KEY_MAX];
        const int nl = colon ? (int)(colon - m) : 0;
        if (nl > 0 && nl < (int)sizeof(name)) {
            memcpy(name, m, nl);
            name[nl] = 0;
            const char *val = obj_str(o, name);
            bool hit = !val;
            for (const char *e = colon + 1; val && !hit && e < end;) {
                const char *comma = (const char *)memchr(e, ',', end - e);
                const char *ee = comma ? comma : end;
                const char *to = (const char *)memchr(e, '=', ee - e);
                const int al = (int)((to ? to : ee) - e);
                if ((int)strlen(val) == al && !strncasecmp(val, e, al)) {
                    hit = true;
                    char nv[32];
                    const int tl = to ? (int)(ee - to - 1) : 0;
                    if (to && tl < (int)sizeof(nv)) {
                        memcpy(nv, to + 1, tl);
                        nv[tl] = 0;
                        obj_del(o, name);
                        if (!obj_set(o, name, nv)) {                     // no room left for the mapped value: refused, not dropped (a readonly mount would go readwrite)
                            snprintf(why, whylen, "the arguments are longer than this adapter keeps");
                            return false;
                        }
                    }
                }
                e = comma ? comma + 1 : end;
            }
            if (!hit) {
                snprintf(why, whylen, "Invalid %c%s '%s'", name[0] >= 'a' && name[0] <= 'z' ? name[0] - 32 : name[0], name + 1, val);
                return false;
            }
        }
        m = semi ? semi + 1 : end;
    }
    return true;
}

// The extension of a path without its dot, "" when it has none.
static const char *ext_of(const char *path)
{
    const char *slash = strrchr(path, '/'), *dot = strrchr(path, '.');
    return dot && (!slash || dot > slash) ? dot + 1 : "";
}

// The value of the pattern's first {name}: the path's (match_alias put it behind the query's arguments).
static const char *seg_first(const RestAlias *al, const JsonObj *o)
{
    const char *open = strchr(al->pattern, '{'), *close = open ? strchr(open, '}') : 0;
    if (!close || close - open - 1 >= JSON_KEY_MAX) {
        return "";
    }
    char name[JSON_KEY_MAX];
    memcpy(name, open + 1, close - open - 1);
    name[close - open - 1] = 0;
    for (int k = o->n - 1; k >= 0; k--) {
        if (!strcmp(o->key[k], name) && o->v[k].t == J_STR) {
            return o->v[k].s;
        }
    }
    return "";
}

// trx64g's refusal: {"errors":["..."]} with the status
static int errors_reply(char *out, int cap, int status, const char *msg)
{
    char b[300];
    int p = 0;
    json_put(b, sizeof(b), &p, "{\"errors\":[");
    json_put_string(b, sizeof(b), &p, msg);
    json_put(b, sizeof(b), &p, "]}");
    return rest_respond(out, cap, status, b, p);
}

// T268 B6: the row's `before` ("stream.stop?id=2"), when its operation is registered; what it answers is not looked at.
static void call_before(CoreCtx *c, const char *before, OpResult *r)
{
    const char *qm = strchr(before, '?');
    const int ol = qm ? (int)(qm - before) : (int)strlen(before);
    char op[64];
    if (ol >= (int)sizeof(op)) {
        return;
    }
    memcpy(op, before, ol);
    op[ol] = 0;
    JsonObj *a = ops_of(c)->find_op(op) ? net_new<JsonObj>() : 0;
    if (!a) {
        return;
    }
    memset(a, 0, sizeof(*a));
    char why[64];
    if (rest_form_into(qm ? qm + 1 : "", a, why, sizeof(why))) {
        svc_call(c, op, a, r);
    }
    net_delete(a);
}

static int serve_alias(CoreCtx *c, const HttpReq &q, JsonObj *o, const RestAlias *al, char *out, int cap)
{
    if (!al->ops) {                                                       // T268 B5: a row that only refuses (a drive letter the core has not)
        char msg[160];
        snprintf(msg, sizeof(msg), al->refuse ? al->refuse : "%s", seg_first(al, o));
        return errors_reply(out, cap, al->status ? al->status : 400, msg);
    }
    const char *op = al->ops;
    OpResult r;
    if (!ops_of(c)->find_op(op)) {
        svc_fail(&r, OPE_UNSUPPORTED, "%s needs the operation %s, which this core did not register", q.path, al->ops);
        return alias_reply(out, cap, r);
    }
    const bool consent = rest_token_ok(q.tok_q) || rest_token_ok(q.tok_bearer) || rest_token_ok(q.tok_x);   // T268 D2: the token is the person's consent
    if (!consent && rest_ui_op_destructive && rest_ui_op_destructive(op)) {       // an alias carries its arguments in the path: it cannot wait for an answer
        svc_fail(&r, OPE_FAILED, "%s asks for a confirmation first: POST /v1/ops/%s and answer the question it opens", q.path, op);
        return alias_reply(out, cap, r);
    }
    if (al->from) {
        for (int k = 0; k < o->n; k++) {
            if (!strcmp(o->key[k], al->from) && !o->get(al->to)) {
                snprintf(o->key[k], JSON_KEY_MAX, "%s", al->to);
            }
        }
    }
    char why[96];
    if (!apply_fixed(o, al->fixed)) {
        svc_fail(&r, OPE_ARG, "more arguments than this adapter keeps");
        return alias_reply(out, cap, r);
    }
    if (!apply_maps(o, al->maps, why, sizeof(why))) {
        return errors_reply(out, cap, 400, why);
    }
    if (al->ext && al->ext[0] == '=') {                                   // T268 B5: the argument that names the file's extension is not the operation's
        const char *want = obj_str(o, al->ext + 1), *path = obj_str(o, "path");
        if (al->body != REST_BODY_FILE && want && want[0] && path && strcasecmp(ext_of(path), want)) {
            snprintf(why, sizeof(why), "The file is no .%s: its extension is its type here", want);
            return errors_reply(out, cap, 400, why);
        }
        obj_del(o, al->ext + 1);
    }
    if (al->body == REST_BODY_FILE) {                                     // T268 B4: the upload's temp file is the argument `path`
        const char *up = q.sink ? q.sink->path() : "";
        if (!up[0]) {
            svc_fail(&r, OPE_ARG, "Upload of file failed.");
            return alias_reply(out, cap, r);
        }
        if (!obj_set(o, "path", up)) {
            svc_fail(&r, OPE_ARG, "more arguments than this adapter keeps");
            return alias_reply(out, cap, r);
        }
    }
    if (al->before) {
        call_before(c, al->before, &r);
    }
    svc_call(c, op, o, &r);
    return alias_reply(out, cap, r);
}

// An upload: a managed temp file, written in pieces of 4 KB (the socket gives 256 bytes at a time; FatFs writes whole sectors). A failed write removes the file.
// `room` is Temp's free space when the plan was made: the file is refused 413 once it would grow past it (a chunked body has no Content-Length to check before).
class RestFileSink : public HttpSink {
public:
    char ext[12];
    void *h;
    char p[200];
    char *buf;
    int fill;
    uint64_t room, total;
    RestFileSink() : h(0), buf(0), fill(0), room(0), total(0) { ext[0] = 0; p[0] = 0; }
    int open(const char *name)
    {
        if (h || p[0]) {
            return 0;
        }
        if (!rest_temp().create) {
            return 507;
        }
        char nm[HTTP_NAME_MAX + 16];
        if (ext[0]) {
            snprintf(nm, sizeof(nm), "upload.%s", ext);
        } else {
            snprintf(nm, sizeof(nm), "%s", name && name[0] ? name : "upload");
        }
        buf = (char *)NET_ALLOC(4096);
        h = buf ? rest_temp().create(nm, p, sizeof(p)) : 0;
        if (!h) {
            p[0] = 0;
            return 507;
        }
        return 0;
    }
    bool flush()
    {
        bool ok = !fill || rest_temp().write(h, buf, fill);
        fill = 0;
        return ok;
    }
    int write(const char *d, int n)
    {
        if (!h) {
            return 0;                                                 // no file was opened (a multipart body before its first part)
        }
        if ((uint64_t)n > room - total) {
            return 413;
        }
        total += (uint64_t)n;
        while (n > 0) {
            int take = 4096 - fill < n ? 4096 - fill : n;
            memcpy(buf + fill, d, take);
            fill += take;
            d += take;
            n -= take;
            if (fill == 4096 && !flush()) {
                return 507;
            }
        }
        return 0;
    }
    int close()
    {
        if (!h) {
            return 0;
        }
        bool ok = flush();
        ok = rest_temp().close(h) && ok;
        h = 0;
        if (!ok) {
            abort();
            return 507;
        }
        return 0;
    }
    void abort()
    {
        if (h) {
            rest_temp().close(h);
            h = 0;
        }
        if (p[0] && rest_temp().remove) {
            rest_temp().remove(p);
        }
        p[0] = 0;
    }
    const char *path() const { return p; }
    void free_self()
    {
        free(buf);
        net_delete(this);
    }
};

// T268 B3: the body of POST /v1/machine:input, in a heap buffer of REST_INPUT_BODY_MAX bytes
class RestMemSink : public HttpSink {
public:
    char *buf;
    int n;
    RestMemSink() : buf(0), n(0) { }
    int write(const char *d, int len)
    {
        if (!buf) {
            buf = (char *)NET_ALLOC(REST_INPUT_BODY_MAX + 1);
            if (!buf) {
                return 507;
            }
        }
        if (len > REST_INPUT_BODY_MAX - n) {
            return 413;
        }
        memcpy(buf + n, d, len);
        n += len;
        buf[n] = 0;
        return 0;
    }
    const char *data(int *len) const
    {
        *len = n;
        return buf ? buf : "";
    }
    void free_self()
    {
        free(buf);
        net_delete(this);
    }
};

// An upload route's sink: a temp file on Temp, refused 413 when Content-Length is above its free space, and while it is written once the file passes it (chunked).
// `type` of the drives names the file (ext "=type").
static int file_sink(HttpReq *q, const RestAlias *al, const JsonObj *args)
{
    uint64_t room = 0;
    if (!rest_temp().create || !rest_temp().free_bytes || !rest_temp().free_bytes(&room)) {
        q->bad_why = "This board has no volume for uploads (Temp)";
        return 507;
    }
    if (!q->chunked && (uint64_t)q->content_length > room) {
        q->bad_why = "The upload is larger than the free space of Temp";
        return 413;
    }
    RestFileSink *f = net_new<RestFileSink>();
    if (!f) {
        q->bad_why = "No memory for the upload";
        return 507;
    }
    const char *e = al->ext && al->ext[0] == '=' ? obj_str(args, al->ext + 1) : al->ext;   // a mapped value: one of the row's listed words
    snprintf(f->ext, sizeof(f->ext), "%s", e ? e : "");
    f->room = room;
    q->sink = f;
    return 0;
}


// ---- the table the base asks (restxapi.h) ----------------------------------------------------------------------------------------------
// The paths that are the block's, a path of the alias table included (a method the table has no row for is 405, as before).
static int serve(CoreCtx *c, const HttpReq &q, char *out, int cap, bool *handled)
{
    *handled = true;
    const bool get = !strcmp(q.method, "GET"), post = !strcmp(q.method, "POST");
    if (!strcmp(q.path, "/v1/version")) {                                  // T268 B2: the Ultimate's REST interface version (FW api/routes.cc:156-169)
        if (!get) {
            return rest_respond_text(out, cap, 405, "GET only");
        }
        static const char ver[] = "{\"version\":\"0.1\",\"errors\":[]}";
        return rest_respond(out, cap, 200, ver, (int)sizeof(ver) - 1);
    }
    if (!strcmp(q.path, "/v1/machine:input")) {                          // T268 B3
        if (!get && !post) {
            return rest_respond_text(out, cap, 405, "GET or POST");
        }
        if (!rest_input) {
            return errors_reply(out, cap, 501, "This build has no REST input");
        }
        int blen = q.body_len;
        const char *body = q.sink ? q.sink->data(&blen) : q.body;
        int status = 200;
        int n = rest_input(post, q.ctype, body, blen, c->menu_open, out + BODY_AT, cap - BODY_AT - 1, &status);
        return n < 0 ? errors_reply(out, cap, 507, "The answer does not fit") : rest_respond_inplace(out, cap, status, n);
    }
    if (!strcmp(q.path, "/v1/apps:run_file") || (!strncmp(q.path, "/v1/apps/", 9) && strlen(q.path) > 13 && !strcmp(q.path + strlen(q.path) - 4, ":run"))) {
        // T268 B7: the runtime service (trxmon on trx64g, an app there) is the core's here: started with the core, never by this route
        if (strcmp(q.method, "PUT")) {
            return rest_respond_text(out, cap, 405, "PUT only");
        }
        const uint16_t port = rest_hooks().rpc_port ? rest_hooks().rpc_port() : 0;
        return port ? errors_reply(out, cap, 423, "the runtime service runs already (part of the core)") : errors_reply(out, cap, 404, "No such application");
    }
    if (!strcmp(q.path, "/v1/drives")) {
        return get ? list_drives(c, out, cap) : rest_respond_text(out, cap, 405, "GET only");
    }
    // the alias table
    JsonObj a;
    char why[160];
    memset(&a, 0, sizeof(a));
    if (!rest_args_of(q, &a, why, sizeof(why))) {
        OpResult r;
        svc_fail(&r, OPE_ARG, "%s", why);
        char b[OP_MSG_MAX * 2 + 64 + 400];
        int p = 0;
        svc_put_result(b, sizeof(b), &p, r);
        return rest_respond(out, cap, svc_http_status(r.code), b, p);
    }
    const RestAlias *al = match_alias(q.method, q.path, &a);
    if (al) {
        return serve_alias(c, q, &a, al, out, cap);
    }
    if (path_known(q.path)) {
        return rest_respond_text(out, cap, 405, "That path takes another method");
    }
    *handled = false;
    return 0;
}

static int serve_bad(const HttpReq &q, char *out, int cap, bool *handled)
{
    *handled = q.bad_status == 413 && !strcmp(q.path, "/v1/machine:input");
    if (!*handled) {
        return 0;
    }
    static const char big[] = "{\"errors\":[\"JSON body is too large.\"]}";   // T268 B3: a batch above REST_INPUT_BODY_MAX, answered as trx64g answers it (400)
    return rest_respond(out, cap, 400, big, (int)sizeof(big) - 1);
}

// T268 B1: where a body goes. An upload route streams into a temp file (file_sink); the batch of machine:input into a buffer of its own; a route the core cannot serve is refused without its body.
static int body_plan(CoreCtx *c, HttpReq *q)
{
    if (!strcmp(q->path, "/v1/machine:input")) {                          // T268 B3: the batch into a buffer of its own; no route, no body
        if (!rest_input || strcmp(q->method, "POST")) {
            q->skip_body = true;
            return 0;
        }
        if (!q->chunked && q->content_length > REST_INPUT_BODY_MAX) {
            q->bad_why = "JSON body is too large.";
            return 413;
        }
        RestMemSink *m = net_new<RestMemSink>();
        if (!m) {
            q->bad_why = "No memory for the request";
            return 507;
        }
        q->sink = m;
        return 0;
    }
    JsonObj *seg = net_new<JsonObj>();                                    // the query's and the path's arguments, as serve_alias will see them
    if (!seg) {
        q->bad_why = "No memory for the request";
        return 507;
    }
    memset(seg, 0, sizeof(*seg));
    char why[96];
    const bool args_ok = rest_form_into(q->query, seg, why, sizeof(why));
    const RestAlias *al = match_alias(q->method, q->path, seg);
    int rc = 0;
    if (al && (!al->ops || !ops_of(c)->find_op(al->ops) || !args_ok || !apply_maps(seg, al->maps, why, sizeof(why)))) {
        q->skip_body = true;                                              // T268 B5: refused without its body (a drive the core has not, an operation it did not register, a bad type)
    } else if (al && al->body == REST_BODY_FILE) {
        rc = file_sink(q, al, seg);
    }
    net_delete(seg);
    return rc;                                                            // 0 without a sink: the inline body
}

int (*rest_input)(bool post, const char *ctype, const char *body, int len, bool menu_open, char *out, int cap, int *status);

static const RestxApi g_restx = { sizeof(RestxApi), serve, body_plan, serve_bad };

// The table, without the board's binding of machine:input: restx_block.cc's restx_table binds it and returns this; a unit that has no restinput_http.cc sets rest_input itself and has its own restx_table (tests/coreapp/restx_unit.cc).
const void *restx_core(void)
{
    return &g_restx;
}
