// host/app/lib/https.h - HTTPS for the registry client (T239.4.2 P1, P2, P9)
#ifndef HTTPS_H
#define HTTPS_H
#include <stdint.h>
#include <stddef.h>
enum { HTTPS_RANDOM_OK = 0, HTTPS_RANDOM_ABSENT, HTTPS_RANDOM_FAILED, HTTPS_RANDOM_START };   // why random is false (review D6)
struct HttpsGate {
    bool network, clock, tls, random;   // each true when it is there and works (T239.4.2 S25, T328 D20)
    int random_fault;                   // HTTPS_RANDOM_*: OK when random; ABSENT: the host gateware has no generator (update the host); FAILED: a health test
                                        // failed (restart); START: the DRBG or PSA did not start on its bytes
    char why[96];                       // what is missing and what to do, empty when all four are true
};
bool https_gate(HttpsGate *g);          // fills g; asks NTP once when the clock is not valid (S5); true when all four are there
typedef int (*https_sink)(void *ctx, const uint8_t *data, size_t n);   // 0 goes on, anything else stops the transfer
int https_get(const char *url, https_sink sink, void *ctx, char *why, int whylen);   // the HTTP status of the last answer, or -1 with why; follows up to 5 redirects, checks every host's certificate
// T239.4.2 D13: https_get from byte `from` of the file on: every request of the chain (the redirects too) asks "Range: bytes=<from>-"; from 0 asks no range.
// *start is -1 until the body of a 2xx answer begins, then, before its first byte reaches the sink: 0 for an answer that is not a 206 (the whole file), the
// first byte of a 206's Content-Range (-1 when it names none). The caller decides what the bytes are worth (append, start anew); start may be null.
int https_get_from(const char *url, int64_t from, int64_t *start, https_sink sink, void *ctx, char *why, int whylen);

// T407 E9: https_get that sends "If-None-Match: <mark>" with every request of the chain (null or "": none; the server may then answer 304, without a body);
// `etag` gets the ETag of a 2xx answer, "" when it names none or one too long for `ecap`.
int https_get_marked(const char *url, const char *mark, char *etag, int ecap, https_sink sink, void *ctx, char *why, int whylen);

// T239.4.2 D10: what a transfer is doing, for the screen's overlay. `what`: HTTPS_W_CONNECT before a connection to `host` (the name, the TCP connection and the
// TLS handshake), HTTPS_W_BODY when the body of the answer of `host` begins (`n` its Content-Length, -1 when the answer names none), HTTPS_W_POLL before every
// read and write of a transfer. A non-zero answer stops the transfer at once ("Cancelled"). The watch runs on the task of https_get. Null: none.
enum { HTTPS_W_CONNECT = 1, HTTPS_W_BODY, HTTPS_W_POLL };
typedef int (*https_watch_fn)(void *ctx, int what, const char *host, int64_t n);
void https_watch(https_watch_fn fn, void *ctx);

// T331 P1 (#447): the TLS connection to a host stays open after its answer (HTTP/1.1 keep-alive, at most two hosts) for the next request of the same visit; a server
// that closed it meanwhile is reconnected without an error. https_close_all() ends them all (F5 closes: the registry client's destructor); https_handshakes() counts the
// TLS handshakes made since the start (a test reads it).
void https_close_all(void);
int https_handshakes(void);

// T239.4.2 D11: the TLS sessions the client keeps, one per host name: the server's ticket with its resumption secret, from the handshake that gave it. The next
// connection to that host offers it and resumes when the server takes it (a refusal is a full handshake, no error). A session is used for at most
// HTTPS_SESSION_DAYS and never past the lifetime the server gave it; an older one is dropped unused. The registry client keeps them in a file on the flash
// drive (RC_SESSIONS_FILE, regclient.h) as the image below: a magic, the sessions (host, the wall-clock second the ticket came, the server's lifetime, the bytes
// of mbedtls_ssl_session_save, which carry mbedTLS's own version and options) and the SHA-256 of all of it.
#define HTTPS_SESSION_DAYS 7
#define HTTPS_SESSIONS_MAX 3                                   // the hosts the client fetches from
#define HTTPS_SESSIONS_IMAGE 4096                              // the largest image
int https_sessions_take(const uint8_t *img, size_t n);         // the sessions of a file image that are still good now (their number); -1: the image does not
                                                               // decode or is of another build (it is ignored; the next image is written over it)
int https_sessions_image(uint8_t *out, size_t cap);            // the image of the sessions kept now; -1 when cap is too small
bool https_sessions_changed(void);                             // a session came or went since the last take or image
bool https_last_resumed(void);                                 // the last handshake resumed a kept session (mbedTLS's handshake skipped the certificate)
uint32_t https_utc(void);                                      // the wall clock in seconds since 1970 (UTC), 0 while it is not set (D10: when the index was read)
#endif
