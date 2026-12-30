// uicore - the UI service layer both apps compile (T192.1, MVP of T192 D20): a versioned state snapshot with stable item ids, intents, an event
// stream, jobs and questions, and the access key. Pure C++11: no LVGL, no FreeRTOS, no lwIP, no include from an app or from Gideon's tree. Everything the
// target supplies comes through UicPort; everything role specific (host or core) comes through UicDomain, which an app implements and registers.
//
// Threads (T192.1-S17): the app has ONE UI task (the host's hostui loop, the core app's menu loop). It alone calls uic_service(), uic_note(),
// uic_local() and every UicDomain method. Network tasks call only the functions in the "network side" block: they copy, enqueue and wait, they never
// read or write UI state. UicPort::lock/unlock must make a short critical section that is safe against the UI task.
//
// The public surface is this header. The contract version (UIC_CONTRACT) is the `ui` field of every snapshot and of `hello`.
#ifndef UICORE_UIC_H
#define UICORE_UIC_H

#include <stdint.h>
#include <stddef.h>

#define UIC_CONTRACT 2                    // the major version; a client refuses an unknown major (T192.1 D-C)
#define UIC_CONTRACT_MIN 2
#define UIC_ID_MAX 48                     // item id: 1..48 characters of [a-z0-9._:-]
#define UIC_SLOTS 8                       // intents waiting between the network tasks and the UI task (D-J)
#define UIC_EVENTS 16                     // the event ring; a client that falls further behind gets `resync`
#define UIC_EV_MAX 400
#define UIC_JOBS 4
#define UIC_HISTORY 32                    // entries kept for `history` (epic D19d: RAM only, 20-50)
#define UIC_HISTORY_LEN 64
#define UIC_ARGS_MAX 640                  // T389 3.2: what the parser of a call holds (JSON_BUF_MAX)
#define UIC_CHOICES 6                     // the answers of a question at most
#define UIC_POLL_SAME (-2)                // file_poll: no read has finished since the last look
#define UIC_FILE_BAD (-3)                 // file_load, file_poll: the file is there and cannot be read now: never taken for "no file" (the key in memory stays)
#define UIC_KEY_TRIES 10                  // so many different wrong keys in a row from one address, and it waits UIC_KEY_PAUSE_MS before the next one is looked at (uic_gate: 429)
#define UIC_KEY_PAUSE_MS 30000
#define UIC_KEY_ADDRS 8                   // so many addresses are remembered
#define UIC_KEY_UNREAD_WHY "The board cannot read its access key now. Is the card or stick with the settings in? Try again in a moment."
#define UIC_TOKEN_LEN 40                  // the access key (T360 D18): "trx_" and 36 of A-Z a-z 0-9. A key of before, 32 lower case hex digits, stays valid until a new one is made (uic_key_len)
#define UIC_PIN_LEN 4                     // T360 D21: the PIN of the web page

// ---- what the target supplies ---------------------------------------------------------------------------------------------------------
struct UicPort {
    void *user;
    uint32_t (*now_ms)(void *u);
    void (*lock)(void *u);                // short critical section (UI task against network tasks)
    void (*unlock)(void *u);
    void (*sleep_ms)(void *u, int ms);    // a network task waits for the UI task
    bool (*on_ui_task)(void *u);          // true on the UI task; null: not checked (T192.1-S17 asserts with it)
    int (*entropy)(void *u, uint8_t *out, int n);   // raw material for a new access key (T192.1 Q3): up to n bytes, returns how many; null: none
    int (*file_load)(void *u, char *buf, int cap);  // the access key's file (T360 D17), its length; -1 when there is no file, UIC_FILE_BAD when it is there and cannot be read. Null: this build has no key and asks for none
    bool (*file_save)(void *u, const char *buf, int n);   // writes the key's file (replacing it); false on failure. Null: this app makes no key (a core)
    void (*log)(void *u, const char *line);   // optional: one line per applied intent ("[ui] activate fs:x.adf -> asked"); null: silent
    int (*file_poll)(void *u, char *buf, int cap);  // optional: what the two-second look calls instead of file_load, without a wait for the medium: as file_load, the
                                          // result of a read no look has had yet, or UIC_POLL_SAME; null: file_load
};

// ---- JSON writer (both snapshots use it) ----------------------------------------------------------------------------------------------
struct UicW {
    char *out;
    int cap, p;
    bool ok;
    UicW(char *o, int c) : out(o), cap(c), p(0), ok(c > 0) { if (c > 0) o[0] = 0; }
    void raw(const char *s);                          // verbatim text
    void fmt(const char *f, ...);                     // snprintf-style, %d %u %s only
    void str(const char *s);                          // a JSON string with escapes; invalid UTF-8 bytes become '?'
    void sep();                                       // a comma unless the last character opened a container
    void open(char c);                                // { or [
    void close(char c);
    void key(const char *k);                          // "k":
    void ks(const char *k, const char *v);            // , "k":"v"
    void ki(const char *k, int v);
    void ku(const char *k, uint32_t v);
    void kb(const char *k, bool v);
    void kopen(const char *k, char c);                // "k":{ or "k":[
    int length() const { return ok ? p : -1; }
};

// A flat scan of a JSON object: the value of top-level member `key` as text (strings unescaped, numbers and literals as written). Returns 0 when
// absent, 1 string, 2 number, 3 true/false/null. Nested values are skipped, never returned.
int uic_json_get(const char *js, int n, const char *key, char *out, int cap);
// The same for a member that is an object or an array: its text as written, braces included. False when absent or not a container.
bool uic_json_raw(const char *js, int n, const char *key, char *out, int cap, bool *cut = 0);   // *cut: it is there and longer than cap

// An item or entry name to an id: lower case, characters outside [a-z0-9._:-] become '_', at most UIC_ID_MAX; when anything was changed or cut, '-' and
// four hex digits of the original follow, so two names that map alike stay different. The same input gives the same id in every run.
void uic_id_make(const char *prefix, const char *raw, char *out, int cap);
bool uic_id_valid(const char *id);

// ---- intents (client -> app) ----------------------------------------------------------------------------------------------------------
enum UicDo { UD_NONE = 0, UD_SELECT, UD_ACTIVATE, UD_SET, UD_KEY, UD_HISTORY, UD_BACK, UD_OPEN, UD_ANSWER, UD_CANCEL, UD_OP, UD_TEXT };
enum UicR { UR_TAKEN = 0, UR_REFUSED, UR_ASKED, UR_HELD, UR_BLOCKED, UR_GONE, UR_BUSY, UR_BAD };

struct UicIntent {
    int kind;                             // UicDo
    char cid[16];                         // the client's own id, echoed in the ack
    char item[UIC_ID_MAX + 1];            // select, activate, set (or the setting key); UD_OP: the action name
    char key[64];                         // UD_KEY: a name (up down left right ret back esc f1..f8 runstop space del home pgup pgdn) or one character; UD_SET: setting key
    char value[256];                      // UD_SET, UD_TEXT
    char target[48];                      // UD_OPEN: a goto_spec or screen id
    char args[UIC_ARGS_MAX];              // UD_OP: the arguments as a JSON object, exactly what POST /v1/ops/<name> takes
    bool args_cut;                        // UD_OP: they were longer than UIC_ARGS_MAX: refused, never run without them
    char q[12], choice[UIC_ID_MAX + 1], job[12], dir[8];   // UD_ANSWER: choice = the id of the answer; a text answer is in `value` and has_text is set
    bool has_text;
    bool menu;                            // UD_OPEN: the menu itself
    bool submit;                          // UD_TEXT: press RETURN on the field after it holds the text
    bool local;                           // from the board's own keyboard
    void *aux;                            // UD_OP: the app's own pending record
};

struct UicReply {
    int r;                                // UicR
    uint32_t rev;
    char job[12], q[12];
    char why[240];                        // the producing module's text, never composed by the framework (R23)
    char text[UIC_HISTORY_LEN + 1];       // history: the recalled entry
};
const char *uic_r_name(int r);

// ---- the app's side: a domain ---------------------------------------------------------------------------------------------------------
// T389 D8: a question has a kind. UQ_CHOICE: one of `choice` (none given: yes and no). UQ_LIST: a row of the list that is up; the rows are the snapshot's `items`, the answer is the id of
// one. UQ_TEXT: a text (`hidden`: a password, never shown). UQ_FILE, UQ_FOLDER: a path. Every kind but UQ_CHOICE also takes "no": nothing is given, the question ends.
enum UicQKind { UQ_CHOICE = 0, UQ_LIST, UQ_TEXT, UQ_FILE, UQ_FOLDER };
struct UicChoice {
    char id[16];
    char label[32];
};
struct UicQuestion {
    char text[200];                       // T288: the longest picture question with the EDID hint is 190 characters (two names of 20, the 60 Hz hint, 8 s)
    bool destructive;
    char def[8];                          // "yes" / "no" taken at the timeout, "" none
    char yes_key[8], no_key[8];           // the keys the screen answers with, as `key` intents name them; "" : "ret" and "esc"
    uint32_t timeout_ms;                  // 0: waits for ever
    uint8_t kind;                         // UicQKind
    bool hidden;                          // UQ_TEXT
    int nchoice;
    UicChoice choice[UIC_CHOICES];
};

struct UicJobInfo {
    char key[16];                         // stable while the job runs
    char kind[16];
    char title[48];
    char step[48];
    int done, total;                      // total 0 = unknown
    bool cancelable;
};

class UicDomain {
public:
    virtual ~UicDomain() { }
    virtual const char *app() = 0;                            // "core" | "host"
    virtual bool page() { return false; }                      // the application serves the web page at "/" (T377): the page of the other application then loads itself again
    virtual const char *name() { return ""; }                 // what runs, for `hello` ("" = not named): the page shows it before a browser is let in
    virtual bool takes_rows() { return false; }               // a list stands over the menu (a picker) whose rows `select` and `activate` may take although the keys are not the menu's
    virtual const char *version() { return ""; }              // the application's version for `hello` ("" = not named): the page shows it in its top bar
    // Who takes keys now: "menu", "dialog", "monitor", "picture", "search", "job", "closed" (the menu is not open). select/activate/set/back-to-an-item
    // are `blocked` unless it is "menu" (T192.1-S8).
    virtual const char *keys_owner() = 0;
    // The members after `rev` and `keys_owner`: screen, title, crumb, focus, unsaved, areas, tabs, items, rows, footer, status. Items carry stable ids.
    virtual void snapshot(UicW &w) = 0;
    // select / activate / set / key / back / open / UD_OP. The reply is the app's own word about it; the framework adds nothing to why.
    virtual void intent(const UicIntent &in, UicReply *r) = 0;
    // Polled once per pass: a question the screen shows now (a confirmation); false when none.
    virtual bool question(UicQuestion *q) { (void)q; return false; }
    // A remote answer to the question the screen shows: the same effect as the key (yes = RETURN, no = left).
    virtual void answer(const char *choice) { (void)choice; }
    // T389 D8: the answer to a question of any kind, already checked against its kind: `choice` is one of its ids ("no" ends a question of another kind), or `text` is the text, the path or the
    // id of the row (else null). False: not taken, `why` says why and the question stays open. The default knows yes and no.
    virtual bool answer_any(const UicQuestion &q, const char *choice, const char *text, char *why, int n)
    {
        (void)q; (void)why; (void)n;
        if (text) return false;
        answer(choice);
        return true;
    }
    // Polled once per pass: the jobs that run now.
    virtual int jobs(UicJobInfo *out, int max) { (void)out; (void)max; return 0; }
    virtual bool cancel_job(const char *key) { (void)key; return false; }
    virtual void cancel_why(char *why, int n) { (void)why; (void)n; }     // why the running job cannot be cancelled now; nothing written: the service's own sentence
    virtual void job_result(const char *key, bool *ok, char *text, int n) { (void)key; *ok = true; if (n > 0) text[0] = 0; }
    virtual void set_text(const char *text) { (void)text; }   // history recall into the field being edited
    virtual void tick(uint32_t ms) { (void)ms; }              // once per pass, before the question and job polls
};

// ---- the service ----------------------------------------------------------------------------------------------------------------------
struct UicSlot {
    int state;                            // 0 free, 1 queued, 2 done, 3 abandoned by the waiting task while applied, 4 being applied
    uint32_t gen;                         // UicService::local_gen when it was queued: a local key since then means the screen it was made for is gone (T192.3 S10)
    UicIntent in;
    UicReply out;
};

struct UicEvent {
    uint32_t rev;
    char text[UIC_EV_MAX];
};

struct UicJob {
    bool used;
    char id[8];
    char key[16];                         // the domain's key, "" for a producer's own job
    char kind[16], title[48], step[48];
    int phase;                            // 0 queued 1 running 2 asking 3 done 4 failed 5 cancelled
    int done, total;
    bool cancelable, cancel_req, mirrored_seen;
    bool ok;
    char text[80];
};

struct UicClient {                        // one WebSocket client
    bool hello_sent, first_snap_sent, snap_on, closing;
    uint32_t ev_rev, snap_rev, hello_rev;   // hello_rev: the first snapshot is at least this fresh
    uint32_t key_gen;                       // the access key it was opened under (UicService.key_gen): another one, and it closes
};

struct UicService {
    UicPort port;
    UicDomain *dom;
    char *snap;                           // the cached snapshot (app-provided buffer)
    int snap_cap, snap_len;
    bool snap_valid;
    uint32_t snap_rev;
    uint32_t snap_hash, snap_hash_rev, snap_at;   // a second render at the same rev that differs means the state changed unnoticed: the rev grows
    uint32_t rev;
    uint32_t req_gen, done_gen;
    uint32_t local_gen;                   // counts the board's own intents: a remote intent queued before one is refused ("local input", T192.3 S10)
    int nclients;
    UicSlot slot[UIC_SLOTS];
    UicEvent ev[UIC_EVENTS];
    uint32_t ev_head, ev_count, ev_floor; // ev_floor: the highest rev that fell out of the ring
    // question
    bool q_open, q_settle, q_polled;      // q_polled: the open question was opened by the domain's own report, not by a producer's uic_ask
    uint32_t q_n, q_since;
    char q_id[12];
    UicQuestion q;
    // jobs
    UicJob job[UIC_JOBS];
    uint32_t job_n;
    // the access key
    char tok[UIC_TOKEN_LEN + 1];
    bool tok_have;
    char pin[UIC_PIN_LEN + 1];            // T360 D21: the PIN of the web page, "" when there is none; the second line of the key's file
    int pin_state;                        // a first PIN from the page (uic_http /v1/ui/pin): 0 none, 1 waits for the UI task, 2 answered, 3 being stored, 4 being stored and nobody waits
    char pin_new[UIC_PIN_LEN + 1];
    bool pin_ok;
    bool tok_known;                       // the last look could say whether there is a key; false: none in memory and the file not read yet or not readable now (its medium is out or slow)
    volatile uint32_t key_gen;            // grows when a key ends: a new one took its place, or its file is gone
    uint32_t tok_polled, key_n;           // key_n: counts the keys made in this run
    struct UicGuess { char from[16]; int n; uint32_t at, seen[UIC_KEY_TRIES]; } guess[UIC_KEY_ADDRS];   // the addresses that sent wrong keys: how many different ones, when the last new one came, and which (hashes)
    bool quiet;                           // the app asks for no file access of the service's own (the look at the key's file) while it writes flash
    int tok_miss;                         // consecutive looks that found no file or none with a key in it: one miss may be a busy medium, two are a deleted file
    // history
    char hist[UIC_HISTORY][UIC_HISTORY_LEN + 1];
    int hist_n, hist_cur;
    // counters a bench reads
    uint32_t violations;                  // UI-task-only functions called from another task
    uint32_t overflows;
};

void uic_init(UicService *s, const UicPort *port, UicDomain *dom, char *snap_buf, int snap_cap);

// ---- the UI task ----------------------------------------------------------------------------------------------------------------------
// The state changed (a key taken, open/close, a row changed, a job step): the revision grows, a snapshot client is told.
void uic_note(UicService *s);
// Once per pass: domain tick, questions and jobs polled, queued intents applied (the remote ones, after the board's own), the snapshot rendered when
// someone wants it, the key's file looked at every two seconds.
int uic_service(UicService *s);   // returns how many queued intents it applied (the app redraws its screen when > 0)
// The board's own input enters the same dispatcher (T192.1-S7): applied at once, ahead of everything remote.
void uic_local(UicService *s, const UicIntent &in, UicReply *r);
void uic_toast(UicService *s, const char *text);                 // the line the screen flashes, as an event
// A change the domain saw, as an event {"t":type,"rev":n,"v":value}: the screen's page, the focus, the dirty mark, the media (T192.3 S12). A client that missed it reads the snapshot.
void uic_event(UicService *s, const char *type, const char *value);
// A producer's own question (the screen shows it too, through its domain). Returns false when one is open already.
bool uic_ask(UicService *s, const UicQuestion &q, char *id_out);
// UI task: the producer or the domain closes the open question itself (the screen's arm ended, a back from the client): one `closed` event with `by` and `choice`
// ("" for none), the question is not polled again as an open one. False when none is open, so a question closes exactly once.
bool uic_close(UicService *s, const char *by, const char *choice);
void uic_history_add(UicService *s, const char *text);
void uic_history_clear(UicService *s);
// A producer's own job (a host flow); the domain's polled jobs need none of this.
bool uic_job_begin(UicService *s, const char *kind, const char *title, bool cancelable, char *id_out);
void uic_job_step(UicService *s, const char *id, int done, int total, const char *step);
void uic_job_end(UicService *s, const char *id, bool ok, const char *text);
bool uic_job_cancel_requested(UicService *s, const char *id);
void uic_job_cancelable(UicService *s, const char *id, bool on);   // T389 3.4: the job reaches or leaves a part that cannot be stopped
// The app's own abort key (the local ESC) reached a cancelable job: it counts as a cancel, so the job ends as cancelled like after the cancel intent. False if the job cannot be cancelled.
bool uic_job_cancel_local(UicService *s, const char *id);
// The snapshot now, rendered from the domain (UI task only; the network side takes the cached copy). Returns its length or -1.
int uic_render(UicService *s, char *out, int cap);

// ---- the network side (any task) ------------------------------------------------------------------------------------------------------
// The service's short critical section for an adapter that keeps state of its own beside it (the host's T106 page: the question it raised): hold, read or write, release.
// The service's own fields (q_open, q_id, q) are read inside it. Network side.
void uic_hold(UicService *s);
// UI task: a new access key (T360 D17), on the action of a person at the board or on its page and on nothing else: the file first, then memory. False: the file could not be written and the old
// key stays valid. The old one ends at once; the app lets the open sessions go. uic_key_text: the key there is now, false when there is none (UI task; for the F8 row, never for a log).
bool uic_key_new(UicService *s);
int uic_key_len(const char *b, int n);           // the length of the key at the start of a file's text (either form, then a blank, a line end or the end); 0: none
bool uic_key_text(UicService *s, char out[UIC_TOKEN_LEN + 1]);
// T360 D21: the PIN of the web page, four digits. The page changes it for the access key (POST /v1/ui/pin), so a person types the PIN and a script sends the key. uic_pin_set: UI task; stores a
// new PIN beside the key and makes a key when there is none; sessions that are open stay open. False: not four digits, or not stored (the old PIN stays). uic_pin_text: false when there is none.
bool uic_pin_valid(const char *pin);
bool uic_pin_set(UicService *s, const char *pin);
bool uic_pin_text(UicService *s, char out[UIC_PIN_LEN + 1]);
bool uic_key_unread(UicService *s);              // no key in memory, and the file could not be read: whether the board has one is not known now (uic_gate: 503; uic_key_new refuses). Any task
// UI task: while true the service does not read the key's file (a flow that writes the flash must not have a file read in the middle of it); the poll goes on afterwards.
// With file_poll no new read is asked for, but one the look just before asked for can still run.
void uic_quiet(UicService *s, bool on);
void uic_release(UicService *s);
// The key's gate for every request of a transport: 0 to go on, 401 no valid key, 503 the board cannot read its key now (uic_key_unread), 429 this address sent UIC_KEY_TRIES different wrong keys in a row and waits (no key is looked at meanwhile).
// `query_tok`, `bearer`, `xtrx` are what the request carried (null when absent), `from` the client's address as text; the transport strips `t=` from its query. Public: GET /, GET /v1/ui/hello, POST /v1/ui/pin.
int uic_gate(UicService *s, const char *method, const char *path, const char *query_tok, const char *bearer, const char *xtrx, const char *from = "");
bool uic_route_public(const char *method, const char *path);
// What a browser says about a request (T360 A; one rule for the host and every core). Each takes a header as text, "" when the request had none.
// uic_cross_site: a page of another origin sent it; asked for every route that needs the key and for a socket. uic_host_ok: the name in Host is one of this board that no page
// of the internet can take; asked for every request. `host` was kept in 64 bytes (httpreq.h): 63 characters count as cut.
bool uic_cross_site(const char *origin, const char *host, const char *fetch_site);
bool uic_host_ok(const char *host);
// T268 B8: true when `t` is the access key (the same comparison as uic_gate's, without its pause), false for anything else, before a key exists and in a build without one.
bool uic_token_ok(UicService *s, const char *t);
// The /v1/ui/hello, /v1/ui/pin, /v1/ui/state and /v1/ui/intent routes. Returns the body length (status in *status), or -1 when `out` is too small,
// or -2 when the path is none of these (the transport goes on). `v1` is the transport's own handler for /v1/ui/state?v=1; here only v2.
int uic_http(UicService *s, const char *method, const char *path, const char *body, int body_n, char *out, int cap, int *status);
// The cached snapshot, fresh for the current rev (asks the UI task and waits at most 3 s). The length, -1 on a timeout or when cap is too small.
int uic_snapshot(UicService *s, char *out, int cap, uint32_t *rev);
// One intent from the network: queued, applied on the UI task, the reply handed back (waits at most 3 s, then `busy`).
void uic_submit(UicService *s, const UicIntent &in, UicReply *r);
bool uic_intent_parse(const char *js, int n, UicIntent *in);
int uic_ack_json(const UicIntent &in, const UicReply &r, bool ws, char *out, int cap);

// WebSocket client session: hello, the snapshot, then events with rev greater; a client behind the ring gets `resync` and is closed (T192.1-S10, S11).
void uic_client_open(UicService *s, UicClient *c);
void uic_client_close(UicService *s, UicClient *c);
// The next message for the client into out; its length, 0 when there is none. After a `resync`, c->closing is set: the transport closes.
int uic_client_next(UicService *s, UicClient *c, char *out, int cap);
// A text message from the client (intent, {"t":"sub","push":"snap"|"note"}, {"t":"get"}); the reply into out, its length, 0 for none.
int uic_client_in(UicService *s, UicClient *c, const char *msg, int n, char *out, int cap);

#endif
