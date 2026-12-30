// T389 S13 (and C26): while a core runs, a file goes up and comes down again with the same contents; a cut upload leaves no half file under the right name. The requests go
// through the request reader as the transport feeds it, the files are a RAM disk.
#include <string>
#include "check.h"
#include "cores.h"
#include "fakes.h"
#include "test_core.h"
#include "rest.h"
#include "webcore.h"

const CoreDesc *const core_table[] = { &testcore::desc, 0 };

static FakeFs fs;
static FakeIo io;
static CoreCtx c;

static int plan(void *, HttpReq *q)
{
    const int n = webcore_body_plan(q);
    return n != -1 ? n : 0;
}

static void feed(HttpReq *q, const std::string &raw)
{
    if (q->sink) {
        q->sink->free_self();                  // as the transport does when a request is answered: the upload's slot is free again
    }
    http_init(q);
    q->plan = plan;
    for (size_t i = 0; i < raw.size() && (q->state == HS_HEAD || q->state == HS_BODY); ) {
        const int n = http_feed(q, raw.data() + i, (int)(raw.size() - i < 700 ? raw.size() - i : 700));
        if (n <= 0) break;
        i += n;
    }
}

static std::string answer(const HttpReq &q)
{
    static char out[4096];
    const int n = webcore_serve(q, out, sizeof(out));
    CHECK(n > 0);
    return n > 0 ? std::string(out, n) : "";
}

static std::string put_head(const std::string &path, size_t len)
{
    return "PUT /v1/web/fs/file?path=" + path + " HTTP/1.1\r\nHost: 192.0.2.7\r\nContent-Length: " + std::to_string(len) + "\r\n\r\n";
}

int main()
{
    memset(&c, 0, sizeof(c));
    c.desc = &testcore::desc; c.io = &io; c.fs = &fs;
    fs.dirs.insert("/sd");
    webcore_start(&c, 0, 0, 0, 0);
    HttpReq *q = new HttpReq();

    std::string data;
    for (int i = 0; i < 70000; i++) data += (char)(i * 7 + (i >> 8));

    // asked before the body is sent
    feed(q, "GET /v1/web/fs/check?path=/sd/up.bin&size=70000 HTTP/1.1\r\nHost: 192.0.2.7\r\n\r\n");
    CHECK(answer(*q).find("200 OK") != std::string::npos);

    feed(q, put_head("/sd/up.bin", data.size()) + data);
    CHECK_EQ(q->state, HS_READY);
    std::string r = answer(*q);
    CHECK(r.find("201 Created") != std::string::npos);
    CHECK(r.find("\"size\":70000") != std::string::npos);

    feed(q, "GET /v1/web/fs/file?path=/sd/up.bin HTTP/1.1\r\nHost: 192.0.2.7\r\n\r\n");
    NetStream *s = webcore_stream(*q);
    CHECK(s != 0);
    if (s) {
        static char buf[4096];
        CHECK(s->head(buf, sizeof(buf)) > 0);
        std::string got;
        for (int n; (n = s->read(buf, sizeof(buf))) > 0; ) got.append(buf, n);
        CHECK(got == data);
        s->free_self();
    }

    // the connection goes in the middle of an upload
    feed(q, put_head("/sd/cut.bin", data.size()) + data.substr(0, 30000));
    CHECK_EQ(q->state, HS_BODY);
    CHECK(q->sink != 0);
    if (q->sink) {
        q->sink->abort();
        q->sink->free_self();
        q->sink = 0;
    }
    uint64_t size = 0;
    bool dir = false;
    CHECK(!fs.stat("/sd/cut.bin", &size, &dir));
    int left = 0;
    for (auto &f : fs.files) left += f.first.find("cut") != std::string::npos;
    CHECK_EQ(left, 0);

    // an empty file
    feed(q, put_head("/sd/empty.bin", 0));
    CHECK_EQ(q->state, HS_READY);
    CHECK(answer(*q).find("201 Created") != std::string::npos);
    CHECK(fs.stat("/sd/empty.bin", &size, &dir) && size == 0);
    delete q;
    DONE("test_webcore389");
}
