// The HTTP/1.1 request reader both apps' network servers share (T192.1 P6/P7, Q5): bytes in, a parsed request out. Pure - no socket, no RTOS.
#ifndef COREAPP_HTTPREQ_H
#define COREAPP_HTTPREQ_H

#define HTTP_HEAD_MAX 1536
#define HTTP_BODY_MAX 1024
#define HTTP_PATH_MAX 192
#define HTTP_QUERY_MAX 256
#define HTTP_CTYPE_MAX 128
#define HTTP_NAME_MAX 64
// T268 review: a request is read at HTTP_READ_MIN_BPS on average after a grace of HTTP_READ_GRACE_MS (http_read_overdue). The transport's 5 s per recv alone let a client
// that sends a byte every 4 s hold an upload (its 4 KB buffer, its temp file, a client slot) for ever. 8 KB/s: a 1 MB cartridge may take 158 s.
#define HTTP_READ_GRACE_MS 30000
#define HTTP_READ_MIN_BPS 8192

enum HttpState { HS_HEAD = 0, HS_BODY, HS_READY, HS_BAD };

// T268 B1 (TRX64-Ultimate U24): where a body goes when it does not go into HttpReq::body - a heap buffer of a route's cap, a temp file of an upload. The application's
// plan (HttpReq::plan) makes it once the head is read; http_release gives it back. Every call answers 0, or the HTTP status that refuses the request.
class HttpSink {
public:
    virtual ~HttpSink() { }
    // The file begins: `name` is the file name the client gave (the multipart part's `filename`, else the request's Content-Disposition), "" for none.
    virtual int open(const char *name) { (void)name; return 0; }
    virtual int write(const char *d, int n) = 0;      // 413: above the sink's cap; 507: the write failed
    virtual int close() { return 0; }                 // the body is complete
    virtual void abort() { }                          // the request ends without its body: what was written goes
    virtual const char *path() const { return ""; }   // a file sink: the file, "" when none was made
    virtual const char *data(int *len) const { *len = 0; return ""; }    // a buffer sink: the bytes (zero-terminated)
    virtual void free_self() = 0;                     // the maker's allocator (netalloc.h): the transport has none of its own
    virtual const char *why() const { return 0; }     // the sentence for the status that write() or close() gave, a static text; null: the generic one
};

// The decoders between the socket and the sink (http_feed): Transfer-Encoding chunked, then multipart/form-data. Internal state.
struct HttpBodyDec {
    int ck;                               // chunked: the state; 0 = not chunked
    int ck_left;                          // bytes left in the chunk
    int ck_digits;
    int mp;                               // multipart: the state; 0 = not multipart
    int mp_m;                             // the bytes of the delimiter matched so far
    int mp_part;                          // the part being read, -1 before the first
    char mp_delim[80];                    // "\r\n--" + the boundary
    int mp_dlen;
    char mp_line[200];                    // a header line of a part
    int mp_llen;
    int mp_hbytes;                        // the header bytes of the part so far
    char mp_name[HTTP_NAME_MAX];          // the part's file name
    bool aborted;                         // the sink was told abort() already
};

struct HttpReq {
    int state;
    int bad_status;                       // HS_BAD: the status to answer (400, 413, 431, 501, 507)
    const char *bad_why;                  // HS_BAD: what was wrong, a static text; null: the generic one
    char head[HTTP_HEAD_MAX + 1];
    int head_len;
    char method[8];
    char path[HTTP_PATH_MAX];             // percent-decoded
    char query[HTTP_QUERY_MAX];           // as sent
    int content_length;
    bool chunked;                         // Transfer-Encoding: chunked (then content_length is not used)
    char ctype[HTTP_CTYPE_MAX];           // Content-Type as sent, "" none
    char cd_name[HTTP_NAME_MAX];          // the file name of the request's Content-Disposition, "" none
    bool ws_upgrade;
    char ws_key[48];
    char tok_q[48];                       // the token as `t=` of the query (cut out of `query`), as Authorization: Bearer, as X-Trx-Token (T192.1-S16)
    char tok_bearer[48];                  // longer than a key (uic.h UIC_TOKEN_LEN): a text that is cut here is no key
    char tok_x[48];
    char inm[24];                         // If-None-Match as sent (the first 23 bytes), "" none (T360: the page's icons are revalidated)
    char origin[96];                      // Origin as sent, "" none (T360 A)
    char host[64];                        // Host as sent, "" none
    char fetch_site[16];                  // Sec-Fetch-Site as sent: same-origin, same-site, cross-site, none; "" an older browser or a script
    char peer[16];                        // the client's address as text, "" unknown (the transport fills it in; T360 D17: the brake on guessing the access key counts by it)
    char password[40];                    // X-Password (T228 R21 row 58)
    char body[HTTP_BODY_MAX + 1];
    int body_len;
    bool local;                           // T324 D10: an application on the board (svclocal.cc), never set from the network: no key, no password, no names or sites to check
    // T268 B1: the application's plan for the body, asked once when the head announces one. -1: no plan - the body goes into `body` as before (above HTTP_BODY_MAX 413,
    // chunked 501: the host application); 0: read it (into `sink` when the plan set one, else into `body`, chunked allowed, above HTTP_BODY_MAX 413); a status: refused
    // with it. A plan that sets skip_body answers without the body (a refusal that does not need it): the request is ready after the head, the body is not read.
    int (*plan)(void *user, HttpReq *q);
    void *plan_user;
    HttpSink *sink;
    bool skip_body;
    int body_total;                       // the body bytes taken so far (decoded)
    HttpBodyDec dec;
};

void http_init(HttpReq *q);
// Takes bytes of a request; returns how many it used (the rest is for the next request or the WS frames behind a handshake). state tells what is
// needed: HS_HEAD and HS_BODY want more, HS_READY is complete, HS_BAD is refused (bad_status).
int http_feed(HttpReq *q, const char *data, int n);
// After the answer: the sink goes back to its maker; a request that is not HS_READY aborts it first (its file goes).
void http_release(HttpReq *q);
// True when a request still being read (HS_HEAD, HS_BODY) has taken longer than HTTP_READ_GRACE_MS plus its body bytes so far at HTTP_READ_MIN_BPS; `elapsed_ms`
// counts from its first recv. The transport then drops it unanswered, as a client that went quiet (http_release removes an upload's file).
bool http_read_overdue(const HttpReq *q, unsigned elapsed_ms);

// Percent decoding (and '+' as a space when `plus`) of s[0..n) into out[0..max). False when it does not fit or an escape is bad.
bool http_unescape(const char *s, int n, char *out, int max, bool plus);

bool http_terminal(const char *query);    // client=terminal (T386 D12): the client stands beside the web page instead of taking its place

#endif
