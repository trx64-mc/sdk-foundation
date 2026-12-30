// The command code of the terminal (T386 3.2): one line and the lists of a board in, a call, a completion or a help text out. Both clients link this file, the application on the board and the
// program on the computer, so a line means the same on both. No input, no output, no heap, no name of a core: every command comes from the board's own lists (T389 3.2).
// Whoever calls it reads the lists. When a list is missing the answer is TC_NEED with its name; the caller reads it, puts it into TcBoard and asks again.
#ifndef UICORE_TERMCMD_H
#define UICORE_TERMCMD_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TC_ARGS 8                         // arguments of a call at most
#define TC_LINE 512                       // a line with its end
#define TC_CANDS 100                      // candidates of a completion that are kept; `total` counts all

// ---- what the board said --------------------------------------------------------------------------------------------------------------
typedef struct {
    const char *name, *type;              // type as /v1/ops names it: int bool enum string path slot blob
    const char *const *labels;            // enum
    int32_t nlabels, lo, hi;
    uint8_t opt;                          // may be left out
} TcArg;

enum { TC_ASKS = 1, TC_JOB = 2, TC_BARE = 4 };      // TC_BARE: the board gave no description (an older SDK), so it is not known what may be left out
typedef struct {
    const char *name, *title, *help, *word;         // null or "": not given
    const TcArg *args;
    int32_t nargs;
    uint8_t flags;
} TcOp;

enum { TC_DIR = 1, TC_SECRET = 2, TC_SLOT = 4 };
typedef struct {
    const char *name;                     // what a person types (tc_handle)
    const char *id;                       // what the call carries
    const char *title, *value;            // null or "": not given
    const char *const *choices;           // a setting's values
    int32_t nchoices;
    int64_t size;                         // -1: not known
    uint8_t flags;
} TcRow;
typedef struct {
    const char *list, *of;                // `of`: the query it was read with ("path=/SD", "entry=e0-1"), "" none
    const TcRow *row;
    int32_t n;
    uint8_t absent;                       // the board has no such list or did not give it: a word is sent as it was typed
} TcList;
typedef struct {
    const TcOp *op;
    int32_t nops;
    const TcList *list;
    int32_t nlists;
    const char *cwd;                      // the folder, "/" or without a slash at the end
    uint8_t computer;                     // !put, !get and /connect exist
} TcBoard;

// ---- a line -----------------------------------------------------------------------------------------------------------------------------
enum { TC_EMPTY = 0, TC_CALL, TC_OWN, TC_NEED, TC_ERROR };
typedef struct {
    const char *name, *text;              // text null: left out
    uint8_t num;                          // sent as a number
    uint8_t secret;
} TcVal;
typedef struct {
    int32_t kind;
    const TcOp *op;                       // TC_CALL
    const char *own;                      // TC_OWN: the client's own word ("/help", "!cd"); v[] are its arguments, paths of the board resolved
    int32_t n;
    TcVal v[TC_ARGS];
    int32_t wild;                         // the argument with * or ? in its last name, -1 none: the caller calls once for each file (tc_match, tc_json)
    char need[16], of[256];               // TC_NEED
    char msg[320];                        // TC_ERROR: one sentence
    char buf[1536];
    int32_t used;
} TcCall;

int tc_parse(const TcBoard *b, const char *line, TcCall *c);                    // the kind
int tc_json(const TcCall *c, int i, const char *text, char *out, int cap);      // the arguments as a JSON object, with `text` in place of argument i (-1: none); the length, -1 when it does not fit
void tc_mask(const TcBoard *b, const char *line, char *out, int cap);           // the line with **** in place of a password: for the log
int tc_has_secret(const TcBoard *b, const char *line);                          // such a line does not go into a history

// ---- Tab --------------------------------------------------------------------------------------------------------------------------------
enum { TC_NOTHING = 0, TC_DONE, TC_WANT, TC_LOCAL };          // TC_WANT: a list is missing (need, of); TC_LOCAL: a file of the computer, the caller completes it
typedef struct {
    int32_t kind;
    char need[16], of[256];
    char line[TC_LINE];                   // TC_DONE: the new line, the cursor at its end
    const char *cand[TC_CANDS];           // two or more: they are listed
    uint8_t dir[TC_CANDS];
    int32_t n, total;
} TcComp;
int tc_complete(const TcBoard *b, const char *line, TcComp *o);

// ---- texts ------------------------------------------------------------------------------------------------------------------------------
typedef void (*tc_emit)(void *user, const char *line);
int tc_help(const TcBoard *b, const char *topic, tc_emit emit, void *user);     // "" or null: all; 0: no such command
void tc_row_line(const char *list, const TcRow *r, char *out, int cap);         // a row of a list in the log
void tc_size(int64_t v, char *out, int cap);                                    // 170 KB, 11 GB

// ---- helpers both clients need ---------------------------------------------------------------------------------------------------------
int tc_path(const char *cwd, const char *in, char *out, int cap);               // a full path, "." and ".." gone; 0: too long
int tc_match(const char *pattern, const char *name);                            // * and ?, letter case does not count
void tc_handle(const char *list, const char *id, const char *file, const char *name, char *out, int cap);      // what a person types for a row
int tc_leaves(const char *op);                                                  // another program runs on the board afterwards: the client waits for it

#ifdef __cplusplus
}
#endif
#endif
