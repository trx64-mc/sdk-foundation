// The terminal of the board on the computer: the session and the drawing of apps/terminal/src, with a TermPort that asks the mock board of trx64-mc/terminal over HTTP.
//   test_terminal unit                       the parts without a board, lines against a board of canned answers, and the snprintf of src/tlibc.c against the computer's
//   test_terminal script <file>              the lines of the file typed key by key; prints the log (127.0.0.1:8064, `cargo run --example mock_board` there)
//   test_terminal screen <rows> <file>       the same, and prints the screen
#include "term.h"
#include "tjson.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <string>

extern "C" int t_snprintf(char *o, size_t cap, const char *f, ...);

static uint32_t g_ms = 1;
static const char *g_answer;               // what "the person at the board" says to the next question
static bool g_offline, g_closed;

static int http(const char *method, const char *path, const char *body, std::string &out)
{
    const int s = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons(8064);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (connect(s, (sockaddr *)&a, sizeof(a))) {
        close(s);
        return 0;
    }
    std::string q = std::string(method) + " " + path + " HTTP/1.1\r\nHost: board\r\nAuthorization: Bearer trx_0123456789abcdef\r\nContent-Length: " + std::to_string(body ? strlen(body) : 0) +
                    "\r\nConnection: close\r\n\r\n" + (body ? body : "");
    send(s, q.data(), q.size(), 0);
    std::string r;
    char b[4096];
    for (ssize_t n; (n = recv(s, b, sizeof(b), 0)) > 0;) r.append(b, (size_t)n);
    close(s);
    const size_t at = r.find("\r\n\r\n");
    if (at == std::string::npos) return 0;
    out = r.substr(at + 4);
    return atoi(r.c_str() + 9);
}

// a board of canned answers, in place of the mock board (unit)
static std::string (*g_fake)(const std::string &method, const std::string &path, const std::string &body, int *status);

static int p_request(void *, const char *method, const char *address, const char *body, char *out, int cap, int *status)
{
    if (g_offline) return -1;
    std::string r;
    *status = g_fake ? 0 : http(method, address, body, r);
    if (g_fake) {
        *status = 200;
        r = g_fake(method, address, body ? body : "", status);
    }
    if (!*status) return -1;
    if ((int)r.size() >= cap) return -4;
    memcpy(out, r.c_str(), r.size() + 1);
    return (int)r.size();
}
static std::string g_event;                // the base's `closed`, after the person answered
static int p_event(void *, char *out, int cap)
{
    const int n = (int)g_event.size();
    if (!n || n >= cap) return 0;
    memcpy(out, g_event.c_str(), (size_t)n + 1);
    g_event.clear();
    return n;
}
static uint32_t p_ms(void *) { return g_ms; }
static void p_sleep(void *, uint32_t ms)
{
    g_ms += ms;
    if (g_ms > 3000000) { printf("the script waits for a question nobody answers\n"); exit(1); }
    if (!g_fake) usleep(20000);
    if (g_answer) {                                        // the base's popup: the person answers there
        std::string r;
        http("GET", "/v1/ui/state", 0, r);
        const size_t at = r.find("\"q\":\"");
        if (at != std::string::npos) {
            const std::string id = r.substr(at + 5, r.find('"', at + 5) - at - 5);
            const std::string b = "{\"q\":\"" + id + "\",\"choice\":\"" + g_answer + "\"}";
            std::string o;
            http("POST", "/v1/ui/intent", b.c_str(), o);
            g_event = "{\"t\":\"closed\",\"rev\":1,\"q\":\"" + id + "\",\"by\":\"screen\",\"choice\":\"" + g_answer + "\"}";
            g_answer = 0;
        }
    }
}
static void p_lock(void *) {}
static void p_unlock(void *) {}
static bool p_stop(void *) { return false; }
static void *p_alloc(void *, uint32_t n);
static void p_release(void *, void *p);
static void p_close(void *) { g_closed = true; }

static size_t g_mem, g_peak;
static void *p_alloc(void *, uint32_t n)
{
    size_t *p = (size_t *)malloc(n + 16);
    p[0] = n;
    g_mem += n;
    if (g_mem > g_peak) g_peak = g_mem;
    return p + 2;
}
static void p_release(void *, void *v)
{
    size_t *p = (size_t *)v - 2;
    g_mem -= p[0];
    free(p);
}

static const TermPort PORT = { 0, p_request, p_event, p_ms, p_sleep, p_lock, p_unlock, p_stop, p_alloc, p_release, p_close };

static void type(Term *t, const char *s)
{
    for (; *s; s++) term_key(t, (unsigned char)*s);
}
static std::string screen(Term *t)
{
    term_render(t);
    std::string o;
    for (int r = 0; r < term_rows(t); r++) o += std::string(term_line(t, r)) + "\n";
    return o;
}
static std::string log_of(Term *t)
{
    static char b[64 * 1024];
    term_log_text(t, b, sizeof(b));
    return b;
}
static std::string command_row(Term *t)
{
    term_render(t);
    return term_line(t, term_rows(t) - 2);
}

static int g_fail;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); g_fail++; } } while (0)

struct Fake {
    int posts, states, fail_state, files;
    bool press_stop, running, cancelled;
    std::string jobs, after;                   // "jobs" of the state; `after`: what it is from the third state behind an operation on
} F;
static Term *g_term;

static std::string job(int n, const char *phase, const char *text)
{
    return "{\"id\":\"j" + std::to_string(n) + "\",\"title\":\"t\",\"phase\":\"" + phase + "\",\"cancelable\":true,\"result\":{\"ok\":true,\"text\":\"" + text + "\"}}";
}

static bool in(const std::string &s, const char *w);
static std::string fake(const std::string &m, const std::string &p, const std::string &, int *status)
{
    if (p == "/v1/ui/hello") return "{\"app\":\"host\",\"name\":\"Host\",\"version\":\"1\"}";
    if (p == "/v1/ops") return "{\"ops\":[{\"name\":\"files.delete\",\"title\":\"Delete\",\"word\":\"!delete\",\"asks\":true,\"args\":[{\"name\":\"path\",\"type\":\"path\"}]},"
                              "{\"name\":\"wifi.join\",\"title\":\"Join\",\"word\":\"/join\",\"args\":[{\"name\":\"ssid\",\"type\":\"string\"},{\"name\":\"key\",\"type\":\"string\",\"optional\":true}]},"
                              "{\"name\":\"settings.set\",\"title\":\"Set\",\"word\":\"/set\",\"args\":[{\"name\":\"name\",\"type\":\"string\"},{\"name\":\"value\",\"type\":\"string\"}]}]}";
    if (p == "/v1/list/settings") return "{\"items\":[]}";
    if (p == "/v1/list/cores") return "{\"items\":[{\"id\":\"demo@0\",\"name\":\"Demo\",\"mark\":\"skipped\",\"version\":\"1.1.0\",\"installed\":\"1.0.0\",\"before\":\"1.0.5\",\"skipped\":\"1.1.0\",\"medium\":\"SD\"},"
                                             "{\"id\":\"new@0\",\"name\":\"New\",\"mark\":\"\",\"version\":\"0.1.0\",\"installed\":\"\",\"before\":\"\",\"skipped\":\"\",\"medium\":\"\"}]}";
    if (p == "/v1/list/panels") {                             // four panels beside JOB: each is narrow
        return "{\"items\":[{\"title\":\"NETWORK\",\"rows\":[{\"label\":\"Address\",\"value\":\"203.113.100.189\"},{\"label\":\"Name\",\"value\":\"a name that is far too long\"},"
               "{\"label\":\"Up\",\"value\":\"yes\"}]},{\"title\":\"B\",\"rows\":[]},{\"title\":\"C\",\"rows\":[]}]}";
    }
    if (p == "/v1/list/media") return "{\"items\":[{\"name\":\"USB0\"}]}";
    if (p.compare(0, 15, "/v1/list/files?") == 0 && F.files == 0) return in(p, "Files") ? "{\"items\":[]}" : "{\"items\":[{\"name\":\"Files\",\"dir\":true}]}";
    if (p.compare(0, 15, "/v1/list/files?") == 0) {
        const size_t at = p.find("from=");
        const int from = at == std::string::npos ? 0 : atoi(p.c_str() + at + 5);
        std::string o = "{\"items\":[";
        int i = from;
        for (; i < F.files && i < from + 256; i++) o += std::string(i == from ? "" : ",") + "{\"name\":\"f" + std::to_string(i) + ".x\"}";
        return o + "]" + (i < F.files ? ",\"next\":" + std::to_string(i) : std::string()) + "}";
    }
    if (p == "/v1/ui/state") {
        if (F.fail_state) {
            F.fail_state--;
            *status = 503;
            return "{}";
        }
        if (F.posts && F.press_stop) {                        // RUN/STOP at the board while the job runs
            F.press_stop = false;
            term_key(g_term, TK_STOP);
        }
        if (F.posts && !F.after.empty() && ++F.states > 2) F.jobs = F.after;
        if (F.running) return "{\"jobs\":[" + job(F.posts, F.cancelled ? "cancelled" : "running", "Cancelled.") + "]}";
        return "{\"jobs\":[" + F.jobs + "]}";
    }
    if (p == "/v1/ui/intent") {
        F.cancelled = true;
        return "{\"r\":\"taken\"}";
    }
    if (m == "POST") {
        F.posts++;
        *status = 202;
        return "{}";
    }
    *status = 404;
    return "{}";
}

// one line against the canned board, on a terminal that is connected; the log
static std::string run_fake(const char *line, const Fake &f)
{
    F = Fake();
    Term *t = g_term = term_new(&PORT, 40);
    term_step(t);
    F = f;
    term_key(t, TK_CLEAR);
    type(t, line);
    term_key(t, TK_RETURN);
    term_step(t);
    const std::string o = log_of(t);
    term_key(t, TK_UP);                                       // what the history gives back
    const std::string back = command_row(t);
    term_free(t);
    return o + "[up] " + back;
}
static bool in(const std::string &s, const char *w) { return s.find(w) != std::string::npos; }

static void lines()
{
    g_fake = fake;
    Fake f = Fake();
    // H2: slots used again, the newest job is not the last of the list: an old one is never taken for the new one
    f.jobs = job(7, "done", "old seven") + "," + job(3, "done", "old three");
    f.after = job(7, "done", "old seven") + "," + job(8, "done", "the new one");
    std::string o = run_fake("!delete /d/a", f);
    CHECK(F.posts == 1 && in(o, "the new one") && !in(o, "old seven"));
    f.after = "";
    f.fail_state = 1;                                          // no state from before: nothing is sent
    o = run_fake("!delete /d/a", f);
    CHECK(F.posts == 0 && in(o, "Nothing was sent") && !in(o, "old seven"));
    // M1: RUN/STOP ends the whole line, not only the job of one file
    f = Fake();
    f.files = 3;
    f.running = f.press_stop = true;
    o = run_fake("!delete /d/*", f);
    CHECK(F.posts == 1 && F.cancelled && in(o, "Stopped. 2 of 3 files were not started."));
    o = run_fake("/list cores", Fake());                                                // T412 D5: the version before and the skipped one
    CHECK(in(o, "(installed 1.0.0)  (before 1.0.5)") && in(o, "(skipped 1.1.0)  SD") && in(o, "0.1.0") && !in(o, "(before )") && !in(o, "(skipped )"));
    // M2: an unquoted password with a blank is in no sentence
    o = run_fake("/join home my secretword", Fake());
    CHECK(F.posts == 0 && in(o, "The words do not fit") && !in(o, "secretword"));
    // M3: a setting the board does not list: its value is masked, and the line is in no history
    o = run_fake("/set web.hidden hunter2", Fake());
    CHECK(F.posts == 0 && !in(o, "hunter2") && in(o, "****"));
    // M5: a list that is cut says so, and nothing is deleted over it
    f = Fake();
    f.files = 1100;
    o = run_fake("!delete /d/*", f);
    CHECK(F.posts == 0 && in(o, "Only the first 1024 entries. Nothing was done."));
    o = run_fake("!ls /d", f);
    CHECK(in(o, "f1023.x") && !in(o, "f1024.x") && in(o, "Only the first 1024 entries."));
    CHECK(g_mem == 0);
    // N2: an address is whole in a narrow panel (the value alone), a value that is still too long ends in "..."
    F = Fake();
    Term *t = g_term = term_new(&PORT, 40);
    term_step(t);
    std::string s = screen(t);
    CHECK(in(s, "203.113.100.189") && in(s, "Up ") && in(s, "...") && !in(s, "far too long"));
    // N4: /help is shown from its first line, on a screen it does not fit
    term_free(t);
    t = g_term = term_new(&PORT, 24);
    term_step(t);
    type(t, "/help");
    term_key(t, TK_RETURN);
    term_step(t);
    s = screen(t);
    CHECK(in(s, "Commands. CTRL or TAB completes;") && in(s, "lines below"));
    // N7: !cd takes the names as the listing spells them
    type(t, "!cd /usb0/files");
    term_key(t, TK_RETURN);
    term_step(t);
    CHECK(in(command_row(t), "host:/USB0/Files> "));
    term_free(t);
    // N12: a job the person cancelled is a hint
    F = Fake();
    t = g_term = term_new(&PORT, 40);
    term_step(t);
    F.running = F.cancelled = true;
    type(t, "!delete /d/a");
    term_key(t, TK_RETURN);
    term_step(t);
    s = screen(t);
    int row = -1;
    for (int r = 0; r < term_rows(t); r++) if (strstr(term_line(t, r), "| Cancelled.")) row = r;
    CHECK(row >= 0 && term_attr(t, row) == TA_HINT);
    term_free(t);
    CHECK(g_mem == 0);
    g_fake = 0;
}

static void unit()
{
    // the formats of termcmd.c and term.cc, against the computer's snprintf
    char a[128], b[128];
#define SAME(...) do { const int x = t_snprintf(a, sizeof(a), __VA_ARGS__), y = snprintf(b, sizeof(b), __VA_ARGS__); if (x != y || strcmp(a, b)) { printf("FAIL snprintf line %d: '%s' %d, not '%s' %d\n", __LINE__, a, x, b, y); g_fail++; } } while (0)
    SAME("%s:%s> ", "host", "/USB0");
    SAME("%.40s|%.*s|%-14s|%-6.2s|%6s|", "abc", 2, "xyz", "entry", "abc", "r");
    SAME("%-*s|", 9, "ab");
    SAME("%d %d %d %u", 0, -1, 2147483647, 4000000000u);
    SAME("%04x %02X %c\\u%04x", 0x3f, 0xab, 'z', 7);
    SAME("%3d%% %lu %5d", 7, 12ul, -42);
    CHECK(t_snprintf(a, 4, "%s", "abcdef") == 6 && !strcmp(a, "abc"));

    char js[] = "{\"a\":[1,-2,{\"b\":\"x\\n\\u00e4\\\"\"}],\"c\":true,\"d\":null,\"e\":1.5}";
    J n[32];
    const J *v = json_parse(js, n, 32);
    CHECK(v && json_first(v, "a") && json_first(v, "a")->num == 1 && json_first(v, "a")->next->num == -2);
    CHECK(v && !strcmp(json_str(json_first(v, "a")->next->next, "b"), "x\n\xc3\xa4\"") && json_true(v, "c") && json_num(v, "e") == 1);
    char bad[] = "{\"a\":";
    CHECK(!json_parse(bad, n, 32));
    // json_count is enough nodes, also with empty and full objects and arrays in one another
    static const char *const SHAPES[] = { "{}", "[]", "1", "\"x,[{\"", "[1]", "[[],[],[]]", "{\"a\":[],\"b\":{},\"c\":[{},[],[[[]]]],\"d\":[1,2,3]}", "[{\"a\":1,\"b\":[2,3]},{\"a\":4,\"b\":{}}]" };
    for (unsigned i = 0; i < sizeof(SHAPES) / sizeof(SHAPES[0]); i++) {
        char s[100];
        strcpy(s, SHAPES[i]);
        const int max = json_count(s);
        CHECK(max <= 64);
        J some[64];
        CHECK(json_parse(s, some, max));
    }

    // no board: the screen and the command line
    g_offline = true;
    static const int ROWS[] = { 40, 36 };
    for (int i = 0; i < 2; i++) {
        Term *t = term_new(&PORT, ROWS[i]);
        term_step(t);
        const std::string s = screen(t);
        CHECK(term_rows(t) == ROWS[i]);
        CHECK(s.find("+ JOB ") != std::string::npos && s.find("connecting") != std::string::npos);
        type(t, "one two");
        CHECK(command_row(t).find("> one two") != std::string::npos);
        term_key(t, TK_LEFT);
        term_key(t, TK_DEL);                     // "one to"
        term_key(t, TK_HOME);
        term_key(t, TK_DELETE);
        type(t, "O");
        CHECK(command_row(t).find("> One to ") != std::string::npos);
        int x, y;
        term_cursor(t, &x, &y);
        CHECK(y == ROWS[i] - 2 && x == 5);
        term_key(t, TK_STOP);                    // empties the line, never closes
        term_key(t, TK_STOP);
        CHECK(!g_closed && command_row(t).find("One") == std::string::npos);
        std::string longline(200, 'a');
        type(t, (longline + "END").c_str());
        CHECK(command_row(t).find("END") != std::string::npos);
        term_key(t, TK_LARROW);                  // on a line that is not empty: nothing
        CHECK(!g_closed);
        term_key(t, TK_ESC);
        term_key(t, TK_LARROW);
        CHECK(g_closed);
        g_closed = false;
        type(t, "/exit");
        term_key(t, TK_RETURN);
        CHECK(g_closed);
        g_closed = false;
        term_free(t);
        CHECK(g_mem == 0);
    }
    // before "Connected" no password can be read on the command line
    Term *t = term_new(&PORT, 40);
    type(t, "/join home pw123");
    CHECK(command_row(t).find("> /join ****") != std::string::npos && command_row(t).find("pw123") == std::string::npos);
    term_free(t);
    g_offline = false;
    lines();
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "unit")) {
        unit();
        printf(g_fail ? "%d FAILED\n" : "unit: ok\n", g_fail);
        return g_fail != 0;
    }
    const bool shot = argc > 3 && !strcmp(argv[1], "screen");
    Term *t = term_new(&PORT, shot ? atoi(argv[2]) : 40);
    term_step(t);
    FILE *f = fopen(argv[argc - 1], "r");
    if (!f) return 2;
    char line[600];
    // "text" typed and run; "?yes line": the person at the board answers yes; "~keys line": typed, then CTRL, then shown
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = 0;
        char *s = line;
        if (*s == '?') {
            g_answer = !strncmp(s, "?yes ", 5) ? "yes" : "no";
            s = strchr(s, ' ') + 1;
        }
        if (*s == '~') {
            type(t, s + 1);
            term_key(t, TK_CTRL);
            term_step(t);
            printf("[CTRL] %s\n", command_row(t).c_str());
            term_key(t, TK_ESC);
            continue;
        }
        type(t, s);
        term_key(t, TK_RETURN);
        term_step(t);
        g_ms += 2000;
        if (g_closed) break;
    }
    fclose(f);
    term_step(t);
    if (shot) fputs(screen(t).c_str(), stdout);
    else fputs(log_of(t).c_str(), stdout);
    printf("[memory: %zu bytes now, %zu peak]\n", g_mem, g_peak);
    term_free(t);
    return 0;
}
