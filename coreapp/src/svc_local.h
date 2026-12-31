// Base 4.7 (T324 D10, T386 D16), group `svc`: an application calls the board's operations and lists as a network client does, without network and key. It joins LibApi as
// `const SvcSvc *svc`, after `screen`; a file that uses it says `needs base >= 4.7`.
//
// request(): method is "GET" or "POST", address the path with its query as a client sends it (percent-encoded: "/v1/list/files?path=%2FSD"), body a JSON object or a form, null
// or "" for none (1024 bytes at most). It runs the function that answers the network's request: out holds the body of that answer, with a 0 behind it, *status (may be null) its
// HTTP status; the result is the body's length, or SVCL_E_*. Two rules beyond the network's: a `yes` sent along does not count (an operation that asks, asks the person at the
// board), and nothing presses a key or answers a question: /v1/answer, /v1/machine:input and every /v1/ui/intent but "op" (and "cancel" while no question is open) get status 403. Files up and down and the WebSockets
// are not part of it. It waits for the operation: not for the menu's task (lib_register, an operation's or a screen's callback), which gets SVCL_E_TASK.
//
// event(): the next message the UI socket would send this client with push "note" ({"t":"hello"}, events, {"t":"note","rev":N} when something changed, {"t":"resync"}), 0 when
// there is none; the result is its length. cap is 512 at least. It never waits.
#ifndef COREAPP_SVC_LOCAL_H
#define COREAPP_SVC_LOCAL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SVCL_E_NOSERVICE = -1,              // there is no service here
    SVCL_E_TASK = -2,                   // called on the menu's task, which would wait for itself
    SVCL_E_ARG = -3,                    // a method, an address or a buffer that is none
    SVCL_E_FIT = -4,                    // the answer does not fit cap
    SVCL_E_MEM = -5,                    // no memory
};

typedef struct SvcSvc {
    uint32_t size;
    int (*request)(const char *method, const char *address, const char *body, char *out, int cap, int *status);
    int (*event)(char *out, int cap);
} SvcSvc;

#ifdef __cplusplus
}
#endif
#endif
