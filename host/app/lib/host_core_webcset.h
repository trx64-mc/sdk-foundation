// T360 E: the settings of a core as its own description record names them (record 6 of the .cor, read by the SDK's descrec_parse), against the text of a
// <name>.cfg or a config. Pure: no file, no board. Generic: nothing here names a core (T192 D24); the rows, the choices and the rules are the record's.
#ifndef HOST_HOSTCORE_WEBCSET_H
#define HOST_HOSTCORE_WEBCSET_H

#include "descrec.h"

// Why a setting cannot be edited on the page ("" when it can): a list that the running core fills (pick), a row the core shows only while its state says so (show_state),
// a value a running core may override (lock_state), a file or folder that is picked on the board, a secret.
const char *webcset_why_ro(const Setting &s);

// One setting's saved state, read from the file's text: `saved` (the file holds a value), `cur` (the choice in force: the saved one, else the record's default; -1 when the saved text
// is none of the choices), `text` (a text setting's value; a choice's raw text when cur is -1; never a secret's).
struct WebCsetVal {
    int16_t cur;
    bool saved;
    char text[104];
};
// Fills out[0..n) for the record's settings (n = d.ncsettings, 0 when the core has no store); `text` may be null (nothing saved yet: every row shows its default). Returns n, -1 without memory.
int webcset_values(const DescRecord &d, const char *text, int len, WebCsetVal *out);
// The value as the two displays show it (a choice's label, the text, "Set" / "Not set" for a secret).
void webcset_show(const Setting &s, const WebCsetVal &v, char *out, int cap);
// The line under a row: why it cannot be changed (`ro`, when not empty, is the reason for the whole list), else when it takes effect and which host setting applies while nothing is saved.
const char *webcset_note(const Setting &s, const char *ro);

// Sets `key` to `value` in `text` (len bytes, room for max with its 0): the key has to be a setting of the record the page may edit, a choice's value one of its labels (written as the
// record spells it), a text at most the setting's length with no control character. Every other line of the file (mounts, unknown keys, hidden settings, comments) stays.
// 0 done; 400 a value the setting does not take; 403 a setting the page may not edit (why says why); 404 no such setting; 413 the file does not hold it.
int webcset_set(const DescRecord &d, char *text, int *len, int max, const char *key, const char *value, const char **why);

// The value saved for `key` in the store's section ("" when the file has none); true when it is there.
bool webcset_value(const DescRecord &d, const char *text, int len, const char *key, char *out, int cap);

#endif
