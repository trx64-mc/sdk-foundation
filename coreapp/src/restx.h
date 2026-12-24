// The Ultimate's REST routes, the part of rest.h that is theirs (T354 D16): the alias table and the hook of POST/GET /v1/machine:input. Header of the block ultimate_rest.
#ifndef COREAPP_RESTX_H
#define COREAPP_RESTX_H

#include "rest.h"
#include "restxapi.h"

// T268 B3: POST and GET /v1/machine:input. restx_bind sets this to restinput_serve on the board (restinput_http.cc); null (a bench without it): the route answers 501. A POST's body is read into a
// buffer of REST_INPUT_BODY_MAX bytes, trx64g's cap (fork route_input.cc INPUT_JSON_BODY_MAX_SIZE); a longer one is 400 {"errors":["JSON body is too large."]}, trx64g's answer.
#define REST_INPUT_BODY_MAX 4096
extern int (*rest_input)(bool post, const char *ctype, const char *body, int len, bool menu_open, char *out, int cap, int *status);   // (RestInputFn, restinput.h)

// The alias table is data; tests read it too. The first row that matches method and path is taken. T268 D2 (TRX64-Ultimate U24 D4, Alex 2026-11-28: the token
// counts as the person's consent): a request that carries the UI service's token runs the operation of every row, a destructive one (D19a) included, without the
// question on the screen; without a token (a build without the UI service's token) a row of a destructive operation is refused, it cannot wait for the answer.
struct RestAlias {
    const char *method;                   // "PUT"
    const char *pattern;                  // "/v1/machine:reset", or segments with {name} (becomes the argument `name`; it ends at '/' or at the pattern's next character) and {_} (ignored)
    const char *ops;                      // the operation name; null: a row that only refuses (status, refuse)
    const char *from;                     // an argument the client names `from` is `to` for the operation; null: none renamed
    const char *to;
    int body;                             // T268 B1: REST_BODY_INLINE (the request's body holds arguments), REST_BODY_FILE (the body is a file: an upload)
    const char *ext;                      // REST_BODY_FILE: the upload's extension ("prg"); null: the client's file name decides. "=name" (T268 B5): the argument `name` is the
                                          // file's extension - an upload's temp file is named after it, the `path` of a file must end in it; it is not passed on
    const char *fixed;                    // T268 B5: arguments the row sets, form text ("slot=drive_a&value=1"); a name with '?' in front is a default, set only when the client gave none
    const char *maps;                     // T268 B5: the values an argument may take, "mode:readwrite=rw,unlinked;type:d64,g64": "a=b" passes b on, a value not listed is 400
                                          // "Invalid <Name> '<value>'" (trx64g's words, fork route_drives.cc)
    const char *before;                   // T268 B6: an operation called first with its arguments, "stream.stop?id=2"; its result is not looked at
    int status;                           // T268 B5: a row that refuses (ops null): the status, and `refuse` the text, its %s the value of the pattern's first {name}
    const char *refuse;
    int flags;                            // T268 B6: REST_NAME_NOCASE - the pattern's last segment before ':' is matched without case (trx64g's stream names)
};
enum { REST_NAME_NOCASE = 1 };            // (T268 B7's REST_RELEASE_INPUT is gone: the release of REST's keys and lines is the reset operation's now, boot.cc, T354 D16)
enum { REST_BODY_INLINE = 0, REST_BODY_FILE = 1 };
extern const RestAlias rest_aliases[];
extern const int rest_naliases;

#endif
