// T360 B/5: the page's file transfer on the network task, of the host and (T389 S13) of a core while it runs. Pure over FoFs (hostfs_fo() in the host, webcore.cc over CoreFs in a core, a RAM disk in
// the test), so every rule runs without hardware.
//   PUT  /v1/web/fs/file?path=<file>[&overwrite=1]   the raw body (Content-Length required) goes to "<file>.trxup" and gets its name only when it is complete and of the
//        announced length; a cut connection or a failed write removes the part. One upload at a time (a second gets 423), the room is checked first (507), an existing file is
//        409 unless overwrite=1, one that something else is writing now 423, /Flash takes WEBFILE_FLASH_MAX bytes at most (413). A replace goes <file> -> <file>.trxold,
//        <file>.trxup -> <file>, <file>.trxold away; a power cut in between is put right by webfile_settle.
//   GET  /v1/web/fs/file?path=<file>                 the file in blocks (NetStream), at most WEBFILE_DL_MAX streams at a time (423).
// Refused whatever the token: a path that webapi_path_ok does not take, a name FAT cannot hold, a name with one of the host's two endings, the host's own files (hostown.h; a secret is not
// even read), a volume or folder that is not there.
#ifndef COREAPP_WEBFILE_H
#define COREAPP_WEBFILE_H

#include "httpreq.h"
#include "nettransport.h"
#include "fileops.h"

#define WEBFILE_FLASH_MAX 65536u        // /Flash is small and wears: a bigger file is refused (the page says so)
#define WEBFILE_DL_MAX 2
#define WEBFILE_UP_EXT  ".trxup"        // an upload while it arrives
#define WEBFILE_OLD_EXT ".trxold"       // the file that an upload replaces, until the new one has its name
#define WEBFILE_SLACK 4096u             // the room a file needs beyond its bytes (directory entry, cluster rounding)

struct WebFileEnv {
    FoFs *fs;
    bool (*is_private)(const char *path);       // the file manager's rule (secret files); null: only the name rule
    void (*crit_enter)(void);                   // the board's critical section round the two counters; null in a test
    void (*crit_exit)(void);
    bool (*is_busy)(const char *path);          // the file is open for writing somewhere on the machine (one writer per file, T367); null: never
    void (*changed)(void);                      // an upload was completed under its real name: the board's file browser reloads its rows (null in a test)
};
void webfile_set_env(const WebFileEnv *env);

// One segment of a name: not empty, at most 255 bytes, none of the characters FAT refuses (\ / : * ? " < > | and the control bytes), no leading or trailing blank, no trailing dot.
bool webfile_name_ok(const char *name);
// Why a path of the page is no file to read or write ("" when it is fine): the path rules above, a volume and a folder, the secrets.

// T360 D13: the upload that runs now, for the board's screen (it shows the name and a bar, and BACK there cancels it). Written by the network task, read by the UI task: single words,
// a stale read only shows an old number for one pass. A cancel makes the next write fail (423); the page's request ends with that status.
struct WebUpState {
    char name[96];
    uint64_t got, total;
};
bool webfile_up_state(WebUpState *s);                    // an upload is running (its first byte is announced): the file's name and the bytes so far
void webfile_up_cancel(void);
// The machine is about to go (a core starts, the power is switched): from now on every upload is refused with `why` (423, a static text), and the one that runs ends with it at its next
// block. webfile_up_running() tells when it has ended and its part is gone; null opens the door again (the start failed).
void webfile_up_stop(const char *why);
bool webfile_up_running(void);
// `path` ends with one of the two endings: puts right what a power cut left. The file itself is missing: it takes the new content (whole, since the old file is only put aside for a whole
// one), else the old one comes back; the file is there: an old one beside it goes. Never while an upload runs. True when something changed (a listing is then read again).
bool webfile_settle(const char *path);
// A finished upload under its real name, once: the final path (the board's browser reads its rows again and selects it). False when none finished since the last call.
bool webfile_up_finished(char *path, int cap);

// The checks of a file or folder path the page names (the rules above, no drive-level path): 0, or 400 / 403 / 423 with *why. `out` is the normalised path.
// WFU_READ: it is read; WFU_NAME: it is made, or gets a name (neither the host's own nor one of the two endings); WFU_AWAY: it is renamed or taken away (not the host's own nor a folder that
// holds one of them; a left-over with one of the two endings may go while no upload runs).
enum WebFileUse { WFU_READ, WFU_NAME, WFU_AWAY };
int webfile_check(const char *raw, char *out, int cap, const char **why, WebFileUse use = WFU_READ);
// An upload writes `path` or something below it.
bool webfile_up_below(const char *path);

// HttpReq::plan for the page's routes: -1 not ours (the body goes inline as before), 0 an upload is planned (q->sink is set), a status refuses it (q->bad_why says why).
// The token is checked by the caller first (webnet_authorized) and its code returned here.
int webfile_plan(HttpReq *q, int guard_code);
// The question the page asks before it sends a body (GET /v1/web/fs/check?path=&size=[&overwrite=1]): the same checks as the plan of the PUT, nothing is taken or made. 0 = the
// upload would be accepted now, else the status the PUT would answer with *why (a browser may show a refused upload as a network error, so the page asks first).
int webfile_precheck(const char *query, int guard_code, const char **why);
// An empty body never reaches the sink (the reader is ready after the head): the file is made here. 0 or the status; *why a static text; path_out the final path.
int webfile_put_empty(const HttpReq &q, int guard_code, const char **why, char *path_out, int cap);
// The answer of a ready PUT: the final path and size for the JSON; false when the request is not a finished upload of this module.
bool webfile_upload_result(const HttpReq &q, const char **path, uint64_t *size);
// A ready GET /v1/web/fs/file as a stream (an error answer is a stream too, with a head and no body); null: not this route.
NetStream *webfile_open_download(const HttpReq &q, int guard_code);

#endif
