// The applications a core has on its medium (T104.3 D6, T104 D9.4): "<core folder>/apps/*.u2a", where the core folder is the one beside the .cor (T148:
// "/SD/cores/trx64u/" for "/SD/cores/trx64u.cor") or, for a start without a .cor (JTAG, ue2emu), "<cores folder of the root>/<core name>/apps" on each root. After them
// the folder every core reads (T180 D9, APP_SHARED_FOLDER): "<dir of the .cor>/apps" ("/SD/cores/apps"), else "<cores folder of the root>/apps". What is
// used now and then - the cartridge tools, the monitor, Unzip - is not linked into the application; it is a file here and is loaded when it is opened.
//
// The index reads only what the menu needs, from the header and the menu record of each file, and loads nothing: the image comes into memory when the
// application is opened (apphost.h). The menu record is the application's declaration (T104.3 D0): the entries it puts into the core's menu (file
// actions "Write to Cartridge" on .crt, nodes in the Tools area) and the screens it brings (a route of its own, "APP", with its tabs and the nodes
// anchored "APP/<tab>[/<group>]"). The two halves are told apart here; the first joins the menu merge (contrib.h) like any contributor's, the second is
// merged into a menu of its own when the application is opened.
#ifndef COREAPP_APPINDEX_H
#define COREAPP_APPINDEX_H

#include "ctx.h"
#include "contrib.h"
#include "descrec.h"
#include "libload.h"
#include "libscan.h"
#include "svcjson.h"
#include <string.h>

#define APP_FOLDER "apps"
#define APPS_MAX 8
#define APP_SHARED_FOLDER "apps"          // T180 D9: "<dir of the .cor>/apps" (else "<cores folder of the root>/apps"), read by every core after its own folder; the first of a name counts, so the core's own wins
#define APP_FOLDERS_MAX 20                // the core's own folders and the shared ones: one of each per cores folder, at most two cores folders (T358 D12) on each of five roots
#define APP_PATH_MAX 200
#define APP_WORK_BYTES (64u * 1024u)      // T197 P4: what a running application needs from the heap beside its image (miniz's inflate state and window, a zip directory, buffers)
#define PRG_APPS_MAX 16                   // T228 R21 #14: the <ext>.prg files of the flash's apps folder that the library offers as "Run with App" (FW user_file_interaction.cc:55-76)
#define PRG_APP_OP "files.run_with_app"   // the operation a core registers to take them; a core without it gets no such action
#define APP_AREA "APP"                    // the key of the area an application's own route is made of

// T324 D15: does the file ask to be shown on the page Apps? The packer writes the app.toml entry `apps_page = true` into the manifest (tools/u2a_pack.py),
// which a loader that does not know it only range-checks. No manifest, one that is no flat JSON object or a longer one than the packer's: no.
static inline bool app_wants_apps_page(CoreFile *f, const U2a3Header &h)
{
    char m[64];
    JsonObj o;
    char why[80];
    if (!h.manifest_size || h.manifest_size > sizeof(m) || !f->read(h.manifest_offset, m, h.manifest_size) ||
        json_parse_object(m, (int)strnlen(m, h.manifest_size), &o, why, sizeof(why))) {
        return false;
    }
    const JsonVal *v = o.get("apps_page");
    return v && v->t == J_BOOL && v->b;
}

struct AppEntry {
    char path[APP_PATH_MAX];
    char name[U2A3_NAME_MAX];
    uint32_t version;
    uint8_t residence;                    // U2A3_RES_*
    uint32_t fsize;
    DescRecord *menu;                     // the menu record the file carries; null: none
    uint8_t *menu_bytes;
    LibRecord host;                       // what joins the core's menu: file actions, settings and the nodes anchored in the core's own route
    bool standalone_only;                 // PRG_APP_NEED
    bool cart_only;                       // CART_APP_NEED
    LibRecord screens;                    // the application's own nodes, anchored in "APP"
    LibNodeDecl *nodes;                   // both halves of the node list, host first
    bool has_screens;                     // the record gives the application a route of its own
    bool apps_page;                       // T324 D15: it asks to be shown on the page Apps
    uint32_t base_need;                   // `needs base >= x.y` of the file (major << 16 | minor), 0: none
    bool abi_ok;                          // the file knows this base's major
    uint32_t image_bytes;                 // T197: what the image takes from the heap (image + bss + alignment)
    uint8_t nneeds;                       // the libraries it needs (not "base"), by name and minimum version
    U2a3Need needs[U2A3_NEEDS_MAX];
};

// T324 D16: the rows of the applications on the page Apps (the host's page and the area F6 of a core): one `app.open` row each, with name and version. The strings of
// the rows live here, so the object stays as long as a menu shows them.
struct AppPageRows {
    LibNodeDecl node[APPS_MAX];
    OpBind bind[APPS_MAX][3];
    char name[APPS_MAX][U2A3_NAME_MAX], chip[APPS_MAX][32];
};

class AppIndex {
public:
    AppIndex() : room_(0xFFFFFFFFu), room_ld_(0), n_(0), sig_(0), gen_(0), has_extra_(false) { memset(app_, 0, sizeof(app_)); memset(&extra_, 0, sizeof(extra_)); }
    ~AppIndex() { clear(); }

    // The folders of this core's apps on the media: from the .cor path, else one per root. Returns how many (at most `max`).
    static int folders(const CoreCtx *c, char out[][APP_PATH_MAX], int max);
    // The names and sizes of the *.u2a files in the folders, folded into one number: a stick that came, a file that was copied.
    static uint32_t signature(CoreFs *fs, char folders[][APP_PATH_MAX], int nf);

    // Reads the files again (the old entries go). Each refusal is a line in `log`: a file that is not an application, a menu record that is damaged, a name
    // that two files carry. Never fails as a whole.
    void scan(CoreFs *fs, char folders[][APP_PATH_MAX], int nf, LibLog *log);
    void clear();

    int count() const { return n_; }
    const AppEntry *at(int i) const { return i >= 0 && i < n_ ? &app_[i] : 0; }
    const AppEntry *find(const char *name) const;
    // T324 D16: one rule for the page Apps, the rail, the key F6, the snapshot and the list `apps`: offered, every need met, screens of its own, asks for the page, and this base
    // is new enough for the file.
    bool on_page(const AppEntry &a) const { return offered(a) && page_rule(a); }
    static bool page_rule(const AppEntry &a)
    {
        return a.has_screens && a.apps_page && a.abi_ok && a.base_need <= U2A3_VERSION(U2A_ABI_MAJOR, U2A_BASE_MINOR) && available(a, 0);
    }
    int page_count() const;
    // The rows of the applications on_page, anchored at `anchor`; returns how many.
    int page_rows(const char *anchor, AppPageRows *out) const;
    // The same as a contributor of the core's menu (the area F6); null when no application is on the page. Reused by the next call.
    const LibRecord *page_record() const;
    // The next rescan reads the files again, also when no name or size changed (a file replaced by one of the same size).
    void forget() { sig_ = 0; }
    // One file as scan() reads it, for a caller that looks at it; on true the caller gives it back with drop_entry.
    static bool read_file(CoreFs *fs, const char *path, AppEntry &a, LibLog *log);
    static void drop_entry(AppEntry &a);
    // An application file from anywhere on the media (opened in the Library): read, and kept as an entry of its own until the next scan. Null: it is not usable (log).
    const AppEntry *adhoc(CoreFs *fs, const char *path, LibLog *log);
    uint32_t signature() const { return sig_; }
    // Counts the scans: who built something from the entries compares it, whoever had the folders read again (the loop, app.open, app.add).
    uint32_t generation() const { return gen_; }

    // ---- what an application needs (base 4.0, T239.3 D58: the base loads no library file; a need is met by an export of the libraries the app is linked with)
    // Does an application fit the loader window (the heap the board can give, `room`) with APP_WORK_BYTES? A need no linked export answers: no. `ld` is not asked
    // any more (no library is loaded on demand) and may be null.
    bool fits(const AppEntry &a, uint32_t room, const LibLoader *ld) const;
    // Is every library export the application needs linked (LibLoader::find_export, at exactly the major of the need)? The menu lists the actions of such an
    // application whatever the room is (D9); the memory is checked at the press, by prepare_open.
    static bool available(const AppEntry &a, const LibLoader *ld);
    // The bytes `a` takes from the heap now: image + APP_WORK_BYTES. False: a need no linked export answers (*need is not set).
    static bool need_bytes(const AppEntry &a, const LibLoader *ld, uint64_t *need);
    // The room and loader the menu merge sees (D9: the room no longer hides anything).
    void set_room(uint32_t room, const LibLoader *ld) { room_ = room; room_ld_ = ld; }
    // Every need of `a` is answered by a linked export; false and a sentence in err (the application, the name and the version) if one is not.
    bool needs_linked(const AppEntry &a, char *err, int errlen) const;
    // At the press: `a` has to fit `ld->room()` (false and "Not enough memory for <app> (needs N KB, M KB free)." in err), then needs_linked.
    bool prepare_open(CoreFs *fs, LibLoader *ld, const AppEntry &a, char *err, int errlen) const;

    // The contributors for the menu merge: one per application whose record has something for the core's menu (rank CR_APP, by name).
    // At most APPS_MAX + 1 contributors (the applications, then the flash's .prg apps).
    int contributors(Contributor *out, int max) const;
    // T228 DC1: under the MultiCore host the applications that need PRG_APP_NEED are not offered. Set before scan().
    void set_multicore(bool mc) { multicore_ = mc; }
    // The applications that need CART_APP_NEED (the cartridge tools call that service unchecked) are offered only where the core gives it. Set before scan().
    void set_cart_port(bool on) { cart_ = on; }
    // Whether this core offers the application at all (the two needs above); the menu and AppHost::request both ask.
    bool offered(const AppEntry &a) const { return !(a.standalone_only && multicore_) && !(a.cart_only && !cart_); }
    // T228 R21 #14: "Run with App" is offered for a file when <flash>/apps/<its extension>.prg exists (prg_action). Set before scan(), and only when the core registered PRG_APP_OP.
    void set_prg_apps(bool on) { prg_on_ = on; }
    // The action "Run with App" for a file as it is listed, null when there is none (see appindex.cc). The object is reused by the next call.
    const FileAction *prg_action(CoreFs *fs, const char *name, uint64_t size, bool dir);

private:
    uint32_t room_;
    const LibLoader *room_ld_;
    AppEntry app_[APPS_MAX];
    int n_;
    uint32_t sig_;
    uint32_t gen_;
    AppEntry extra_;
    bool has_extra_;
    mutable AppPageRows page_rows_;       // page_record()
    mutable LibRecord page_rec_;
    bool multicore_ = false;
    bool cart_ = false;
    bool prg_on_ = false;
    char prg_dir_[40] = "";
};

// A LibSource over a CoreFile (the file stays open as long as the source is used).
class CoreFileSource : public LibSource {
public:
    explicit CoreFileSource(CoreFile *f) : f_(f) { }
    uint32_t size() { return (uint32_t)f_->size(); }
    bool read(uint32_t offset, void *dst, uint32_t n) { return f_->read(offset, dst, n); }

private:
    CoreFile *f_;
};

#endif
