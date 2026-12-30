// The web page's reads (T360 B/3): /v1/web/menu, /v1/web/fs/volumes, /v1/web/fs/list. Pure, so a test drives them without a board; webnet.cc routes to them, the
// files come through the seam below (webui.cc sets the host's FileManager, a test sets a stand-in). The writes are ops of the UI service (hostdomain.cc, "web.*").
#ifndef HOST_WEBAPI_H
#define HOST_WEBAPI_H

#include "webui.h"
#include "hostfs.h"

// The revision of the boot menu as the page lists it: a hash of the behaviour, the default and every entry's name, path, state and configs in order. The page reads the list again when the
// number in the board's snapshot ("mrev") is not the one of its list.
unsigned webapi_snap_rev(const WebSnapshot *s);
void webapi_make_id(int i, const char *path, char out[16]);
// The id the page uses for entry i: "e<i>-<hash of the path, 4 hex>". The index alone is not an identity after a move; the path hash alone is not one when a file has several entries.
void webapi_entry_id(const BootCfg *c, int i, char out[16]);
int webapi_find(const BootCfg *c, const char *id);          // the entry's index when the index and the path still match, else -1

// A path of the page (a drive and folders, "/SD/cores"): no "..", no "//", no control byte, at most 200 bytes, one leading slash. `out` is the same path without a trailing slash ("/" stays).
bool webapi_path_ok(const char *path, char *out, int max);

// The value of `key` in a query string, percent-decoded ('+' is a space); false when the key is not there.
bool webapi_qfield(const char *q, const char *key, char *out, int max);

// A 64-bit number as decimal text: the board's printf has no %llu (it prints the characters), so every size goes through here.
inline void webapi_u64(char *out, unsigned long long v)
{
    char t[24];
    int n = 0;
    do {
        t[n++] = (char)('0' + (int)(v % 10));
        v /= 10;
    } while (v);
    int i = 0;
    while (n) {
        out[i++] = t[--n];
    }
    out[i] = 0;
}

struct WebFs {
    int (*media)(HostDirEntry *out, int max);                                                       // hostfs_media
    int (*page)(const char *path, const char *after, bool after_dir, HostPageEntry *out, int n, int *total);      // hostfs_page: constant memory, any folder size
    void (*why)(const char *path, char *out, int n);                                                // hostfs_why
    bool (*model)(int kind, const char *query, char *out, int cap, int *status, int *n);             // the host's own models on the UI task (hostapi_web_read); false: the board is busy
    bool (*icon)(const char *path, uint8_t *out, uint32_t *tag);                                    // the 2048 bytes of a core's icon (RGB565, 32x32); *tag changes when the file does (size, date); null: no icons
    bool (*settle)(const char *path);                                                               // webfile_settle: an entry that a cut upload left is put right (true: the folder changed); null: none
};
void webapi_set_fs(const WebFs *fs);

const WebFs *webapi_fs(void);
struct HostPageEntry;
// One item of a list as JSON, the same for the page's address and /v1/list (T389 3.2); false: it does not fit.
bool webapi_put_entry(const WebSnapshot *s, int i, char *out, int cap, int *p);
bool webapi_put_volume(const char *name, char *out, int cap, int *p);
bool webapi_put_file(const HostPageEntry &e, char *out, int cap, int *p);
// n entries of a folder behind `after`, cut uploads put right first; below 0: it cannot be read.
int webapi_read_folder(const char *path, const char *after, bool adir, HostPageEntry *e, int n, int *total, bool *cut);

// Each returns the JSON length, -1 when it does not fit, and sets *status (200, 400, 404, 503: the words are in the JSON `why`).
int webapi_menu(const WebSnapshot *s, char *out, int cap, int *status);
// GET /v1/web/icon?id=<entry id>: the icon of the entry's file as 2048 bytes in `out`. Returns 2048 with *tag, 0 when the entry has no icon (404), -1 not an entry of this menu (404), -2 no
// files on this host (503).
int webapi_icon(const WebSnapshot *s, const char *query, uint8_t *out, uint32_t *tag);
// GET /v1/web/registry (the kept list; F5 reads the registries), /v1/web/roms?id=<entry id>, /v1/web/settings: the host's own models (F5, a core's ROM needs against the medium, F8's rows), read on the UI task. kind: 1, 2, 3
// (hostdomain.h HWR_*). The JSON length, -1 when it does not fit; *status 200, 404 (no such entry), 503 (the board is busy or the host offers none).
int webapi_model(const WebSnapshot *s, int kind, const char *query, char *out, int cap, int *status);
int webapi_volumes(char *out, int cap, int *status);
int webapi_list(const char *query, char *out, int cap, int *status);        // path=, after= and adir=1 (the last entry of the page before; none: the top), n= (at most 100)

#endif
