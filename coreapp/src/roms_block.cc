// The ROM block (T354 step 2): where a core's ROM files are found (romfind.cc, romset.cc), the person's choice per role, the start's wait for them and what a reload, a reset and a new choice do with them. The kernel names none of it:
// it walks the table (libtab.h) for the rows (BS_ROMS) and the operations (BS_ROMS, BS_ROMSET) and asks the table "roms" (romapi.h RomsApi) for everything else. This file is the part a native unit links as it is.
// What the block does not do: the hold and the release of the machine, the reset, the settings into the registers, the flush of the media before a reset (the kernel's boot.cc), and the posting of an operation's result.
#include "bootroms.h"
#include "romapi.h"
#include "romset.h"
#include "ops_glue.h"
#include "exec.h"
#include "corefolder.h"
#include "romsum.h"
#include <stdio.h>
#include <string.h>

// T311 D1: the file the person chose for each role, from the settings' rows "ROM <role>" (rom_choice_extend); "" is Auto. names[i] is spec i's, the pointers are what rom_scan takes.
struct RomChoices {
    char name[ROMS_MAX][ROM_CHOICE_MAX];
    const char *ptr[ROMS_MAX];
};

static void read_choices(CoreCtx *c, RomChoices *ch)
{
    const CoreDesc *d = c->desc;
    for (int i = 0; i < ROMS_MAX; i++) {
        ch->name[i][0] = 0;
        ch->ptr[i] = ch->name[i];
    }
    for (int k = 0; c->settings && k < c->desc->nsettings; k++) {
        const Setting &s = d->settings[k];
        const int i = rom_choice_is(s) ? rom_choice_spec(d, s) : -1;
        if (i < 0 || i >= ROMS_MAX) {
            continue;
        }
        const char *t = c->settings->text(k);
        while (*t == ' ') {
            t++;
        }
        snprintf(ch->name[i], sizeof(ch->name[i]), "%s", t);
        for (size_t l = strlen(ch->name[i]); l && ch->name[i][l - 1] == ' '; l--) {
            ch->name[i][l - 1] = 0;
        }
    }
}

static char g_note[ROMS_MAX][100];                // what the last scan said about each role's choice: "" or why the chosen file was not used
static char g_loaded[ROMS_MAX][ROM_CHOICE_MAX];   // the choices the ROMs now in the machine were put for
static uint32_t g_rom_gen;
static char g_version[ROMS_MAX + 1][ROMSUM_LABEL]; // T378: the label of the known dump each role's file in the machine is (the last one: the ROM set's member), "" none

static void note_version(const CoreDesc *d, int i, const uint8_t *data, uint32_t size)
{
    const char *l = data ? romsum_label(d->rom_sums, d->nrom_sums, i < ROMS_MAX ? i : ROMSUM_SET, data, size) : 0;
    snprintf(g_version[i], sizeof(g_version[i]), "%s", l ? l : "");
}

const char *rom_version(const CoreDesc *d, const Setting *s)
{
    const int i = s ? rom_choice_spec(d, *s) : ROMS_MAX;
    return i >= 0 && i <= ROMS_MAX ? g_version[i] : "";
}

// The one scan of a core's ROM files with the person's choices (T311): the start, a reload, the F8 status and the flash check all read the same choice.
RomStatus rom_scan_chosen(CoreCtx *c, RomResult *res, char *msg, int msglen)
{
    const CoreDesc *d = c->desc;
    char own[96];
    RomChoices ch;
    read_choices(c, &ch);
    RomStatus st = rom_scan(c->fs, d->folder, d->roms, d->nroms, res, msg, msglen, c->board ? c->board->rom_dir : 0, rom_own_dir(c->cor_path, own, sizeof(own)) ? own : 0, ch.ptr);
    for (int i = 0; i < ROMS_MAX; i++) {
        snprintf(g_note[i], sizeof(g_note[i]), "%s", i < d->nroms ? res[i].fell : "");
    }
    return st;
}

const char *rom_choice_note(const CoreDesc *d, const Setting &s)
{
    const int i = rom_choice_spec(d, s);
    return i >= 0 && i < ROMS_MAX ? g_note[i] : "";
}

// T311 D2: the rows of a role's list, as picklist.h reads them (value TAB label TAB right): "Auto" first (the empty value), then every file of the core's roms folder whose size is one of the
// role's sizes, under any name. Made again when `fresh`, else the last one made is handed back. T378: a known dump of the role shows its version before the size; the files are read for it
// when the list is made, at most CHOICE_HASH bytes of them (a folder of many large files opens as fast as before, its last rows then show the size alone).
#define CHOICE_CANDS 48
#define CHOICE_HASH (1u << 20)
const char *rom_choice_list(CoreCtx *c, int setting, bool fresh)
{
    static char text[CHOICE_CANDS * 170 + 32];
    static int made = -1;
    const CoreDesc *d = c->desc;
    const int i = rom_choice_spec(d, d->settings[setting]);
    if (i < 0) {
        return "";
    }
    if (!fresh && made == setting) {
        return text;
    }
    static RomCand cand[CHOICE_CANDS];
    char own[96];
    const bool own_dir = rom_own_dir(c->cor_path, own, sizeof(own));
    const int n = rom_candidates(c->fs, d->folder, d->roms[i], c->board ? c->board->rom_dir : 0, own_dir ? own : 0, cand, CHOICE_CANDS);
    uint32_t bufmax, hashed = 0;
    uint8_t *buf = rom_scratch(&bufmax);
    const bool sums = own_dir && romsum_has(d->rom_sums, d->nrom_sums, i);
    int w = snprintf(text, sizeof(text), "\tAuto\n");
    for (int k = 0; k < n && w < (int)sizeof(text) - 170; k++) {
        const uint32_t sz = cand[k].size;
        char right[40], path[160];
        const char *ver = 0;
        if (sums && sz <= bufmax && hashed + sz <= CHOICE_HASH) {
            hashed += sz;
            snprintf(path, sizeof(path), "%s/%s", own, cand[k].name);
            ver = c->fs->load(path, buf, bufmax) == (int)sz ? romsum_label(d->rom_sums, d->nrom_sums, i, buf, sz) : 0;
        }
        if (sz && !(sz % 1024)) {
            snprintf(right, sizeof(right), "%s%s%uK", ver ? ver : "", ver && ver[0] ? "  " : "", (unsigned)(sz / 1024));
        } else {
            snprintf(right, sizeof(right), "%s%s%u", ver ? ver : "", ver && ver[0] ? "  " : "", (unsigned)sz);
        }
        char label[48];                               // a long name is cut in the middle for the row (the compact screens have room for about 44 characters); the value keeps the whole name
        const int len = (int)strlen(cand[k].name);
        if (len <= 44) {
            snprintf(label, sizeof(label), "%s", cand[k].name);
        } else {
            char head[24];
            memcpy(head, cand[k].name, 20);
            head[20] = 0;
            snprintf(label, sizeof(label), "%s...%s", head, cand[k].name + len - 21);
        }
        w += snprintf(text + w, sizeof(text) - w, "%s\t%s\t%s\n", cand[k].name, label, right);
    }
    made = setting;
    return text;
}

bool rom_choice_warning(const CoreDesc *d, char *out, int n)
{
    int count = 0;
    out[0] = 0;
    for (int i = 0; i < d->nroms && i < ROMS_MAX; i++) {
        if (!g_note[i][0] || d->roms[i].into || !d->roms[i].put_op) {
            continue;
        }
        if (!count++) {
            snprintf(out, n, "%s: %s", d->roms[i].role, g_note[i]);
        }
    }
    if (count > 1) {
        const size_t l = strlen(out);
        snprintf(out + l, n - l, " (+%d more)", count - 1);
    }
    return count > 0;
}

uint32_t boot_rom_generation()
{
    return g_rom_gen;
}

// What the person chose now differs from what the ROMs in the machine were put for.
static bool choices_stale(CoreCtx *c)
{
    RomChoices ch;
    read_choices(c, &ch);
    for (int i = 0; i < c->desc->nroms && i < ROMS_MAX; i++) {
        if (strcmp(ch.name[i], g_loaded[i]) != 0) {
            return true;
        }
    }
    return false;
}

// T148: a core reads its ROMs from its own folder only. What lies in the old places is copied there first (rom_import: it does nothing once
// every spec has its file), then the folder is scanned. Without a .cor path (a developer start) the old search over the roots stays.
static RomStatus scan_roms(CoreCtx *c, RomResult *res, char *msg, int msglen)
{
    const CoreDesc *d = c->desc;
    char own[96], old[96];
    const char *own_dir = rom_own_dir(c->cor_path, own, sizeof(own)) ? own : 0;
    const char *first = c->board ? c->board->rom_dir : 0;
    if (own_dir) {
        rom_import(c->fs, d->folder, d->roms, d->nroms, own_dir, first, corefolder_old_roms(c->cor_path, old, sizeof(old)) ? old : 0);
    }
    return rom_scan_chosen(c, res, msg, msglen);
}

static uint8_t rombuf[1u << 19];

int boot_put_roms(CoreCtx *c, const RomResult *res, char *msg, int msglen)
{
    const CoreDesc *d = c->desc;
    RomChoices ch;
    read_choices(c, &ch);
    for (int i = 0; i < d->nroms; i++) {
        const RomSpec &s = d->roms[i];
        if (i < ROMS_MAX && res[i].status != ROM_MISSING) {      // T311: the machine's ROM of this role is now the one that choice names (ROM_MISSING: a role put_builtin_rom leaves alone)
            memcpy(g_loaded[i], ch.name[i], sizeof(g_loaded[i]));
            note_version(d, i, 0, 0);
        }
        if (s.into) {                             // T258: a part is put with the image it belongs to
            continue;
        }
        if (res[i].why[0]) {                      // T185 S3: an optional file that was refused: told on the screen's notice line and the console
            printf("[core] %s\n", res[i].why);
            if (!c->notice_pending) {
                snprintf(c->notice, sizeof(c->notice), "%s", res[i].why);
                c->notice_pending = true;
            }
        }
        if (res[i].status != ROM_FOUND) {
            continue;
        }
        if (res[i].hit.size > sizeof(rombuf) ||
            !(res[i].composed ? rom_compose(c->fs, d->roms, d->nroms, i, res, rombuf) : rom_read(c->fs, &res[i].hit, rombuf))) {
            if (res[i].composed) {
                snprintf(msg, msglen, "%s: cannot read the parts of the image in %s (the medium is gone?)", s.role, res[i].hit.dir);
            } else {
                snprintf(msg, msglen, "%s: cannot read %s/%s (the medium is gone?)", s.role, res[i].hit.dir, res[i].hit.name);
            }
            return 1;
        }
        if (i < ROMS_MAX) {
            note_version(d, i, rombuf, res[i].hit.size);
        }
        OpIn in = in_blob("data", rombuf, res[i].hit.size);
        OpResult r;
        int rc = ops_call(c, s.put_op, &in, 1, &r);
        if (rc) {
            snprintf(msg, msglen, "%s", r.msg[0] ? r.msg : "the core did not take the ROM");
            return rc;
        }
        if (res[i].composed) {
            printf("[core] %s: made from its parts in %s (%u bytes)\n", s.role, res[i].hit.dir, (unsigned)res[i].hit.size);
        } else {
            printf("[core] %s: %s/%s (%u bytes)\n", s.role, res[i].hit.dir, res[i].hit.name, (unsigned)res[i].hit.size);
        }
    }
    c->rom_key_loaded = d->rom_key ? d->rom_key(c) : 0;      // T216 D16: what the ROMs now in the machine were chosen by
    struct Bump { ~Bump() { g_rom_gen++; } } bump;      // T396 D5: the pages ask again once the ROM set's member is in too, on every way out
    // the ROM set (T104 5.2): the member the choice names, read like a named file and handed to the base's own placement
    if (d->romset) {
        RomHit hit;
        if (!romset_hit(c, &hit)) {
            snprintf(msg, msglen, "%s not found.", d->romset->role);
            return 1;
        }
        if (hit.size > sizeof(rombuf) || !rom_read(c->fs, &hit, rombuf)) {
            snprintf(msg, msglen, "%s: cannot read %s/%s", d->romset->role, hit.dir, hit.name);
            return 1;
        }
        note_version(d, ROMS_MAX, rombuf, hit.size);
        OpIn in = in_blob("data", rombuf, hit.size);
        OpResult r;
        int rc = ops_call(c, "romset.put", &in, 1, &r);
        if (rc) {
            snprintf(msg, msglen, "%s", r.msg[0] ? r.msg : "the core did not take the ROM");
            return rc;
        }
    }
    return 0;
}

int boot_rom_choice_changed(CoreCtx *c, char *msg, int msglen)
{
    if (!c->started || !c->desc->nroms || !choices_stale(c)) {
        return 0;                                 // not started: the start reads the choice; unchanged: nothing to do
    }
    return boot_cold_reset(c, msg, msglen);       // reloads the ROMs of the new choice (choices_stale) and releases the machine again
}

int boot_put_builtin_rom(CoreCtx *c, const char *put_op, char *msg, int msglen)
{
    bool known = false;
    for (int i = 0; put_op && i < c->desc->nroms; i++) {
        known = known || (c->desc->roms[i].put_op && !strcmp(c->desc->roms[i].put_op, put_op));
    }
    if (!known) {
        snprintf(msg, msglen, "no ROM of this core is put by \"%s\"", put_op ? put_op : "");
        return 1;
    }
    RomResult res[ROMS_MAX];
    if (scan_roms(c, res, msg, msglen) != ROM_FOUND) {
        return 1;
    }
    for (int i = 0; i < c->desc->nroms; i++) {
        if (!c->desc->roms[i].into && (!c->desc->roms[i].put_op || strcmp(c->desc->roms[i].put_op, put_op))) {
            res[i].status = ROM_MISSING;                 // only this one goes in
        }
    }
    return boot_put_roms(c, res, msg, msglen);
}


// Step 4 of the start: scan, put and tell, as often as it takes. msg is the longest sentence (the one of an image that can also be made from its parts names them, T258).
static void roms_start(CoreCtx *c, BootUi *ui)
{
    const CoreDesc *d = c->desc;
    char msg[400];
    RomResult res[ROMS_MAX];
    RomWait wait;
    bool told = false;
    bool refused = false;                         // a ROM set found and refused: told at once, looked at again after 5 s (T104 5.1)
    const bool way_back = boot_offers_return(c);
    char shown[400 + 160];
    while (d->nroms || d->romset) {
        RomStatus st = d->nroms ? scan_roms(c, res, msg, sizeof(msg)) : ROM_FOUND;
        if (st == ROM_FOUND && d->romset) {
            st = romset_scan(c, msg, sizeof(msg));
        }
        if (st == ROM_FOUND) {
            if (d->romset) {
                romset_clear(c);                  // a cold start leaves nothing of the last run in the machine's RAM
            }
            int rc = boot_put_roms(c, res, msg, sizeof(msg));
            if (rc == 0) {
                break;
            }
            st = ROM_BAD_CONTENT;                 // the file was found but did not go in: told like a bad file
        }
        refused = d->romset && st >= ROM_WRONG_SIZE;
        if (wait.step(st, msg)) {
            snprintf(shown, sizeof(shown), "%s%s", msg, way_back ? "\n\nPress RUN/STOP to return to the host menu." : "");
            ui->message("ROM files", shown, true);
            told = true;
        }
        ui->tick();
        for (uint32_t waited = 0, total = refused ? 5000 : wait.delay_ms(); waited < total; waited += 50) {
            if (way_back && ui->leave_asked()) {
                char err[120];
                if (!ui->return_to_host(err, sizeof(err))) {          // it does not come back when it works; the core stays held and the wait goes on
                    snprintf(shown, sizeof(shown), "%s\n\nThe way back did not work: %s", msg, err);
                    ui->message("ROM files", shown, true);
                }
            }
            c->io->delay_ms(50);
        }
    }
    if (told) {
        ui->clear();
    }
}

static bool roms_reload_scan(CoreCtx *c, bool rescan, RomResult *res, char *msg, int msglen)
{
    const CoreDesc *d = c->desc;
    RomStatus st = scan_roms(c, res, msg, msglen);
    if (st == ROM_FOUND && d->romset && rescan) {
        st = romset_scan(c, msg, msglen);
    }
    return st == ROM_FOUND;
}

static void roms_clear(CoreCtx *c)
{
    romset_clear(c);                                  // a cold start: no leftovers in chip, slow and fast RAM
}

// The choice names another file than the machine holds: a ROM set's member (reload_on_change), a role's file (T311 D4) or a setting that chooses the ROM files (T216 D16).
static bool roms_stale(CoreCtx *c)
{
    const CoreDesc *d = c->desc;
    return (d->romset && romset_stale(c)) || (d->nroms && choices_stale(c)) || (d->rom_key && d->rom_key(c) != c->rom_key_loaded);
}

static const char *roms_loaded(CoreCtx *c)
{
    static char text[ROMSET_NAME];
    romset_in_use(c, text, sizeof(text));                          // the member of the ROM set that went into the window, with its version
    return text;
}

// base 3.3 (svc_board.h): a library puts back the ROM of one role of the descriptor, by the put operation that role names
static const ArgSpec put_builtin_args[] = { ARG_STRING("put_op", 63) };
static int op_put_builtin_rom(CoreCtx *c, const OpArgs &a, OpOut &o)
{
    return boot_put_builtin_rom(c, a.s(0), o.msg, o.msglen) ? OPE_FAILED : OPE_OK;
}

static const ArgSpec put_args[] = { ARG_BLOB("data") };
static int op_romset_put(CoreCtx *c, const OpArgs &a, OpOut &o)
{
    if (!c->desc->romset) {
        snprintf(o.msg, o.msglen, "This machine has no ROM set.");
        return OPE_UNSUPPORTED;
    }
    return romset_put(c, a.p(0), a.len(0), o.msg, o.msglen) ? OPE_FAILED : OPE_OK;
}

void roms_base_ops(OpRegistry &r, int slot)
{
    if (slot == BS_ROMS) {
        r.add_op("machine.put_builtin_rom", put_builtin_args, 1, op_put_builtin_rom);
    } else if (slot == BS_ROMSET) {
        r.add_op("romset.put", put_args, 1, op_romset_put);
    }
}

// One row per ROM role, the file the person chooses, after the core's own rows (menu_build).
const char *roms_extend(int slot, CoreDesc *d, Setting *store)
{
    return slot == BS_ROMS ? rom_choice_extend(d, d, store) : 0;
}

static const RomsApi g_roms = {
    sizeof(RomsApi), roms_start, roms_reload_scan, roms_clear, boot_put_roms, roms_stale, boot_rom_choice_changed, rom_scan_chosen, rom_files_all_flash,
    rom_choice_note, rom_choice_warning, rom_choice_list, boot_rom_generation, roms_loaded, rom_parts_one_line, rom_version, romset_row,
};

const void *roms_table(void)
{
    return &g_roms;
}
