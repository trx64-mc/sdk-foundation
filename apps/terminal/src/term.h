// The terminal on the board (T386 3.4): the log, the command line and its history, the panels, and what a typed line does. No call of LibApi in here: what the terminal needs from the
// board is the table TermPort, so a test runs the same code on the computer. Two tasks use it: the menu's (term_key, term_render, term_sig), which never waits, and the application's
// own (term_step), which reads the line, asks the board through api->svc and writes the log.
#ifndef TERMINAL_TERM_H
#define TERMINAL_TERM_H

#include <stdint.h>

enum { TERM_COLS = 80, TERM_ROWS_MAX = 40, TERM_ROWS_MIN = 24, TERM_LOG = 500, TERM_HISTORY = 50 };
// the row's colour, as textgrid.h numbers them
enum { TA_NORMAL = 0, TA_ECHO = 3, TA_ERR = 4, TA_PROMPT = 5, TA_SEP = 7, TA_HINT = 8 };
// the keys (api.md 9.6.8)
enum {
    TK_CTRL_D = 0x04, TK_DEL = 0x08, TK_TAB = 0x09, TK_RETURN = 0x0D, TK_STOP = 0x11, TK_DOWN = 0x12, TK_HOME = 0x13, TK_CTRL_U = 0x15, TK_ESC = 0x1B, TK_RIGHT = 0x1D,
    TK_LARROW = 0x60, TK_DELETE = 0x7F, TK_UP = 0x91, TK_PGUP = 0x92, TK_CLEAR = 0x93, TK_INSERT = 0x94, TK_PGDN = 0x95, TK_END = 0x96, TK_LEFT = 0x9D, TK_CTRL = 0x1F8
};

struct TermPort {
    void *user;
    int (*request)(void *user, const char *method, const char *address, const char *body, char *out, int cap, int *status);     // svc_local.h
    int (*event)(void *user, char *out, int cap);
    uint32_t (*ms)(void *user);
    void (*sleep)(void *user, uint32_t ms);
    void (*lock)(void *user);
    void (*unlock)(void *user);
    bool (*stop)(void *user);                    // the application is asked to end
    void *(*alloc)(void *user, uint32_t n);
    void (*release)(void *user, void *p);
    void (*close)(void *user);                   // asks the base to close the terminal; any task, returns at once
};

struct Term;

Term *term_new(const TermPort *port, int rows);          // null: no memory
void term_free(Term *t);
void term_step(Term *t);                                 // one piece of work of the application's task: connect, a line, a completion, or a look at the board
void term_key(Term *t, int key);
int term_rows(const Term *t);
void term_render(Term *t);                               // builds the rows; then term_line, term_attr, term_cursor
const char *term_line(const Term *t, int row);
int term_attr(const Term *t, int row);
void term_cursor(const Term *t, int *x, int *y);
uint32_t term_sig(const Term *t);                        // another value: something to draw

// for the tests: the log as one text, a line each
int term_log_text(const Term *t, char *out, int cap);

#endif
