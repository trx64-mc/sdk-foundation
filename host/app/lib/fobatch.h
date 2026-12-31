// Copy, move and delete of a list of files and folders of one folder (T393): the one engine of the File Browser's keys, the page and files.copy / .move / .delete; a single path is
// a list of one. Pure code over FoFs and hostfs_page's shape, so tests/hostapp/test_fileops.cc runs it on a RAM disk. The rules per file are fileops.cc's.
//
// scan() looks at everything before anything is changed: each name of the list, and for a folder its whole tree (the shared walk, fowalk.h; the board gives it hostfs_page_all, so
// the hidden files are copied, moved and deleted with the rest). A folder that holds a file of the
// host, that cannot be read to its end, that is too deep, or that would go into itself is refused as a whole. step() then does at most one file (or one folder) per call.
#ifndef HOST_FOBATCH_H
#define HOST_FOBATCH_H

#include "fileops.h"
#include "fonames.h"
#include "fowalk.h"

enum FbKind { FB_COPY = 0, FB_MOVE, FB_DELETE };
enum FbStep { FB_MORE = 0, FB_ASK, FB_DONE };
enum FbAnswer { FB_YES = 0, FB_NO, FB_ALL };

// Why this path is not copied, moved or deleted; null: it may be. The rules of the File Browser for one file.
const char *fb_refuse(const char *path, int kind);
// The boot menu entries whose file is `path`, or lies below it (a folder); their indices into `idx` (BOOT_MAX), each once: a set over calls.
void fb_refs(const BootCfg &cfg, const char *path, bool folder, bool *hit);

struct FbHooks {
    void *ctx;
    void (*file)(void *ctx, int k, int n, const char *name);             // before a file's work: file k of n
    FoProgress progress;                                                 // of that file; non-zero stops the job
    void (*did)(void *ctx, const char *src, const char *dst, bool folder, bool ok);     // something was written or removed (also in part): src, and dst (0: a delete)
};

class FoBatch {
public:
    FoBatch();
    ~FoBatch();
    void begin(int kind, const char *from, const char *to, const char *as = 0);   // the folder the names are in, the target folder (copy, move), the name there for a list of one
    bool add(const char *name);
    bool scan(FoFs &fs, FoPageFn page);                                  // false: no memory
    void refuse(int i, const char *why);                                 // after scan(): item i is left out, `why` a static sentence

    FbStep step(FoFs &fs, uint8_t *buf, uint32_t buflen, const FbHooks &h);
    void answer(int a);                                                  // FbAnswer, after FB_ASK
    const char *ask_path(void) const { return ask_dst; }                 // the file that is there
    void stop(void);                                                     // the person stopped: the rest is left out

    // ---- what the list is, after scan() ----
    int kind(void) const { return op; }
    int items(void) const { return ni; }
    int doable(void) const;                                              // the items that are not refused
    void refusal(char *out, int n) const;                                // the sentence of the first refused name ("" when none is)
    int files(void) const { return nfiles; }                             // the files of the items that are not refused
    bool one_file(void) const;                                           // a list of one that is no folder: the old questions and sentences
    const char *name_of_item(int i) const { return names.at(i); }
    bool item_dir(int i) const;
    void item_path(int i, char *out, int n) const;

    // ---- what happened ----
    int done;                        // files (and empty folders) copied, moved or deleted
    int left;                        // ... and not
    bool cancelled, stopped;
    FoResult first;                  // why the first one was left out (FO_OK: `first_text` says it)
    const char *first_text;          // 0: fo_text(first)
    char first_name[64];             // ... and which one
    FoPlan first_plan;               // of `first`: FO_ERR_NOROOM's numbers
    FoNames failed;                  // the names of the list that are not done

private:
    struct Item;
    struct Entry;
    static bool walked(void *ctx, const char *path, bool dir, uint64_t size);
    bool push(const char *rel, bool dir, uint64_t size);
    void join_src(const char *rel, char *out, int n) const;
    bool join_dst(const char *rel, char *out, int n) const;              // false: longer than a path may be
    void leave(int item, int count, const char *name, FoResult r, const char *text, const FoPlan *plan);
    void next(void);
    void halt(void);
    bool start(FoFs &fs, const FbHooks &h);
    void finish(FoFs &fs, const FbHooks &h);
    FbStep file(FoFs &fs, uint8_t *buf, uint32_t buflen, const FbHooks &h);

    int op;
    char from[FO_PATH_MAX], to[FO_PATH_MAX], as[256];
    FoNames names;
    Item *item;
    Entry *ent;
    int ni, ne, cent;
    char *pool;                      // the entries' paths below `from`
    uint32_t pn, cpool;
    int nfiles, fileno_, it, ei;
    bool started, all, yes, no, oom;
    int walking;                     // scan(): the item the walk belongs to
    bool host_inside, deep;
    char skip[FO_PATH_MAX];          // a folder below which nothing is done (its target is a file)
    char ask_dst[FO_PATH_MAX];
};

// `name` in at most `room` characters: its end behind "..." when it is longer (a file's end says more than its start). out holds n.
void fb_tail(const char *name, int room, char *out, int n);
// A menu entry's name in a question: its start, at most 27 characters (a title's start says which it is).
void fb_entry_name(const char *name, char *out, int n);
// The question before a delete (D5): `again` the board's ("DEL again deletes ..."), else the page's and the call's ("Delete ...?"). After scan().
// The question fits `n` with its last words: the name gives way.
void fb_delete_question(const FoBatch &b, const BootCfg &cfg, bool again, char *out, int n);

#endif
