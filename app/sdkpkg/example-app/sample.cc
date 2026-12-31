// The sample application (api.md 2.5): screens (app.toml), a list, a setting, a text screen of 80 columns, one call of the board's interface (api->svc) and one
// action on a file type. It has no code for a particular core: the same file runs in a core's menu and in the host application.
//
// lib_register hands the base the operations and states the screens bind to, and the text grid. app_main runs on a task of the application: it returns at once and
// the application stays loaded while its screens are open; opened from a .txt file it first shows a message about that file.
#include "libapi.h"
#include "libfmt.h"
#include "textgrid.h"

#define VISIBLE extern "C" __attribute__((visibility("default")))

static const LibApi *g_api;

// ---- small text helpers (the SDK's libc has no printf) --------------------------------------------------------------------------------------
static char *put(char *at, char *end, const char *s)
{
    while (*s && at < end - 1) {
        *at++ = *s++;
    }
    *at = 0;
    return at;
}

static char *put_num(char *at, char *end, uint32_t n, uint32_t base)
{
    char d[12];
    int i = 11;
    d[i] = 0;
    do {
        d[--i] = "0123456789ABCDEF"[n % base];
        n /= base;
    } while (n);
    return put(at, end, d + i);
}

// ---- the list and the setting -----------------------------------------------------------------------------------------------------------------
static int g_reverse;

// One row a line: value, label and a second column, separated by TAB (6.19.2).
static const char *entries(CoreCtx *)
{
    return g_reverse ? "c\tThird entry\t3 KB\nb\tSecond entry\t2 KB\na\tFirst entry\t1 KB" : "a\tFirst entry\t1 KB\nb\tSecond entry\t2 KB\nc\tThird entry\t3 KB";
}

static int pick(CoreCtx *, const OpArgs &a, OpOut &o)
{
    char *end = o.msg + o.msglen;
    put(put(put(o.msg, end, "Entry "), end, a.s(1)), end, " taken.");
    return OPE_OK;
}

static const char *order(CoreCtx *) { return g_reverse ? "Last to first" : "First to last"; }

static int next_order(CoreCtx *, const OpArgs &, OpOut &o)
{
    g_reverse = !g_reverse;                             // kept while the application is open
    o.msg[0] = 0;
    return OPE_OK;
}

// ---- the board's interface --------------------------------------------------------------------------------------------------------------------
static char g_board[48] = "not asked yet";
static char g_answer[2048];
static SvcJobH *g_job;

// GET /v1/info answers in a core and in the host; its member "version" is shown. The call waits for the answer, so it is made from a job, never from an operation.
static int ask_job(SvcJobH *, void *)
{
    char *end = g_board + sizeof(g_board);
    int status = 0;
    int n = g_api->svc->request("GET", "/v1/info", 0, g_answer, sizeof(g_answer), &status);
    if (n < 0 || status != 200) {
        put_num(put(g_board, end, "no answer, code "), end, n < 0 ? (uint32_t)-n : (uint32_t)status, 10);
        return 1;
    }
    static const char key[] = "\"version\":\"";
    const char *v = g_answer;
    while (*v && strncmp(v, key, sizeof(key) - 1)) {
        v++;
    }
    if (!*v) {
        put(g_board, end, "the answer names no version");
        return 1;
    }
    char ver[32];
    int i = 0;
    for (v += sizeof(key) - 1; *v && *v != '"' && i < (int)sizeof(ver) - 1; v++) {
        ver[i++] = *v;
    }
    ver[i] = 0;
    put(g_board, end, ver);
    return 0;
}

static const char *board(CoreCtx *) { return g_board; }

static int ask(CoreCtx *, const OpArgs &, OpOut &o)
{
    char *end = o.msg + o.msglen;
    o.msg[0] = 0;
    if (g_job && g_api->job->running(g_job)) {
        put(o.msg, end, "Still asking.");
        return OPE_BUSY;
    }
    if (g_job) {
        g_api->job->join(g_job);                        // the handle of the finished job goes back
    }
    g_job = g_api->job->start(ask_job, 0, 0);
    if (!g_job) {
        put(o.msg, end, "No job is free.");
        return OPE_BUSY;
    }
    return OPE_OK;
}

// ---- the text screen (textgrid.h) -------------------------------------------------------------------------------------------------------------
enum { COLS = 80, ROWS = 25, KEPT = 19, LINE = 76 };
// The key codes the screen reads (api.md 9.6.8): printable keys are their ASCII.
enum { K_DEL = 0x08, K_TAB = 0x09, K_RETURN = 0x0D, K_STOP = 0x11, K_DOWN = 0x12, K_HOME = 0x13, K_ESC = 0x1B, K_RIGHT = 0x1D, K_UP = 0x91, K_LEFT = 0x9D, K_CTRL = 0x1F8 };

static char g_kept[KEPT][COLS + 1];                     // the lines RETURN has kept, the newest last
static char g_line[LINE + 1];                           // the line being typed
static char g_prompt[COLS + 1];
static char g_last[COLS + 1];
static int g_len, g_cur;
static uint32_t g_rev = 1;

static const struct { int key; const char *name; } g_names[] = { { K_STOP, "RUN/STOP" }, { K_CTRL, "CTRL" }, { K_TAB, "TAB" }, { K_RETURN, "RETURN" }, { K_DEL, "DEL" },
    { K_ESC, "ESC" }, { K_HOME, "CLR/HOME" }, { K_UP, "UP" }, { K_DOWN, "DOWN" }, { K_LEFT, "LEFT" }, { K_RIGHT, "RIGHT" }, { ' ', "SPACE" } };

static void name_key(int k)
{
    char *end = g_last + sizeof(g_last);
    char *at = put(g_last, end, "Last key: ");
    for (unsigned i = 0; i < sizeof(g_names) / sizeof(g_names[0]); i++) {
        if (g_names[i].key == k) {
            put(at, end, g_names[i].name);
            return;
        }
    }
    if (k > ' ' && k < 0x7F) {
        char c[2] = { (char)k, 0 };
        put(at, end, c);
    } else {
        put_num(put(at, end, "code 0x"), end, (uint32_t)k, 16);
    }
}

static int key(CoreCtx *, const OpArgs &a, OpOut &o)
{
    const int k = a.i(0);
    o.msg[0] = 0;
    name_key(k);
    if (k >= ' ' && k < 0x7F) {
        if (g_len < LINE) {
            memmove(g_line + g_cur + 1, g_line + g_cur, g_len - g_cur + 1);
            g_line[g_cur++] = (char)k;
            g_len++;
        }
    } else if (k == K_DEL && g_cur) {
        memmove(g_line + g_cur - 1, g_line + g_cur, g_len - g_cur + 1);
        g_cur--;
        g_len--;
    } else if (k == K_LEFT && g_cur) {
        g_cur--;
    } else if (k == K_RIGHT && g_cur < g_len) {
        g_cur++;
    } else if (k == K_HOME) {
        g_cur = 0;
    } else if (k == K_RETURN) {
        memmove(g_kept[0], g_kept[1], sizeof(g_kept) - sizeof(g_kept[0]));
        strcpy(g_kept[KEPT - 1], g_line);
        g_line[0] = 0;
        g_len = g_cur = 0;
    }
    g_rev++;
    return OPE_OK;
}

static void render(void) { put(put(g_prompt, g_prompt + sizeof(g_prompt), "> "), g_prompt + sizeof(g_prompt), g_line); }
static int cols(void) { return COLS; }
static int rows(void) { return ROWS; }

static const char *line(int r)
{
    if (r == 0) {
        return "Sample text screen: type a line, RETURN keeps it";
    }
    if (r >= 2 && r < 2 + KEPT) {
        return g_kept[r - 2];
    }
    if (r == 2 + KEPT) {
        return g_prompt;
    }
    if (r == ROWS - 2) {
        return g_last;
    }
    if (r == ROWS - 1) {
        return "C= and left arrow, or F10, closes";
    }
    return "";
}

static int attr(int r) { return r == 0 ? TG_STATUS : r == 2 + KEPT ? TG_PROMPT : r >= ROWS - 2 ? TG_HINT : TG_NORMAL; }
static int blank_rows(void) { return 0; }
static void cursor(int *x, int *y) { *x = 2 + g_cur; *y = 2 + KEPT; }
static uint32_t sig(void) { return g_rev; }

static const TextGrid g_grid = { sizeof(TextGrid), render, cols, rows, line, attr, blank_rows, cursor, sig, 0, 0 };

// ---- the entries --------------------------------------------------------------------------------------------------------------------------------
static const ArgSpec pick_args[] = { ARG_INT("index", 0, 999), ARG_STRING("answer", 64) };
static const ArgSpec key_args[] = { ARG_INT("key", 0, 0xFFFF) };
static const LibOpDecl g_ops[] = { { "sample.pick", pick_args, 2, pick }, { "sample.next_order", 0, 0, next_order }, { "sample.ask", 0, 0, ask },
    { "sample.key", key_args, 1, key } };
static const LibStateDecl g_states[] = { { "sample.entries", entries }, { "sample.order", order }, { "sample.board", board } };
static const LibExportDecl g_exports[] = { { "textgrid", 1, &g_grid, sizeof(g_grid) } };

VISIBLE int lib_register(const LibApi *api, LibRecord *out)
{
    if (api->abi_major != U2A_ABI_MAJOR) {
        return 1;
    }
    g_api = api;
    out->ops = g_ops;
    out->nops = sizeof(g_ops) / sizeof(g_ops[0]);
    out->states = g_states;
    out->nstates = sizeof(g_states) / sizeof(g_states[0]);
    out->export_list = g_exports;                       // the text screen's grid (9.6.5)
    out->nexport_list = 1;
    put(g_last, g_last + sizeof(g_last), "Last key: none");
    return 0;
}

VISIBLE int app_main(const LibApi *api, AppCtx *ctx)
{
    g_api = api;
    if (!strcmp(ctx->action, "show") && ctx->file[0] && api->dlg) {
        static char text[520];
        char *end = text + sizeof(text), *at = put(text, end, ctx->file);
        uint64_t size = 0;
        bool dir = false;
        if (api->fs->stat(ctx->file, &size, &dir)) {
            put(put_num(put(at, end, "\n"), end, (uint32_t)size, 10), end, " bytes");
        } else {
            put(at, end, "\ncannot be read");
        }
        api->dlg->message("Sample", text);
    }
    return 0;                                           // the screens stay until the person closes them (2.2.7)
}
