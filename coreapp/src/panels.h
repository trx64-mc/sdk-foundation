// T389 3.6 (D10, D11): the status panels of a core or of the host, and the description a core's .cor carries of them and of its own operations (record 12, COR_PART_UI).
// Pure: no board code. The host links its own panels as a table (host/app/panels.toml, panels_host.inc); a core's come from its desc.toml ([[panel]], [[command]]).
#ifndef COREAPP_PANELS_H
#define COREAPP_PANELS_H

#include <stdint.h>
#include "svc.h"

#define PANELS_MAX 6
#define PANEL_ROWS_MAX 6
#define UIX_COMMANDS_MAX 64
#define UIX_MAX_SIZE 8192

struct PanelRow {
    const char *label;
    const char *name;                     // a state's name, or a setting's key
    bool setting;
    uint8_t hex;                          // > 0: the value is a number, shown in hex with this many digits
};
struct PanelDef {
    const char *title;
    int nrows;
    PanelRow row[PANEL_ROWS_MAX];
};

// The value of a row now, or null. The text may stand in `buf`.
typedef const char *(*PanelValueFn)(void *user, const PanelRow &r, char *buf, int n);
// The list `panels`: {"name":"panels","items":[{"title":..,"rows":[{"label":..,"value":..|null}]}],"next":N|null}. A path is shown as the file's name. The length, -1 when not even
// an empty list fits.
int panels_list(const PanelDef *p, int np, PanelValueFn value, void *user, int from, char *out, int cap, int *status);

// Record 12 as tools/descrec.py writes it: the line "trxui 1", then lines of fields parted by tabs: "panel <title>", "row <label> s|k <name> <hex>" (s a state, k a setting's key),
// "command <op> <title> <help> <word>". The text is cut up in place and has to stay.
struct UiExtra {
    int npanels;
    PanelDef panel[PANELS_MAX];
    int ncommands;
    OpDesc command[UIX_COMMANDS_MAX];
};
// 0, or -1 with the reason. `text` has to end with a 0 byte.
int uix_parse(char *text, UiExtra *out, char *why, int whylen);

// What the running core's record 12 said; uix_load takes a copy of the bytes, tells the service the operations' descriptions (svc_describe) and replaces what was loaded before.
// 0, or -1 with the reason (then nothing is loaded).
int uix_load(const void *bytes, int n, char *why, int whylen);
const UiExtra *uix_loaded();              // null: the core has none

#endif
