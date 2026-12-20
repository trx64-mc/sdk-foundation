// T268 B1 (TRX64-Ultimate U24 §5): the body path of the request reader (httpreq.cc). The plan the application gives decides where a body goes; the bench feeds
// each request split at every byte position (a socket gives what it has) and checks what reaches the sink: a raw upload, a chunked one, multipart/form-data with
// the file part's name, the caps (413 before the body when Content-Length says so, 413 when a chunked body runs over), a failed write (507, the sink aborted),
// a multipart body without a boundary (415), a refusal that needs no body (skip_body), and the reader without a plan (the host application) as before.
#include <string>
#include <vector>
#include "check.h"
#include "httpreq.h"

struct MemSink : HttpSink {
    std::string name, got;
    int cap = 1 << 20, fail_at = -1, opens = 0, closes = 0, aborts = 0;
    bool freed = false;
    int open(const char *n) { opens++; name = n; return 0; }
    int write(const char *d, int n)
    {
        if (fail_at >= 0 && (int)got.size() + n > fail_at) return 507;
        if ((int)got.size() + n > cap) return 413;
        got.append(d, n);
        return 0;
    }
    int close() { closes++; return 0; }
    void abort() { aborts++; }
    void free_self() { freed = true; }
};

static MemSink *g_sink;
static int g_refuse;
static bool g_skip;
static int plan(void *, HttpReq *q)
{
    if (g_refuse) {
        q->bad_why = "refused by the plan";
        return g_refuse;
    }
    if (g_skip) {
        q->skip_body = true;
        return 0;
    }
    q->sink = g_sink;
    return 0;
}

struct Run {
    int state, status, opens, closes, aborts;
    std::string got, name, inline_body, why;
};

// Feeds `raw` in two pieces split at `at` (and the second piece byte by byte when `bytes`), then releases the request.
static Run feed(const std::string &raw, size_t at, bool with_plan, bool bytes = false, int cap = 1 << 20, int fail_at = -1)
{
    MemSink s;
    s.cap = cap;
    s.fail_at = fail_at;
    g_sink = &s;
    HttpReq *q = new HttpReq;
    http_init(q);
    if (with_plan) q->plan = plan;
    size_t i = 0;
    while (i < raw.size() && (q->state == HS_HEAD || q->state == HS_BODY)) {
        size_t piece = i < at ? at - i : (bytes ? 1 : raw.size() - i);
        int used = http_feed(q, raw.data() + i, (int)piece);
        if (used == 0) break;
        i += used;
    }
    Run r;
    r.state = q->state;
    r.status = q->bad_status;
    r.why = q->bad_why ? q->bad_why : "";
    r.inline_body = std::string(q->body, q->body_len);
    bool planned = q->sink == &s;
    http_release(q);
    r.got = s.got; r.name = s.name; r.opens = s.opens; r.closes = s.closes; r.aborts = s.aborts;
    if (planned) CHECK(s.freed);                                         // the sink went back to its maker
    delete q;
    return r;
}

static std::string head(const std::string &extra) { return "POST /v1/up HTTP/1.1\r\nHost: b\r\n" + extra + "\r\n"; }

static std::string chunked(const std::string &body, int piece)
{
    std::string o;
    char h[16];
    for (size_t i = 0; i < body.size(); i += piece) {
        size_t n = std::min<size_t>(piece, body.size() - i);
        snprintf(h, sizeof(h), "%zx", n);
        o += std::string(h) + (i ? "" : ";ext=1") + "\r\n" + body.substr(i, n) + "\r\n";
    }
    return o + "0\r\nX-Trailer: y\r\n\r\n";
}

int main()
{
    std::string file;
    for (int i = 0; i < 3000; i++) file += (char)(i * 7 + (i >> 8));       // every byte value, '\r' and '-' among them
    file += "\r\n--notquite\r\n-";

    // a raw upload: every split, all of it in the sink, named by Content-Disposition
    {
        std::string raw = head("Content-Length: " + std::to_string(file.size()) + "\r\nContent-Disposition: attachment; filename=\"../game.prg\"\r\n") + file;
        bool all = true;
        for (size_t at = 1; at < raw.size(); at += 97) {
            Run r = feed(raw, at, true);
            all &= r.state == HS_READY && r.got == file && r.name == "game.prg" && r.opens == 1 && r.closes == 1 && !r.aborts;
        }
        CHECK(all);
        Run r = feed(raw, 40, true, true);
        CHECK_EQ(r.state, HS_READY); CHECK(r.got == file);
    }
    // chunked: decoded, the extension and the trailer dropped; into the sink and, small, into the inline body
    {
        std::string raw = head("Transfer-Encoding: chunked\r\n") + chunked(file, 1000);
        bool all = true;
        for (size_t at = 1; at < raw.size(); at += 53) {
            Run r = feed(raw, at, true);
            all &= r.state == HS_READY && r.got == file && r.closes == 1;
        }
        CHECK(all);
        Run b = feed(raw, 30, true, true);
        CHECK_EQ(b.state, HS_READY); CHECK(b.got == file);
        g_skip = false;
        HttpReq *q = new HttpReq;                                           // no sink: the plan reads it into `body`
        std::string small = head("Transfer-Encoding: chunked\r\n") + chunked("{\"a\":1}", 3);
        http_init(q);
        q->plan = [](void *, HttpReq *) { return 0; };
        for (size_t i = 0; i < small.size(); i++) http_feed(q, small.data() + i, 1);
        CHECK_EQ(q->state, HS_READY); CHECK_STR(q->body, "{\"a\":1}");
        http_init(q);
        q->plan = [](void *, HttpReq *) { return 0; };
        std::string big = head("Transfer-Encoding: chunked\r\n") + chunked(file, 500);
        http_feed(q, big.data(), (int)big.size());
        CHECK_EQ(q->state, HS_BAD); CHECK_EQ(q->bad_status, 413);          // above HTTP_BODY_MAX while it arrives
        http_init(q);
        q->plan = [](void *, HttpReq *) { return 0; };
        std::string bad = head("Transfer-Encoding: chunked\r\n") + "zz\r\n";
        http_feed(q, bad.data(), (int)bad.size());
        CHECK_EQ(q->state, HS_BAD); CHECK_EQ(q->bad_status, 400);
        delete q;
    }
    // multipart/form-data: the first part is the file, its name the part's; the second part and the epilogue are dropped
    {
        std::string bnd = "----trx64Boundary7MA4YWxk";
        std::string body = "preamble\r\n--" + bnd + "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"disk.d64\"\r\nContent-Type: application/octet-stream\r\n\r\n"
                         + file + "\r\n--" + bnd + "\r\nContent-Disposition: form-data; name=\"x\"\r\n\r\nother\r\n--" + bnd + "--\r\nepilogue";
        std::string raw = head("Content-Type: multipart/form-data; boundary=" + bnd + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n") + body;
        bool all = true;
        for (size_t at = 1; at < raw.size(); at += 41) {
            Run r = feed(raw, at, true);
            all &= r.state == HS_READY && r.got == file && r.name == "disk.d64" && r.opens == 1;
        }
        CHECK(all);
        Run b = feed(raw, 25, true, true);
        CHECK_EQ(b.state, HS_READY); CHECK(b.got == file); CHECK_STR(b.name.c_str(), "disk.d64");
        // the same chunked
        std::string rawc = head("Content-Type: multipart/form-data; boundary=\"" + bnd + "\"\r\nTransfer-Encoding: chunked\r\n") + chunked(body, 777);
        Run c = feed(rawc, 60, true, true);
        CHECK_EQ(c.state, HS_READY); CHECK(c.got == file); CHECK_STR(c.name.c_str(), "disk.d64");
        // without its closing boundary: 400, the sink aborted
        std::string cut = body.substr(0, body.find("--" + bnd + "--"));
        Run d = feed(head("Content-Type: multipart/form-data; boundary=" + bnd + "\r\nContent-Length: " + std::to_string(cut.size()) + "\r\n") + cut, 50, true);
        CHECK_EQ(d.state, HS_BAD); CHECK_EQ(d.status, 400); CHECK_EQ(d.aborts, 1);
        // multipart without a boundary: 415
        Run e = feed(head("Content-Type: multipart/form-data\r\nContent-Length: 4\r\n") + "abcd", 10, true);
        CHECK_EQ(e.state, HS_BAD); CHECK_EQ(e.status, 415);
    }
    // the caps and the failures
    {
        std::string raw = head("Content-Length: " + std::to_string(file.size()) + "\r\n") + file;
        Run a = feed(raw, 50, true, false, 1000);                           // the sink's cap
        CHECK_EQ(a.state, HS_BAD); CHECK_EQ(a.status, 413); CHECK_EQ(a.aborts, 1);
        Run b = feed(raw, 50, true, false, 1 << 20, 2000);                  // the write fails (the volume is full)
        CHECK_EQ(b.state, HS_BAD); CHECK_EQ(b.status, 507); CHECK_EQ(b.aborts, 1);
        g_refuse = 413;                                                     // the plan refuses before a byte of the body is read
        Run c = feed(raw, (size_t)raw.size(), true);
        CHECK_EQ(c.state, HS_BAD); CHECK_EQ(c.status, 413); CHECK_STR(c.why.c_str(), "refused by the plan");
        g_refuse = 0;
        g_skip = true;                                                      // a refusal that needs no body: ready after the head
        Run d = feed(raw, 10, true);
        CHECK_EQ(d.state, HS_READY); CHECK(d.got.empty()); CHECK(d.inline_body.empty());
        g_skip = false;
    }
    // no plan (the host application): as before T268 - the inline body, above HTTP_BODY_MAX 413, chunked 501
    {
        Run a = feed(head("Content-Length: 5\r\n") + "hello", 3, false);
        CHECK_EQ(a.state, HS_READY); CHECK_STR(a.inline_body.c_str(), "hello");
        Run b = feed(head("Content-Length: 99999\r\n"), 3, false);
        CHECK_EQ(b.state, HS_BAD); CHECK_EQ(b.status, 413);
        Run c = feed(head("Transfer-Encoding: chunked\r\n") + "5\r\nhello\r\n0\r\n\r\n", 3, false);
        CHECK_EQ(c.state, HS_BAD); CHECK_EQ(c.status, 501);
        Run d = feed(head("Transfer-Encoding: gzip\r\n"), 3, true);
        CHECK_EQ(d.state, HS_BAD); CHECK_EQ(d.status, 501);
    }
    // the file name is the parameter `filename`, not a name that ends in it (review LOW 4)
    {
        Run a = feed(head("Content-Length: 2\r\nContent-Disposition: attachment; xfilename=\"evil.prg\"\r\n") + "ab", 3, true);
        CHECK_EQ(a.state, HS_READY); CHECK(a.name.empty());
        Run b = feed(head("Content-Length: 2\r\nContent-Disposition: attachment; xfilename=\"evil.prg\"; filename=\"good.prg\"\r\n") + "ab", 3, true);
        CHECK_STR(b.name.c_str(), "good.prg");
        Run c = feed(head("Content-Length: 2\r\nContent-Disposition: filename=first.prg\r\n") + "ab", 3, true);
        CHECK_STR(c.name.c_str(), "first.prg");
    }
    // the read's average rate (review MEDIUM 2): HTTP_READ_GRACE_MS, then HTTP_READ_MIN_BPS of the body taken so far; a request read in full is never overdue
    {
        HttpReq *q = new HttpReq;
        http_init(q);
        q->plan = plan;
        MemSink s;
        s.cap = 1 << 22;
        g_sink = &s;
        CHECK(!http_read_overdue(q, HTTP_READ_GRACE_MS));                   // the head, within the grace
        CHECK(http_read_overdue(q, HTTP_READ_GRACE_MS + 1));                // a head that trickles past it
        std::string h = head("Content-Length: 2000000\r\n");
        http_feed(q, h.data(), (int)h.size());
        CHECK_EQ(q->state, HS_BODY);
        CHECK(http_read_overdue(q, 40000));                                 // nothing of the body after 40 s (a byte every 4 s would be 10)
        std::string part(1 << 20, 'x');
        http_feed(q, part.data(), (int)part.size());                        // 1 MiB: 128 s more at 8 KB/s
        CHECK(!http_read_overdue(q, HTTP_READ_GRACE_MS + 128000));
        CHECK(http_read_overdue(q, HTTP_READ_GRACE_MS + 128001));
        std::string rest2(2000000 - (1 << 20), 'y');
        http_feed(q, rest2.data(), (int)rest2.size());
        CHECK_EQ(q->state, HS_READY);
        CHECK(!http_read_overdue(q, 10000000));                             // read in full: the transport serves it
        http_release(q);
        delete q;
    }
    DONE("test_httpbody");
}
