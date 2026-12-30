#include "nettransport.h"
#include "wsproto.h"
#include "lwip/sockets.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include <stdlib.h>

// malloc, not new (nothrow): the board images have no libstdc++. A test sets NET_ALLOC to an allocator that can fail.
#ifndef NET_ALLOC
#define NET_ALLOC malloc
#else
extern "C" void *NET_ALLOC(size_t n);
#endif
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <sys/socket.h>

namespace {

NetApp *g_app;
NetConfig g_cfg;
bool (*g_net_up)(char *, int);
bool g_up;
volatile int g_clients;
volatile int g_ws_open;
volatile bool g_want_slot;                  // every slot is taken and a connection waits: one that has sent nothing yet gives its slot up
SemaphoreHandle_t g_out_lock;               // cfg.share_out: one response buffer for all clients

// While NetApp::starting(): one request at a time, in these (no heap). 640 holds the 503 with its JSON (body at most 300 bytes) and the headers.
const int GATE_OUT = 640;
HttpReq g_gate_q;
char g_gate_out[GATE_OUT];
volatile bool g_gate_busy;

static const char BUSY[] = "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";


bool send_all(int fd, const void *p, int n)
{
    const char *b = (const char *)p;
    while (n > 0) {
        int w = send(fd, b, n, 0);
        if (w <= 0) {
            return false;
        }
        b += w;
        n -= w;
    }
    return true;
}

void set_timeout(int fd, int ms)
{
    struct timeval tv;
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (char *)&tv, sizeof(tv));
}

// A peer that takes nothing for 10 s (gone without a word) ends its send: the slot, and the shared answer buffer held while an answer goes out, come back.
void set_send_timeout(int fd)
{
    struct timeval tv;
    tv.tv_sec = 10;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (char *)&tv, sizeof(tv));
}

bool timed_out() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == ETIMEDOUT; }

// Closes a connection whose peer may still send: lwIP answers a close with unread bytes by a reset, and a reset takes the answer that was just sent away from the peer
// (a browser then reports an empty response or a reset instead of the status). So: end our side, read what still comes until the peer closes or `ms` are over, then close.
void close_in_order(int fd, int ms)
{
    char b[128];
    shutdown(fd, SHUT_WR);
    set_timeout(fd, 50);
    const TickType_t t0 = xTaskGetTickCount();
    for (int idle = 0; idle < ms && (int)((xTaskGetTickCount() - t0) * portTICK_PERIOD_MS) < ms;) {
        int r = recv(fd, b, sizeof(b), 0);
        if (r == 0 || (r < 0 && !timed_out())) {
            break;
        }
        idle += r < 0 ? 50 : 0;
    }
    closesocket(fd);
}

void refuse(int fd)
{
    send_all(fd, BUSY, sizeof(BUSY) - 1);
    close_in_order(fd, 500);
}

// The first bytes of a connection. A browser opens spare connections and keeps them without a word: such a one is closed after 5 s, and earlier, once it is
// silent for 1 s (a request behind a slow link is on its way until then), when another connection waits for a slot. Its browser had nothing on it and loses nothing.
int first_bytes(int fd, char *buf, int n)
{
    set_timeout(fd, 100);
    for (int idle = 0;;) {
        int r = recv(fd, buf, n, 0);
        if (r >= 0 || !timed_out()) {
            set_timeout(fd, 5000);                                  // the rest of the request
            return r;
        }
        idle += 100;
        if (idle >= 5000) {
            return -1;
        }
        if (idle >= 1000 && g_want_slot) {
            portENTER_CRITICAL();
            bool mine = g_want_slot;
            g_want_slot = false;
            portEXIT_CRITICAL();
            if (mine) {
                printf("[%s] a silent connection gave its slot up after %d ms\n", g_cfg.name, idle);
                return -1;
            }
        }
    }
}

// WS: frames in, JSON-RPC out, notifications between. The receive times out every 100 ms so a queued notification does not wait for the client.
void ws_loop(int fd, NetWs *rs)
{
    uint8_t *in = (uint8_t *)NET_ALLOC(WS_PAYLOAD_MAX + 16);
    int have = 0;
    WsFrame *f = (WsFrame *)NET_ALLOC(sizeof(WsFrame));
    char *msg = (char *)NET_ALLOC(g_cfg.ws_msg_max);
    uint8_t *frame = (uint8_t *)NET_ALLOC(g_cfg.ws_msg_max + 8);
    if (!in || !f || !msg || !frame) {
        free(in);
        free(f);
        free(msg);
        free(frame);
        return;                                                     // no memory: the connection closes
    }
    set_timeout(fd, 100);
    bool open = true;
    while (open) {
        int n = rs->next(msg, g_cfg.ws_msg_max);
        while (n > 0) {
            int fl = ws_encode(WS_TEXT, (const uint8_t *)msg, n, frame, g_cfg.ws_msg_max + 8);
            if (fl < 0 || !send_all(fd, frame, fl)) {
                open = false;
                break;
            }
            n = rs->next(msg, g_cfg.ws_msg_max);
        }
        if (open && rs->done()) {
            uint8_t cp[2] = { 0x03, 0xE9 };                         // 1001 going away: the client reconnects
            int fl = ws_encode(WS_CLOSE, cp, 2, frame, g_cfg.ws_msg_max + 8);
            if (fl > 0) {
                send_all(fd, frame, fl);
            }
            open = false;
        }
        if (!open) {
            break;
        }
        int r = recv(fd, in + have, WS_PAYLOAD_MAX + 16 - have, 0);
        if (r == 0 || (r < 0 && !timed_out())) {
            break;
        }
        if (r > 0) {
            have += r;
        }
        for (;;) {
            int close_code = 0;
            int used = ws_decode(in, have, f, &close_code);
            if (used == 0) {
                if (have >= WS_PAYLOAD_MAX + 16) {
                    open = false;
                }
                break;
            }
            if (used < 0) {
                uint8_t cp[2] = { (uint8_t)(close_code >> 8), (uint8_t)close_code };
                int fl = ws_encode(WS_CLOSE, cp, 2, frame, g_cfg.ws_msg_max + 8);
                if (fl > 0) {
                    send_all(fd, frame, fl);
                }
                open = false;
                break;
            }
            memmove(in, in + used, have - used);
            have -= used;
            if (f->op == WS_TEXT) {
                int len = rs->handle((const char *)f->payload, f->len, msg, g_cfg.ws_msg_max);
                if (len < 0) {
                    len = snprintf(msg, g_cfg.ws_msg_max, "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32603,\"message\":\"The answer does not fit\"}}");
                }
                if (len > 0) {
                    int fl = ws_encode(WS_TEXT, (const uint8_t *)msg, len, frame, g_cfg.ws_msg_max + 8);
                    if (fl < 0 || !send_all(fd, frame, fl)) {
                        open = false;
                        break;
                    }
                }
            } else if (f->op == WS_PING) {
                int fl = ws_encode(WS_PONG, f->payload, f->len, frame, g_cfg.ws_msg_max + 8);
                if (fl < 0 || !send_all(fd, frame, fl)) {
                    open = false;
                    break;
                }
            } else if (f->op == WS_CLOSE) {
                int fl = ws_encode(WS_CLOSE, f->payload, f->len > 2 ? 2 : f->len, frame, g_cfg.ws_msg_max + 8);
                if (fl > 0) {
                    send_all(fd, frame, fl);
                }
                open = false;
                break;
            }
        }
    }
    free(in);
    free(f);
    free(msg);
    free(frame);
}

int plan_tramp(void *user, HttpReq *q)
{
    return ((NetApp *)user)->body_plan(q);
}

// The head, then the body in blocks of STREAM_BLOCK; a source that fails (-1) ends the connection without the rest, so the client sees a short body and no complete answer.
#define STREAM_BLOCK 4096
void send_stream(int fd, NetStream *st)
{
    char *b = (char *)NET_ALLOC(STREAM_BLOCK);
    if (!b) {
        send_all(fd, BUSY, sizeof(BUSY) - 1);
        return;
    }
    int h = st->head(b, STREAM_BLOCK);
    if (h > 0 && send_all(fd, b, h)) {
        for (;;) {
            int n = st->read(b, STREAM_BLOCK);
            if (n <= 0 || !send_all(fd, b, n)) {
                break;
            }
        }
    }
    free(b);
}

void client_done()
{
    portENTER_CRITICAL();
    g_clients--;
    portEXIT_CRITICAL();
}

void client_task(void *arg)
{
    int fd = (int)(intptr_t)arg;
    bool gated = false;
    if (g_app->starting()) {
        portENTER_CRITICAL();
        if (!g_gate_busy) {
            g_gate_busy = true;
            gated = true;
        }
        portEXIT_CRITICAL();
        if (!gated) {                                               // the one start-time client is being served
            refuse(fd);
            client_done();
            vTaskDelete(NULL);
        }
    }
    HttpReq *q = gated ? &g_gate_q : (HttpReq *)NET_ALLOC(sizeof(HttpReq));
    if (!q) {
        refuse(fd);
        client_done();
        vTaskDelete(NULL);
    }
    http_init(q);
    q->plan = plan_tramp;                                           // T268 B1: the application says where a body goes
    q->plan_user = g_app;
    {
        struct sockaddr_in a;
        socklen_t al = sizeof(a);
        memset(&a, 0, sizeof(a));
        if (getpeername(fd, (struct sockaddr *)&a, &al) == 0 && a.sin_family == AF_INET) {
            const uint8_t *b = (const uint8_t *)&a.sin_addr.s_addr;
            snprintf(q->peer, sizeof(q->peer), "%d.%d.%d.%d", b[0], b[1], b[2], b[3]);
        }
    }
    set_send_timeout(fd);
    char buf[256];
    const TickType_t t0 = xTaskGetTickCount();
    for (bool first = true; q->state == HS_HEAD || q->state == HS_BODY; first = false) {
        int r = first ? first_bytes(fd, buf, sizeof(buf)) : recv(fd, buf, sizeof(buf), 0);
        if (r <= 0) {
            break;                                                  // closed, or the client was too slow
        }
        http_feed(q, buf, r);
        if (http_read_overdue(q, (unsigned)((xTaskGetTickCount() - t0) * portTICK_PERIOD_MS))) {
            break;                                                  // T268 review: too slow on average; dropped unanswered as above
        }
    }
    const bool unread = q->state == HS_BAD;                         // refused before all of it was read (an upload that has no room): the client still sends
    bool ws = false;
    char wspath[HTTP_PATH_MAX];
    wspath[0] = 0;
    bool terminal = false;
    NetStream *stream = (q->state == HS_READY && !gated) ? g_app->open_stream(*q) : 0;     // T360 B: a file goes out in blocks, the shared answer buffer is not held for it
    if (stream) {
        send_stream(fd, stream);
        stream->free_self();
    } else if (q->state == HS_READY || q->state == HS_BAD) {
        snprintf(wspath, sizeof(wspath), "%s", q->path);
        terminal = http_terminal(q->query);
        const int OUT = gated ? GATE_OUT : g_cfg.out_max;     // T162: the bug report goes out in one piece
        bool locked = false;
        char *out = 0;
        if (gated) {
            out = g_gate_out;
        } else if (g_out_lock) {
            locked = xSemaphoreTake(g_out_lock, 5000 / portTICK_PERIOD_MS) == pdTRUE;
        }
        if (!gated && (!g_out_lock || locked)) {
            out = (char *)NET_ALLOC(OUT);
        }
        if (!out) {
            send_all(fd, BUSY, sizeof(BUSY) - 1);                   // no buffer to build the answer in
        } else {
            int n = q->state == HS_READY ? g_app->serve(*q, out, OUT, &ws) : g_app->serve_bad(*q, out, OUT);
            if (n < 0) {
                n = snprintf(out, OUT, "HTTP/1.1 507 Insufficient Storage\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                ws = false;
            }
            if (ws) {
                portENTER_CRITICAL();
                bool room = g_ws_open < g_cfg.ws_max;
                if (room) {
                    g_ws_open++;
                }
                portEXIT_CRITICAL();
                if (!room) {
                    n = snprintf(out, OUT, "%s", BUSY);             // the last slots stay for plain requests
                    ws = false;
                }
            }
            if (!send_all(fd, out, n) && ws) {
                portENTER_CRITICAL();
                g_ws_open--;
                portEXIT_CRITICAL();
                ws = false;
            }
        }
        if (!gated) {
            free(out);
        }
        if (locked) {
            xSemaphoreGive(g_out_lock);
        }
    }
    http_release(q);                                               // the body's sink (an upload's temp file stays where the route put it)
    if (gated) {
        g_gate_busy = false;
    } else {
        free(q);
    }                                                              // (the request and the buffer are not kept for the length of a WS connection)
    if (ws) {
        NetWs *rs = g_app->ws_open_path(wspath, terminal);
        if (rs) {
            ws_loop(fd, rs);
            g_app->ws_close(rs);
        }
        portENTER_CRITICAL();
        g_ws_open--;
        portEXIT_CRITICAL();
        close_in_order(fd, 500);                                   // a last message (another device took the page) is not lost to a reset
    } else if (unread) {
        close_in_order(fd, 3000);
    } else {
        closesocket(fd);
    }
    client_done();
    vTaskDelete(NULL);
}

// A slot for a new connection. When all are taken it waits up to 3 s: a spare connection gives its slot up, a request that is answered ends (its browser sends the next one the
// moment it sees the end, before the slot is counted free). During a start one client is served and the others are refused at once.
bool slot_free()
{
    if (g_app->starting()) {
        return g_clients < 1;
    }
    for (int waited = 0; g_clients >= g_cfg.clients_max; waited += 20) {
        if (waited >= 3000) {
            g_want_slot = false;
            printf("[%s] a connection was refused: all slots are taken\n", g_cfg.name);
            return false;
        }
        g_want_slot = true;
        vTaskDelay(20 / portTICK_PERIOD_MS);
    }
    g_want_slot = false;
    return true;
}

void listen_task(void *)
{
    for (;;) {
        char ip[24];
        while (!g_net_up(ip, sizeof(ip))) {
            vTaskDelay(2000 / portTICK_PERIOD_MS);                  // no address, nothing to serve
        }
        int s = socket(AF_INET, SOCK_STREAM, 0);
        if (s < 0) {
            vTaskDelay(2000 / portTICK_PERIOD_MS);
            continue;
        }
        int reuse = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (char *)&reuse, sizeof(reuse));
        struct sockaddr_in a;
        memset(&a, 0, sizeof(a));
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = INADDR_ANY;
        a.sin_port = htons(g_cfg.port);
        if (bind(s, (struct sockaddr *)&a, sizeof(a)) < 0) {
            printf("[%s] port %d is not free; trying again\n", g_cfg.name, g_cfg.port);
            closesocket(s);
            vTaskDelay(5000 / portTICK_PERIOD_MS);
            continue;
        }
        listen(s, 2);
        printf("[%s] http://%s:%d/ and ws://%s:%d/v1/ws\n", g_cfg.name, ip, g_cfg.port, ip, g_cfg.port);
        for (;;) {
            struct sockaddr_in cli;
            socklen_t cl = sizeof(cli);
            int fd = accept(s, (struct sockaddr *)&cli, &cl);
            if (fd < 0) {
                vTaskDelay(100 / portTICK_PERIOD_MS);
                continue;
            }
            if (!slot_free()) {
                refuse(fd);
                continue;
            }
            portENTER_CRITICAL();
            g_clients++;
            portEXIT_CRITICAL();
            if (xTaskCreate(client_task, "Net client", g_cfg.stack_words, (void *)(intptr_t)fd, tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
                portENTER_CRITICAL();
                g_clients--;
                portEXIT_CRITICAL();
                refuse(fd);
            }
        }
    }
}

}

void nettransport_start(NetApp *app, const NetConfig &cfg, bool (*net_up)(char *, int))
{
    if (g_up) {
        return;
    }
    g_up = true;
    g_app = app;
    g_cfg = cfg;
    g_net_up = net_up;
    if (g_cfg.share_out) {
        g_out_lock = xSemaphoreCreateMutex();
    }
    xTaskCreate(listen_task, "Net server", 4 * configMINIMAL_STACK_SIZE, NULL, tskIDLE_PRIORITY + 1, NULL);
}
