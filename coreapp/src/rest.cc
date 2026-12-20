#include "rest.h"
#include "svc.h"
#include "ops_glue.h"
#include "wsproto.h"
#include "netalloc.h"
#include "uic.h"
#include "cbm1541_api.h"
#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "gitinfo.h"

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
    { "PUT", "/v1/machine:reset", "machine.warm_reset", 0, 0, 0, 0, 0, 0, 0, 0, 0, REST_RELEASE_INPUT },     // T268 B7: and the REST input let go, as trx64g's
    { "PUT", "/v1/machine:reboot", "machine.cold_reset", 0, 0, 0, 0, 0, 0, 0, 0, 0, REST_RELEASE_INPUT },    // route_machine.cc does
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

// ---- responses -------------------------------------------------------------------------------------------------------------------
static const char *reason(int status)
{
    switch (status) {
    case 101: return "Switching Protocols";
    case 200: return "OK";
    case 202: return "Accepted";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 414: return "URI Too Long";
    case 422: return "Unprocessable Entity";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    case 503: return "Service Unavailable";
    case 504: return "Gateway Timeout";
    }
    return "Error";
}

static int respond(char *out, int cap, int status, const char *body, int blen)
{
    int h = snprintf(out, cap, "HTTP/1.1 %d %s\r\nServer: TRX64 core app\r\nContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
                     status, reason(status), blen);
    if (h < 0 || h + blen >= cap) {
        return -1;
    }
    memcpy(out + h, body, blen);
    out[h + blen] = 0;
    return h + blen;
}

// A body built in place: it starts at out + BODY_AT, and the header is written in front of it once its length is known. A page of a listing is
// then not held twice (the task's stack is small).
#define BODY_AT 192
static int respond_inplace(char *out, int cap, int status, int blen)
{
    char head[BODY_AT];
    int h = snprintf(head, sizeof(head), "HTTP/1.1 %d %s\r\nServer: TRX64 core app\r\nContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
                     status, reason(status), blen);
    if (h < 0 || h >= BODY_AT || BODY_AT + blen >= cap) {
        return -1;
    }
    memmove(out + h, out + BODY_AT, blen);
    memcpy(out, head, h);
    out[h + blen] = 0;
    return h + blen;
}

static int respond_text(char *out, int cap, int status, const char *msg)
{
    char b[300];
    int p = 0;
    json_put(b, sizeof(b), &p, "{\"code\":%d,\"msg\":", status == 404 ? OPE_NOT_FOUND : OPE_ARG);
    json_put_string(b, sizeof(b), &p, msg);
    json_put(b, sizeof(b), &p, ",\"more\":false}");
    return respond(out, cap, status, b, p);
}

int rest_serve_bad(const HttpReq &q, char *out, int cap)
{
    if (q.bad_status == 413 && !strcmp(q.path, "/v1/machine:input")) {   // T268 B3: a batch above REST_INPUT_BODY_MAX, answered as trx64g answers it (400)
        static const char big[] = "{\"errors\":[\"JSON body is too large.\"]}";
        return respond(out, cap, 400, big, (int)sizeof(big) - 1);
    }
    return respond_text(out, cap, q.bad_status ? q.bad_status : 400, q.bad_why ? q.bad_why : "The request could not be read");
}

// ---- arguments from the query and the body ----------------------------------------------------------------------------------------
// Fills `o` from "a=1&b=x" (percent decoded). Later members win over earlier ones of the same name.
static bool form_into(const char *s, JsonObj *o, char *why, int whylen)
{
    while (s && *s) {
        const char *amp = strchr(s, '&');
        int len = amp ? (int)(amp - s) : (int)strlen(s);
        const char *eq = (const char *)memchr(s, '=', len);
        if (len > 0) {
            int kl = eq ? (int)(eq - s) : len;
            char key[JSON_KEY_MAX];
            if (kl >= (int)sizeof(key) || !http_unescape(s, kl, key, sizeof(key), true)) {
                snprintf(why, whylen, "a name in the arguments is too long or badly escaped");
                return false;
            }
            int vl = eq ? len - kl - 1 : 0;
            char *dst = o->buf + o->used;
            if (vl >= JSON_BUF_MAX - o->used || (vl && !http_unescape(eq + 1, vl, dst, JSON_BUF_MAX - o->used, true))) {
                snprintf(why, whylen, "a value in the arguments is too long or badly escaped");
                return false;
            }
            if (!vl) {
                dst[0] = 0;
            }
            int slot = -1;
            for (int k = 0; k < o->n; k++) {
                if (!strcmp(o->key[k], key)) {
                    slot = k;
                }
            }
            if (slot < 0) {
                if (o->n >= JSON_KV_MAX) {
                    snprintf(why, whylen, "more arguments than this adapter keeps");
                    return false;
                }
                slot = o->n++;
                memcpy(o->key[slot], key, strlen(key) + 1);
            }
            memset(&o->v[slot], 0, sizeof(o->v[slot]));
            o->v[slot].t = J_STR;
            o->v[slot].s = dst;
            o->used += vl + 1;
        }
        s = amp ? amp + 1 : 0;
    }
    return true;
}

static bool args_of(const HttpReq &q, JsonObj *o, char *why, int whylen)
{
    memset(o, 0, sizeof(*o));
    if (!form_into(q.query, o, why, whylen)) {
        return false;
    }
    if (q.body_len) {
        const char *b = q.body;
        while (*b == ' ' || *b == '\r' || *b == '\n') b++;
        if (*b == '{') {
            JsonObj j;
            if (json_parse_object(q.body, q.body_len, &j, why, whylen)) {
                return false;
            }
            for (int k = 0; k < j.n; k++) {
                int slot = -1;
                for (int m = 0; m < o->n; m++) {
                    if (!strcmp(o->key[m], j.key[k])) {
                        slot = m;
                    }
                }
                if (slot < 0) {
                    if (o->n >= JSON_KV_MAX) {
                        snprintf(why, whylen, "more arguments than this adapter keeps");
                        return false;
                    }
                    slot = o->n++;
                    memcpy(o->key[slot], j.key[k], strlen(j.key[k]) + 1);
                }
                o->v[slot] = j.v[k];
                if (j.v[k].t == J_STR) {
                    int l = (int)strlen(j.v[k].s) + 1;
                    if (o->used + l > JSON_BUF_MAX) {
                        snprintf(why, whylen, "the arguments are longer than this adapter keeps");
                        return false;
                    }
                    memcpy(o->buf + o->used, j.v[k].s, l);
                    o->v[slot].s = o->buf + o->used;
                    o->used += l;
                }
            }
        } else if (!form_into(q.body, o, why, whylen)) {
            return false;
        }
    }
    return true;
}

// ---- routes ------------------------------------------------------------------------------------------------------------------------
static int from_of(const HttpReq &q)
{
    JsonObj o;
    char why[64];
    memset(&o, 0, sizeof(o));
    if (!form_into(q.query, &o, why, sizeof(why))) {
        return 0;
    }
    const JsonVal *v = o.get("from");
    return v && v->t == J_STR ? atoi(v->s) : 0;
}

static int list_ops(CoreCtx *c, const HttpReq &q, char *out, int cap)
{
    OpRegistry *reg = ops_of(c);
    char *body = out + BODY_AT;
    int bcap = cap - BODY_AT - 1;
    int p = 0, from = from_of(q), i = from;
    json_put(body, bcap, &p, "{\"count\":%d,\"ops\":[", reg->nops());
    for (; i < reg->nops(); i++) {
        int mark = p;
        if ((i > from && !json_put(body, bcap - 40, &p, ",")) || !svc_put_op(body, bcap - 40, &p, *reg->op_at(i))) {
            p = mark;
            break;
        }
    }
    json_put(body, bcap, &p, "],\"next\":");
    if (i < reg->nops() && i > from) {
        json_put(body, bcap, &p, "%d}", i);
    } else {
        json_put(body, bcap, &p, "null}");
    }
    return respond_inplace(out, cap, 200, p);
}

static int list_states(CoreCtx *c, const HttpReq &q, char *out, int cap)
{
    OpRegistry *reg = ops_of(c);
    char *body = out + BODY_AT;
    int bcap = cap - BODY_AT - 1;
    int p = 0, from = from_of(q), i = from;
    json_put(body, bcap, &p, "{\"count\":%d,\"state\":[", reg->nstates());
    for (; i < reg->nstates(); i++) {
        int mark = p;
        if ((i > from && !json_put(body, bcap - 40, &p, ",")) || !svc_put_state(c, body, bcap - 40, &p, *reg->state_at(i))) {
            p = mark;
            break;
        }
    }
    json_put(body, bcap, &p, "],\"next\":");
    if (i < reg->nstates() && i > from) {
        json_put(body, bcap, &p, "%d}", i);
    } else {
        json_put(body, bcap, &p, "null}");
    }
    return respond_inplace(out, cap, 200, p);
}

static int list_events(CoreCtx *c, char *out, int cap)
{
    OpRegistry *reg = ops_of(c);
    char body[2048];
    int p = 0;
    json_put(body, sizeof(body), &p, "{\"count\":%d,\"events\":[", reg->nevents());
    for (int i = 0; i < reg->nevents(); i++) {
        if ((i && !json_put(body, sizeof(body), &p, ",")) || !svc_put_event(body, sizeof(body), &p, *reg->event_at(i))) {
            break;
        }
    }
    json_put(body, sizeof(body), &p, "]}");
    return respond(out, cap, 200, body, p);
}

static RestHooks s_hooks;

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
    const Cbm1541Api *api = s_hooks.drive_table ? (const Cbm1541Api *)s_hooks.drive_table(&size) : 0;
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
    return ok ? respond_inplace(out, cap, 200, p) : respond_text(out, cap, 507, "The answer does not fit");
}

static int respond_result(char *out, int cap, const OpResult &r)
{
    char b[OP_MSG_MAX * 2 + 64 + 400];
    int p = 0;
    svc_put_result(b, sizeof(b), &p, r);
    return respond(out, cap, svc_http_status(r.code), b, p);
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
    return respond(out, cap, svc_http_status(r.code), b, p);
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
    return respond(out, cap, status, b, p);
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
    if (form_into(qm ? qm + 1 : "", a, why, sizeof(why))) {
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
    if (r.code == OPE_OK && (al->flags & REST_RELEASE_INPUT) && rest_input_release) {
        rest_input_release();
    }
    return alias_reply(out, cap, r);
}

UicService *rest_uic;
bool (*rest_ui_op_destructive)(const char *op);
bool (*rest_ui_op_ask)(const char *op, const char *query, const char *body, int body_len, char *reply, int cap, int *status);

int rest_op_exec(CoreCtx *c, const char *name, const char *query, const char *body, int body_len, OpResult *r)
{
    HttpReq *q = net_new<HttpReq>();
    JsonObj *a = net_new<JsonObj>();
    if (!q || !a) {                                                       // no memory (the board's `new` would halt): the call fails, it does not run
        net_delete(q);
        net_delete(a);
        svc_fail(r, OPE_FAILED, "no memory for the request");
        return OPE_FAILED;
    }
    memset(q, 0, sizeof(*q));
    snprintf(q->query, sizeof(q->query), "%s", query ? query : "");
    int bl = body_len < HTTP_BODY_MAX ? body_len : HTTP_BODY_MAX;
    if (bl > 0) memcpy(q->body, body, bl);
    q->body_len = bl;
    char why[160];
    int rc;
    if (!args_of(*q, a, why, sizeof(why))) {
        svc_fail(r, OPE_ARG, "%s", why);
        rc = OPE_ARG;
    } else {
        rc = svc_call(c, name, a, r);
    }
    net_delete(a);
    net_delete(q);
    return rc;
}
int svc_call_net(CoreCtx *c, const char *name, const JsonObj *args, OpResult *r)
{
    if (rest_ui_op_destructive && rest_ui_op_destructive(name)) {
        svc_fail(r, OPE_FAILED, "%s asks for a confirmation first: POST /v1/ops/%s and answer the question it opens", name, name);
        return r->code;
    }
    return svc_call(c, name, args, r);
}
int (*rest_report)(CoreCtx *c, char *body, int cap, char *stamp, int stamplen);
int (*rest_input)(bool post, const char *ctype, const char *body, int len, bool menu_open, char *out, int cap, int *status);
void (*rest_input_release)(void);

bool rest_token_ok(const char *t)
{
    return rest_uic && uic_token_ok(rest_uic, t);
}

// T162: the report as a download - plain text, and the browser saves it under <YYYYMMDD-HHMMSS>.txt
static int respond_report(CoreCtx *c, char *out, int cap)
{
    if (!rest_report) {
        return respond_text(out, cap, 501, "This build has no bug report");
    }
    char stamp[24];
    int n = rest_report(c, out + BODY_AT, cap - BODY_AT, stamp, sizeof(stamp));
    if (n < 0) {
        return respond_text(out, cap, 503, "The bug report is being made or does not fit; try again");
    }
    char head[BODY_AT];
    int h = snprintf(head, sizeof(head), "HTTP/1.1 200 OK\r\nServer: TRX64 core app\r\nContent-Type: text/plain; charset=utf-8\r\n"
                     "Content-Disposition: attachment; filename=\"%s.txt\"\r\nContent-Length: %d\r\nConnection: close\r\n\r\n", stamp, n);
    if (h < 0 || h >= BODY_AT) {
        return -1;
    }
    memmove(out + h, out + BODY_AT, n);
    memcpy(out, head, h);
    out[h + n] = 0;
    return h + n;
}

static char s_start_what[200];
static volatile bool s_start_gate, s_start_done;

void rest_starting(const char *what)
{
    if (s_start_done) {
        return;
    }
    snprintf(s_start_what, sizeof(s_start_what), "%s", what ? what : "");   // a request may read it meanwhile: the text can be torn, never unterminated
    s_start_gate = true;
}

void rest_started(void)
{
    s_start_done = true;
    s_start_gate = false;
}

bool rest_start_gate(void)
{
    return s_start_gate;
}

int rest_object_members(const char *obj, char *buf, int cap)
{
    int a = 0, b = obj ? (int)strlen(obj) : 0;
    while (a < b && isspace((unsigned char)obj[a])) a++;
    while (b > a && isspace((unsigned char)obj[b - 1])) b--;
    if (b - a < 2 || obj[a] != '{' || obj[b - 1] != '}') {
        return -1;
    }
    a++;
    b--;
    while (a < b && isspace((unsigned char)obj[a])) a++;
    while (b > a && isspace((unsigned char)obj[b - 1])) b--;
    if (b - a >= cap) {
        return -1;
    }
    memcpy(buf, obj + a, b - a);
    buf[b - a] = 0;
    return b - a;
}

void rest_set_hooks(const RestHooks &h)
{
    s_hooks = h;
}

// The gates every request passes before any route, in this order: the start (T192.3), the service switch and the password (T228 R21), the token (T192.1 D-G).
enum { GATE_OK = 0, GATE_START, GATE_OFF, GATE_PASSWORD, GATE_TOKEN };
static int gate_of(const HttpReq &q)
{
    if (s_start_gate) {
        return GATE_START;
    }
    if (s_hooks.enabled && !s_hooks.enabled()) {
        return GATE_OFF;
    }
    if (s_hooks.password && !(rest_uic && !strcmp(q.path, "/v1/ui/ws"))) {
        const char *pw = s_hooks.password();
        if (pw && pw[0] && strcmp(q.password, pw) != 0) {                // a missing header is an empty string: it never equals a set password
            return GATE_PASSWORD;
        }
    }
    if (rest_uic && uic_gate(rest_uic, q.method, q.path, q.tok_q, q.tok_bearer, q.tok_x) != 0) {    // S2: before every route
        return GATE_TOKEN;
    }
    return GATE_OK;
}

int rest_serve(CoreCtx *c, const HttpReq &q, char *out, int cap, bool *ws)
{
    *ws = false;
    const int gate = gate_of(q);
    if (gate == GATE_START) {                                             // before the token gate exists: nothing of the service is reached
        char what[sizeof(s_start_what)];
        memcpy(what, s_start_what, sizeof(what));
        what[sizeof(what) - 1] = 0;
        char b[300];
        int p = 0;
        const char *msg = what[0] ? what : "Starting";
        int keep = (int)strlen(msg);                                      // too long for b: cut the text until the string and the tail fit, the JSON stays valid
        for (;;) {
            char cut[sizeof(s_start_what)];
            memcpy(cut, msg, keep);
            cut[keep] = 0;
            p = 0;
            bool ok = json_put(b, sizeof(b), &p, "{\"code\":-1,\"msg\":") && json_put_string(b, sizeof(b), &p, cut)
                      && json_put(b, sizeof(b), &p, ",\"starting\":true,\"more\":false}");
            if (ok || keep == 0) {
                break;
            }
            keep -= keep > 16 ? 16 : keep;
        }
        return respond(out, cap, 503, b, p);
    }
    if (gate == GATE_OFF) {
        return respond_text(out, cap, 503, "The web remote control service is disabled");
    }
    if (gate == GATE_PASSWORD) {                                          // T268 B2: trx64g's answer (FW api/routes.h:324-335), which C64RE reads as "wants its password"
        static const char forbidden[] = "{\"errors\":[\"Forbidden.\"]}";
        return respond(out, cap, 403, forbidden, (int)sizeof(forbidden) - 1);
    }
    if (gate == GATE_TOKEN) {                                             // T192.1 D-G: the token gate comes before every route (S2); T268 B2: `errors` beside `msg`
        const bool is_ws_path = !strcmp(q.path, "/v1/ws") || !strcmp(q.path, "/v1/ui/ws");
        const char *msg = is_ws_path ? "A token is needed: ws://host/v1/ui/ws?t=<token>" : "A token is needed: t=<token>, Authorization: Bearer <token> or X-Trx-Token";
        char b[300];
        int p = 0;
        json_put(b, sizeof(b), &p, "{\"code\":%d,\"msg\":", OPE_ARG);
        json_put_string(b, sizeof(b), &p, msg);
        json_put(b, sizeof(b), &p, ",\"more\":false,\"errors\":[");
        json_put_string(b, sizeof(b), &p, msg);
        json_put(b, sizeof(b), &p, "]}");
        return respond(out, cap, 401, b, p);
    }
    if (rest_uic && !strcmp(q.path, "/")) {
        if (strcmp(q.method, "GET")) {
            return respond_text(out, cap, 405, "GET only");
        }
        char b[260];
        int p = 0;
        json_put(b, sizeof(b), &p, "{\"app\":\"TRX64 core application\",\"hello\":\"/v1/ui/hello\",\"login\":\"POST /v1/ui/grant (the first time), then t=<token>\"}");
        return respond(out, cap, 200, b, p);
    }
    if (q.ws_upgrade && !strcmp(q.method, "GET") && (!strcmp(q.path, "/v1/ws") || (rest_uic && !strcmp(q.path, "/v1/ui/ws")))) {
        char acc[32];
        ws_accept_key(q.ws_key, acc);
        int n = snprintf(out, cap, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n", acc);
        if (n < 0 || n >= cap) {
            return -1;
        }
        *ws = true;
        return n;
    }
    const bool get = !strcmp(q.method, "GET"), post = !strcmp(q.method, "POST");
    if (strncmp(q.path, "/v1/", 4) != 0 && strcmp(q.path, "/v1")) {
        return respond_text(out, cap, 404, "Nothing here: the interface is under /v1/");
    }
    if (!strcmp(q.path, "/v1/version")) {                                  // T268 B2: the Ultimate's REST interface version (FW api/routes.cc:156-169)
        if (!get) {
            return respond_text(out, cap, 405, "GET only");
        }
        static const char ver[] = "{\"version\":\"0.1\",\"errors\":[]}";
        return respond(out, cap, 200, ver, (int)sizeof(ver) - 1);
    }
    if (!strcmp(q.path, "/v1/info")) {
        if (!get) {
            return respond_text(out, cap, 405, "GET only");
        }
        char b[1280];
        int p = 0;
        OpRegistry *reg = ops_of(c);
        json_put(b, sizeof(b), &p, "{\"api\":1,\"core\":");
        json_put_string(b, sizeof(b), &p, c->desc ? c->desc->cor_name : "");
        json_put(b, sizeof(b), &p, ",\"version\":");
        json_put_string(b, sizeof(b), &p, c->core_version);
        json_put(b, sizeof(b), &p, ",\"app\":");                       // T221: the core app and the host gateware, SemVer strings
        json_put_string(b, sizeof(b), &p, APP_VERSION_STRING);
        json_put(b, sizeof(b), &p, ",\"host\":");
        json_put_string(b, sizeof(b), &p, c->host_version);
        json_put(b, sizeof(b), &p, ",\"ops\":%d,\"state\":%d,\"events\":%d", reg->nops(), reg->nstates(), reg->nevents());
        const char *uid = s_hooks.unique_id ? s_hooks.unique_id() : 0;
        if (uid && uid[0]) {
            json_put(b, sizeof(b), &p, ",\"unique_id\":");
            json_put_string(b, sizeof(b), &p, uid);
        }
        if (s_hooks.ident) {                                              // T268 B2: the Ultimate's members (none of them is one of the base's)
            char id[700];
            int n = s_hooks.ident(id, sizeof(id));
            if (n > 0) {
                json_put(b, sizeof(b), &p, ",%s", id);
            }
        }
        json_put(b, sizeof(b), &p, ",\"errors\":[]}");
        return respond(out, cap, 200, b, p);
    }
    if (rest_uic && strncmp(q.path, "/v1/ui/", 7) == 0) {
        int status = 200;
        int n = uic_http(rest_uic, q.method, q.path, q.body, q.body_len, out + BODY_AT, cap - BODY_AT - 1, &status);
        if (n >= 0) {
            return respond_inplace(out, cap, status, n);
        }
        if (n == -1) {
            return respond_text(out, cap, 507, "The answer does not fit");
        }
    }
    if (!strcmp(q.path, "/v1/machine:input")) {                          // T268 B3
        if (!get && !post) {
            return respond_text(out, cap, 405, "GET or POST");
        }
        if (!rest_input) {
            return errors_reply(out, cap, 501, "This build has no REST input");
        }
        int blen = q.body_len;
        const char *body = q.sink ? q.sink->data(&blen) : q.body;
        int status = 200;
        int n = rest_input(post, q.ctype, body, blen, c->menu_open, out + BODY_AT, cap - BODY_AT - 1, &status);
        return n < 0 ? errors_reply(out, cap, 507, "The answer does not fit") : respond_inplace(out, cap, status, n);
    }
    if (!strcmp(q.path, "/v1/apps:run_file") || (!strncmp(q.path, "/v1/apps/", 9) && strlen(q.path) > 13 && !strcmp(q.path + strlen(q.path) - 4, ":run"))) {
        // T268 B7: the runtime service (trxmon on trx64g, an app there) is the core's here: started with the core, never by this route
        if (strcmp(q.method, "PUT")) {
            return respond_text(out, cap, 405, "PUT only");
        }
        const uint16_t port = s_hooks.rpc_port ? s_hooks.rpc_port() : 0;
        return port ? errors_reply(out, cap, 423, "the runtime service runs already (part of the core)") : errors_reply(out, cap, 404, "No such application");
    }
    if (!strcmp(q.path, "/v1/drives")) {
        return get ? list_drives(c, out, cap) : respond_text(out, cap, 405, "GET only");
    }
    if (!strcmp(q.path, "/v1/report")) {
        return get ? respond_report(c, out, cap) : respond_text(out, cap, 405, "GET only");
    }
    if (!strcmp(q.path, "/v1/ops")) {
        return get ? list_ops(c, q, out, cap) : respond_text(out, cap, 405, "GET only");
    }
    if (!strcmp(q.path, "/v1/state")) {
        return get ? list_states(c, q, out, cap) : respond_text(out, cap, 405, "GET only");
    }
    if (!strcmp(q.path, "/v1/events")) {
        return get ? list_events(c, out, cap) : respond_text(out, cap, 405, "GET only");
    }
    if (!strncmp(q.path, "/v1/ops/", 8)) {
        const char *name = q.path + 8;
        if (get) {
            const OpDef *d = ops_of(c)->find_op(name);
            if (!d) {
                OpResult r;
                svc_fail(&r, OPE_NOT_FOUND, "No operation \"%s\" is registered", name);
                return respond_result(out, cap, r);
            }
            char b[1500];
            int p = 0;
            svc_put_op(b, sizeof(b), &p, *d);
            return respond(out, cap, 200, b, p);
        }
        if (!post) {
            return respond_text(out, cap, 405, "GET describes an operation, POST calls it");
        }
        if (rest_ui_op_destructive && rest_ui_op_ask && rest_ui_op_destructive(name)) {     // D18, D19a: no REST path runs a destructive operation unasked
            char b[300];
            int status = 202;
            rest_ui_op_ask(name, q.query, q.body, q.body_len, b, sizeof(b), &status);
            return respond(out, cap, status, b, (int)strlen(b));
        }
        JsonObj a;
        char why[160];
        OpResult r;
        if (!args_of(q, &a, why, sizeof(why))) {
            svc_fail(&r, OPE_ARG, "%s", why);
            return respond_result(out, cap, r);
        }
        svc_call(c, name, &a, &r);
        return respond_result(out, cap, r);
    }
    if (!strncmp(q.path, "/v1/state/", 10)) {
        if (!get) {
            return respond_text(out, cap, 405, "GET only");
        }
        const StateDef *d = ops_of(c)->find_state(q.path + 10);
        if (!d) {
            return respond_text(out, cap, 404, "No such state value");
        }
        char b[600];
        int p = 0;
        svc_put_state(c, b, sizeof(b), &p, *d);
        return respond(out, cap, 200, b, p);
    }
    // the alias table
    JsonObj a;
    char why[160];
    memset(&a, 0, sizeof(a));
    if (!args_of(q, &a, why, sizeof(why))) {
        OpResult r;
        svc_fail(&r, OPE_ARG, "%s", why);
        return respond_result(out, cap, r);
    }
    const RestAlias *al = match_alias(q.method, q.path, &a);
    if (al) {
        return serve_alias(c, q, &a, al, out, cap);
    }
    if (path_known(q.path)) {
        return respond_text(out, cap, 405, "That path takes another method");
    }
    return respond_text(out, cap, 404, "No such route");
}

// ---- the body path (T268 B1) ----------------------------------------------------------------------------------------------------------
static RestTemp s_temp;
void rest_set_temp(const RestTemp &t)
{
    s_temp = t;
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
        if (!s_temp.create) {
            return 507;
        }
        char nm[HTTP_NAME_MAX + 16];
        if (ext[0]) {
            snprintf(nm, sizeof(nm), "upload.%s", ext);
        } else {
            snprintf(nm, sizeof(nm), "%s", name && name[0] ? name : "upload");
        }
        buf = (char *)NET_ALLOC(4096);
        h = buf ? s_temp.create(nm, p, sizeof(p)) : 0;
        if (!h) {
            p[0] = 0;
            return 507;
        }
        return 0;
    }
    bool flush()
    {
        bool ok = !fill || s_temp.write(h, buf, fill);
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
        ok = s_temp.close(h) && ok;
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
            s_temp.close(h);
            h = 0;
        }
        if (p[0] && s_temp.remove) {
            s_temp.remove(p);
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
    if (!s_temp.create || !s_temp.free_bytes || !s_temp.free_bytes(&room)) {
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

int rest_body_plan(CoreCtx *c, HttpReq *q)
{
    if (gate_of(*q) != GATE_OK) {                                         // refused before any route: the answer needs no body, none is read
        q->skip_body = true;
        return 0;
    }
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
    const bool args_ok = form_into(q->query, seg, why, sizeof(why));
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
