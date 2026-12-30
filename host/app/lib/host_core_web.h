// T360: the page's reads of the host's own models (host_core_web.cc), on the UI task.
#ifndef HOST_HOSTCORE_WEB_H
#define HOST_HOSTCORE_WEB_H

// The ROM needs of the core file at `cor_path` (from its record) and which of them the medium has in <core>/roms/: JSON, the length, -1 when it does not fit; *status 200 or an error.
int hc_web_roms_json(const char *cor_path, char *out, int cap, int *status);

int hc_web_roms_list(const char *cor_path, int from, char *out, int cap);   // the same rows as /v1/list/roms
bool hc_web_put_source(int r, char *out, int cap, int *p);    // the members of registry r / of network drive i, without the braces; false: no room
bool hc_web_put_drive(int i, char *out, int cap, int *p);

bool hc_web_set_tab(const char *field, int *tab);       // F8's tab (0..4) of a settings field; false: on none
const char *hc_web_tab_title(int tab);
int hc_web_set_data(int tab, char *out, int cap);          // the data boxes above the rows of the board's tab (made by the functions that fill the board's own), as `,"data":{...}` (0: none, -1: no room)
int hc_web_set_order(char *out, int cap);                // the rows of F8 tab by tab in the board's own order, as the member "order" of the page's settings (JSON, the length, -1: no room)

#endif
