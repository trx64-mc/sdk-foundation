// T352: F8 tab 5 Network drives as the core runs it. The page is the list of drives (one row each: name, kind, server, state) and the row that adds one; the keys are the
// registries' (A add, DEL remove after a question, RETURN change) and T tests the connection. What a drive is, where the list is kept and how a connection is made belongs to
// the board (netdrive_store.h); this file only reaches it through the table HcNdAccess that the host application gives at start, so a screen without a board (the bench, the
// menu simulator) has an empty list and says so. No LVGL, no FreeRTOS, no key wait of its own: the entry and choice pages are the job of host_core_flow_wifi.cc.
#ifndef HOST_HOSTCORE_ND_H
#define HOST_HOSTCORE_ND_H

#include <stdint.h>

#define HC_ND_MAX 8                 // netdrive.h NETDRIVE_MAX (the board's file checks it)

enum { HCND_NFS = 1, HCND_SMB = 2 };
enum { HCND_UNTRIED = 0, HCND_OK = 1, HCND_OFFLINE = 2 };       // what a row shows as its state

// A drive as the page shows it: never a password (has_password says that there is one).
struct HcNdRow {
    char name[24];
    int type;                       // HCND_*
    char server[64];
    char path[128];                 // the share or export, and a folder below it
    char user[48];
    bool read_only;
    bool connect_at_start;
    bool has_password;
    int state;                      // HCND_*
    char why[112];                  // the sentence of the last failure ("Login refused: ..."), "" when there is none
};

// A drive as the entry pages fill it. The password is typed once and goes to the store; pw_mode says what to do with it when a drive is changed.
enum { HCND_PW_KEEP = 0, HCND_PW_NEW = 1, HCND_PW_NONE = 2 };
struct HcNdForm {
    HcNdRow row;
    char password[48];
    int pw_mode;
};

// The board's side (hostapp.cc gives it with hc_nd_install; null members are "not available").
struct HcNdAccess {
    int (*list)(HcNdRow *out, int max);                                          // the drives that are set up, in order
    bool (*save)(const HcNdForm *f, int at, char *why, int n);                   // at -1: add; else replace drive `at` (a changed name renames it)
    bool (*remove)(int at, char *why, int n);
    bool (*test_start)(const HcNdForm *f, int at);                               // connects on a task of its own; at >= 0 the drive's own password when pw_mode is KEEP
    int (*test_poll)(char *text, int n);                                         // 0 still running, 1 connected, 2 failed (text says why and what to do)
};
void hc_nd_install(const HcNdAccess *a);
void ndaccess_install(void);                                // the board's table (ndaccess_board.cc)

void hc_nd_refresh(void);                                   // the list is read again (the tab opens, a drive was saved or removed, a test ended)
int hc_nd_count(void);
const HcNdRow *hc_nd_row(int i);
void hc_nd_value(const HcNdRow &r, char *out, int n);       // the value column of a row: four cells split by a tab, "NFS", "nas", "read-write", "Ready" (the screen puts them in columns)
void hc_nd_help(const HcNdRow &r, char *out, int n);        // the line under the list for the selected row
bool hc_nd_available(void);
const char *hc_nd_unavailable(void);                         // the sentence for a screen without drives

bool hc_nd_save(const HcNdForm &f, int at, char *note, int n);          // added or changed; the note says what came of it
bool hc_nd_remove_ask(int i, char *q, int n);
bool hc_nd_remove(int i, char *note, int n);
bool hc_nd_test(int i, char *note, int n);                  // starts the test of drive i; false and the note when it cannot start
bool hc_nd_poll(char *note, int n, bool *ok);               // the screen's loop: true once when a started test has an answer (the note says it)
bool hc_nd_testing(void);
void hc_nd_form_of(int at, HcNdForm *f);                    // at -1: the start values of a new drive; else drive `at`

#endif
