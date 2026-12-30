// The text format of <name>.cfg (T93 D10): Gideon's .cfg format, so his tools read the file and the keys keep their
// meaning - "[Store name]" on a line, then "Item text=Value" lines (an enum item's value is its label, a number its
// decimal digits). This is the part of vendor/gideon/software/userinterface/configio.cc that a core application needs, written
// for this code (own parser, no Config* classes). Pure.
#ifndef COREAPP_CFGFILE_H
#define COREAPP_CFGFILE_H

// Calls item(user, store, key, value) for every "key=value" line inside a "[store]" section; comment lines (# ;), blank
// lines and lines outside a section are skipped. Spaces around the key and the value are ignored, CR is ignored. Lines longer than
// 255 characters and values longer than 199 are skipped as a whole (they are not valid items). Returns the number of items passed.
typedef void (*cfg_item_cb)(void *user, const char *store, const char *key, const char *value);
int cfgfile_parse(const char *text, int len, cfg_item_cb item, void *user);

// Appends "[store]\n" to out[*pos] (never past max); false when it does not fit. A section is closed with a blank line.
bool cfgfile_begin(char *out, int max, int *pos, const char *store);
bool cfgfile_item(char *out, int max, int *pos, const char *key, const char *value);
bool cfgfile_end(char *out, int max, int *pos);

// T299 D15: the section "[store]" of a whole file text[0..len) (the store's name compared without case, spaces and CR after the ']' ignored): its first byte (the
// '[') in *start and the byte after its last line in *end. False when the text has no such section. The host's store (hostcfg.cc) finds its section with it.
bool cfgfile_section(const char *text, int len, const char *store, int *start, int *end);
// T299 D15: sets one item of a whole file in place: the line "key=..." of "[store]" (the key compared without case, outer spaces ignored) is written again as
// "key=value", else the line goes after the section's last item, else the section is added at the end of the text ("[store]", the line, a blank line). Every other
// line stays as it is. text holds *len bytes and room for max with its 0; false (nothing changed) when the result would not fit. The updater marks the host's
// update occasion with it ([Setup] Wizard=update in host.cfg): the updater's copy of this file is the same file (tests/hostapp/run_hostcfg.sh compares them).
bool cfgfile_set(char *text, int *len, int max, const char *store, const char *key, const char *value);

// Gideon's comparison of an enum label: case-insensitive, outer spaces ignored (" ~45" equals "~45").
bool cfgfile_label_equal(const char *a, const char *b);
// The same after a trailing note in brackets is cut from each ("Auto (1280 x 720 from host)" is "Auto"): a label that carries a note which changes with the
// machine (the Picture item's Auto, T164 D10c) is still found by the label a .cfg, a web page or an older release stored. A second pass after the exact one.
bool cfgfile_label_head_equal(const char *a, const char *b);

#endif
