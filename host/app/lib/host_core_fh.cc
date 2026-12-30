// T327 D4, D6, D7, S7: F8 tab 3 Flash (host_core_fh.h). The check and the repairs are flashhealth.h's; this file reads them into the page and says what an
// action did in one line.
#include "host_core_fh.h"
#include "host_core.h"
#include "host_core_flow.h"
#include "hostsetup.h"
#include "flashhealth_board.h"
#include "flashhealth_whys.h"
#include "guardnote.h"
#include "setloc.h"
#include <stdio.h>
#include <string.h>

namespace {

HcFhEnv g_e;
bool g_valid;
HcFhView g_v;
#define FH_MAP_MAX 8192                // clusters the page keeps the class of (the 50T drive has 3041)
uint8_t g_map[FH_MAP_MAX];
uint32_t g_total;
bool g_medium;                       // D7: the backup goes to the medium (session; DDR2 by default)
char g_mname[24];                    // the medium's name as the board says it ("SD card", "USB stick"), "" when none is in
bool g_busy;
bool g_stop_ok;                                                    // a stop request (<-) is honoured at this point of the job: only while the files are backed up, before anything is deleted
bool g_cut;                          // the drive's marker: a rewrite was cut, its files are in its backup (Compact writes them back)
char g_note[200];                    // D6: the note of a core larger than the setting (the page's line is short, the note says it whole)
bool g_probe = true;                 // L7: the backup place is probed only when set: the tab opens, an action ended, a key asks (an Application slot step reads the drive, not the media)
bool g_pending;                      // the last probe: a backup of a cut rewrite waits on the backup place
bool g_copy;                         // T327 Q10: a core copy is on the drive (the row "Delete the core copy" is shown only then)
char g_free_why[120], g_compact_why[120];   // T327 Q8: why Free lost / Compact have nothing to do or cannot run, said before any question ("" when they can run)
int g_free_tone, g_compact_tone;
volatile uint32_t g_known, g_known_free;   // the last check, for a reader on another task: all clusters, the largest free run

void copy(char *d, int n, const char *s) { snprintf(d, (size_t)n, "%s", s ? s : ""); }

void mib(char *out, int n, uint64_t bytes)                         // "4.7 MiB"
{
    const uint64_t t = (bytes * 10 + 524288) / 1048576;
    snprintf(out, (size_t)n, "%u.%u MiB", (unsigned)(t / 10), (unsigned)(t % 10));
}

void medium_probe(void)
{
    char nm[24] = "";
    FhSink *s = fh_board_sink_medium(nm, sizeof(nm));
    copy(g_mname, sizeof(g_mname), s ? nm : "");
    delete s;
}

int cell_class(const uint8_t *map, uint32_t a, uint32_t b)
{
    uint32_t cnt[HFC_N] = { 0, 0, 0, 0 };
    for (uint32_t c = a; c < b; c++) {
        switch (map[c]) {
        case FH_C_BIT: case FH_C_APP: case FH_C_REC: cnt[HFC_SLOT]++; break;
        case FH_C_FILE: case FH_C_DIR: cnt[HFC_FILE]++; break;
        case FH_C_LOST: case FH_C_BAD: cnt[HFC_LOST]++; break;
        default: cnt[HFC_FREE]++; break;
        }
    }
    if (cnt[HFC_LOST]) {
        return HFC_LOST;                                           // a lost cluster is never hidden in its group
    }
    int best = HFC_SLOT;
    if (cnt[HFC_FILE] > cnt[best]) best = HFC_FILE;
    if (cnt[HFC_FREE] > cnt[best]) best = HFC_FREE;
    return best;
}

void check(void)
{
    memset(&g_v, 0, sizeof(g_v));
    g_total = 0;
    g_note[0] = 0;
    g_copy = false;
    g_free_why[0] = g_compact_why[0] = 0;
    const char *lab[HC_FH_LINES] = { "Largest free run", "Lost / bad", "Slots", "Check" };
    for (int i = 0; i < HC_FH_LINES; i++) {
        copy(g_v.lab[i], sizeof(g_v.lab[i]), lab[i]);
        g_v.tone[i] = HCT_INK;
    }
    medium_probe();
    g_valid = true;
    FhIo io;
    if (!fh_board_io(&io)) {
        copy(g_v.val[3], sizeof(g_v.val[3]), "There is no flash drive.");
        g_v.tone[3] = HCT_BAD;
        return;
    }
    const FhConfig cfg = fh_board_config();
    // D6: the applications to compare with the setting: every large core of the boot menu (they start through the application slot)
    static FhCoreApp cores[BOOT_MAX];
    int nc = 0;
    const BootCfg &bc = hc_cfg();
    for (int i = 0; i < bc.n && nc < BOOT_MAX; i++) {
        const CorInfo &ci = hc_einfo(i);
        if (ci.large && ci.size[COR_PART_APP]) {
            cores[nc].name = bc.e[i].name;
            cores[nc].clusters = (ci.size[COR_PART_APP] + 4095) / 4096;
            nc++;
        }
    }
    static FhHealth h;
    if (!fh_check(io, cfg, cores, nc, &h)) {
        snprintf(g_v.val[3], sizeof(g_v.val[3]), "Cannot read the flash drive: %s", h.why ? h.why : "?");
        g_v.tone[3] = HCT_BAD;
        fh_release(&h);
        return;
    }
    g_v.ok = true;
    g_cut = h.cut_rewrite;
    g_copy = h.core_copy;
    {                                                              // Q8: the backup of a cut rewrite on the backup place too (Compact writes it back): read with the page, never at a key
        if (g_probe) {
            FhSink *pend = fh_board_find_backup(io);
            g_pending = pend != 0;
            delete pend;
            g_probe = false;
        }
        hc_fh_free_reason(h, g_free_why, (int)sizeof(g_free_why), &g_free_tone);
        hc_fh_compact_reason(h, g_pending, g_compact_why, (int)sizeof(g_compact_why), &g_compact_tone);
    }
    g_total = h.map ? (h.total > FH_MAP_MAX ? FH_MAP_MAX : h.total) : 0;
    if (g_total) {
        memcpy(g_map, h.map, g_total);
    }
    hc_fh_texts(h, &g_v, g_note, (int)sizeof(g_note));
    g_known = h.total;
    g_known_free = h.largest_free;
    fh_release(&h);
}

int prog(void *, int pct, const char *what)
{
    g_stop_ok = g_stop_ok && strcmp(what, FH_PHASE_WRITE) != 0;      // once the backup is the only copy, <- is no key of this job any more
    if (g_e.progress) {
        g_e.progress(g_e.ctx, pct, what);
    }
    return g_e.abort_key && g_e.abort_key(g_e.ctx) ? 1 : 0;
}

}  // namespace

// UX review of the F8 Flash page (2026-12-18): every value is ONE line and is shown whole at 480p (the Check value holds about 38 characters, a note about 75); the
// action comes first, a long name is cut, never the action. The bench measures every variant here (render.cc, "UX flash texts").
static void plural_s(char *d, int n, uint32_t k, const char *one, const char *many) { snprintf(d, (size_t)n, "%u %s", (unsigned)k, k == 1 ? one : many); }

static void cut_name(char *d, int n, const char *name, int keep)       // "Amiga 1200 Extra Long" -> "Amiga 1200 Extr.."
{
    const int len = (int)strlen(name);
    if (len <= keep) {
        snprintf(d, (size_t)n, "%s", name);
    } else {
        int cut = keep;
        while (cut > 0 && ((uint8_t)name[cut] & 0xC0) == 0x80) {       // never inside a UTF-8 sequence: back to the start of the character the cut would split
            cut--;
        }
        char head[96];                                                  // by hand: the board's printf has no "%.*s" (small_printf)
        if (cut > (int)sizeof head - 1) cut = (int)sizeof head - 1;
        memcpy(head, name, (size_t)cut); head[cut] = 0;
        snprintf(d, (size_t)n, "%s..", head);
    }
}

void hc_fh_texts(const FhHealth &h, HcFhView *v, char *note, int ncap)
{
    char s1[24];
    mib(s1, sizeof(s1), (uint64_t)h.largest_free * h.csize);
    if (h.largest_free < h.free_sum) {                             // the pieces are no room a file of one run can take: named as pieces, never as free space
        snprintf(v->val[0], sizeof(v->val[0]), "%u clusters (%s), %u pieces", (unsigned)h.largest_free, s1, (unsigned)h.free_runs);
    } else {
        snprintf(v->val[0], sizeof(v->val[0]), "%u clusters (%s), one run", (unsigned)h.largest_free, s1);
    }
    v->tone[0] = h.needs_room ? HCT_BAD : HCT_INK;
    snprintf(v->val[1], sizeof(v->val[1]), "%u lost, %u bad", (unsigned)h.lost, (unsigned)h.bad);
    v->tone[1] = h.damaged ? HCT_INK : h.lost || h.bad ? HCT_WARN : HCT_OK;   // a damaged FAT: Check says nothing is freed, so the count is no job for Free lost clusters (normal tone)
    // the Slots line: three sizes while every slot is as it should be; else only the slots that are not (one: its size and what it means; more: names and states, the line is one line at 480p)
    const char *sn[FH_SLOTS] = { "bitstream", "app", "recovery" }, *sh[FH_SLOTS] = { "bit", "app", "rec" };
    int bad_n = 0;
    for (int i = 0; i < FH_SLOTS; i++) {
        bad_n += !h.slot[i].exists || !h.slot[i].one_run || h.slot[i].small;
    }
    int k = 0;
    v->val[2][0] = 0;
    for (int i = 0; i < FH_SLOTS && k < (int)sizeof(v->val[2]) - 2; i++) {
        const FhSlotState &s = h.slot[i];
        const bool bad = !s.exists || !s.one_run || s.small;
        if (bad_n && !bad) {
            continue;
        }
        k += snprintf(v->val[2] + k, sizeof(v->val[2]) - k, "%s%s", k ? ", " : "", bad_n > 1 ? sh[i] : sn[i]);
        if (!s.exists) {
            k += snprintf(v->val[2] + k, sizeof(v->val[2]) - k, " missing");
        } else if (!s.one_run) {
            k += snprintf(v->val[2] + k, sizeof(v->val[2]) - k, bad_n == 1 ? " %u split" : " split", (unsigned)s.clusters);
        } else if (s.small) {
            // the host enlarges the slot at its next start only from a free run of the setting's size (fh_ensure): without one the line says what is needed
            const bool room = h.largest_free >= s.want;
            k += snprintf(v->val[2] + k, sizeof(v->val[2]) - k, bad_n == 1 ? (room ? " %u (%u from the next start)" : " %u (%u needs room: Compact)") : " small", (unsigned)s.clusters, (unsigned)s.want);
        } else {
            k += snprintf(v->val[2] + k, sizeof(v->val[2]) - k, " %u", (unsigned)s.clusters);
        }
    }
    v->tone[2] = h.slots_ok ? HCT_OK : HCT_WARN;
    // one line, the most urgent first, the action first (D6: a core larger than the setting is named with what to do)
    char *c = v->val[3];
    const int cn = (int)sizeof(v->val[3]);
    v->tone[3] = HCT_WARN;
    note[0] = 0;
    if (h.cut_rewrite) {
        snprintf(c, (size_t)cn, "Cut rewrite: Compact writes it back");
        snprintf(note, (size_t)ncap, "Do not power off: Compact writes the cut rewrite back");
        v->tone[3] = HCT_BAD;
    } else if (h.damaged) {                                        // T327 review 2: a torn FAT: no "Free lost clusters" (the clusters are not lost), nothing is rewritten
        if (h.torn) {
            char n[32];
            plural_s(n, sizeof(n), h.torn, "directory entry is", "directory entries are");
            snprintf(c, (size_t)cn, "Directory damaged: Format or restore");
            snprintf(note, (size_t)ncap, "%s damaged: Format or restore", n);
        } else {
            char n[32];
            plural_s(n, sizeof(n), h.damaged, "file is", "files are");
            snprintf(c, (size_t)cn, "FAT damaged: Format or restore");
            snprintf(note, (size_t)ncap, "%s cut short: Format or restore", n);
        }
        v->tone[3] = HCT_BAD;
    } else if (h.over_n) {
        char nm[32];
        cut_name(nm, sizeof(nm), h.over[0].name, 12);
        snprintf(c, (size_t)cn, "Raise the slot: %u clusters needed", (unsigned)h.over[0].clusters);
        snprintf(note, (size_t)ncap, "Raise the slot: %s needs %u clusters", nm, (unsigned)h.over[0].clusters);
    } else if (!h.slots_ok) {
        if (h.needs_room) {
            snprintf(c, (size_t)cn, "Make room: a slot needs %u clusters", (unsigned)h.need_run);
            v->tone[3] = HCT_BAD;
        } else {
            snprintf(c, (size_t)cn, "Next start makes a slot: %u clusters", (unsigned)h.need_run);   // Q8 review: a free run holds it, fh_ensure makes it at the start; Compact has nothing to add (it says so)
        }
    } else if (h.lost) {
        snprintf(c, (size_t)cn, "Free lost: %u clusters unused", (unsigned)h.lost);
    } else if (h.largest_free < h.free_sum) {                      // review 2, finding 9: the line is the split free space; a file in pieces with the free space whole is nothing Compact changes
        snprintf(c, (size_t)cn, "Compact: free space is split");
    } else {
        snprintf(c, (size_t)cn, "Nothing to tidy.");
        v->tone[3] = HCT_OK;
    }
}


// T327 Q8: what Free lost clusters and Compact say BEFORE any question, from the check the page holds (never by running the action). The text is the one line the note shows;
// the same line is the help of the row while it applies. `tone`: HCT_MUTED nothing to do, HCT_WARN cannot run, HCT_BAD damaged.
bool hc_fh_free_reason(const FhHealth &h, char *out, int n, int *tone)
{
    *tone = HCT_MUTED;
    out[0] = 0;
    if (!h.walk_exact) {                                           // as fh_free_lost refuses
        if (h.damaged) {
            copy(out, n, h.torn ? DIR_DAMAGED_TEXT : DAMAGED_TEXT);
            *tone = HCT_BAD;
        } else {
            snprintf(out, (size_t)n, "Nothing freed: %s", h.incomplete ? FHW_A_FOLDER_IS_TOO_DEEP_NO_CLUS : FHW_THE_FILE_SYSTEM_HAS_ERRORS_B);
            *tone = HCT_WARN;
        }
        return true;
    }
    if (!h.lost_freeable) {
        FhResult r;
        memset(&r, 0, sizeof(r));
        hc_fh_note_free(r, true, out, n);                          // "No lost clusters: nothing to free."
        return true;
    }
    return false;
}

bool hc_fh_compact_reason(const FhHealth &h, bool backup_pending, char *out, int n, int *tone)
{
    *tone = HCT_MUTED;
    out[0] = 0;
    if (h.cut_rewrite || backup_pending) {                         // the files of a cut rewrite are in its backup: Compact writes them back, whatever the drive looks like
        return false;
    }
    if (h.damaged) {
        copy(out, n, h.torn ? DIR_DAMAGED_TEXT : DAMAGED_TEXT);
        *tone = HCT_BAD;
        return true;
    }
    if (!h.compactable) {                                          // as fh_compact refuses
        snprintf(out, (size_t)n, "Not compacted: %s", h.not_compactable ? h.not_compactable : "?");
        *tone = HCT_WARN;
        return true;
    }
    if (h.lost_freeable) {                                         // Compact frees them first
        return false;
    }
    bool tidy = h.largest_free == h.free_sum || h.packed;          // as fh_compact decides that no rewrite is needed
    for (int q = 0; q < FH_SLOTS; q++) {
        tidy = tidy && (!h.slot[q].exists || h.slot[q].one_run || q == FH_SLOT_REC);
    }
    if (!tidy) {
        return false;
    }
    FhResult r;
    memset(&r, 0, sizeof(r));
    r.split = h.largest_free < h.free_sum;
    hc_fh_note_compact(r, true, false, out, n);                    // "Packed already: ..." or "Nothing to compact: the free space is one run."
    return true;
}

const char *hc_fh_free_why(int *tone)
{
    if (!g_valid) {
        check();
    }
    if (tone) {
        *tone = g_free_tone;
    }
    return g_free_why[0] ? g_free_why : 0;
}

const char *hc_fh_compact_why(int *tone)
{
    if (!g_valid) {
        check();
    }
    if (tone) {
        *tone = g_compact_tone;
    }
    return g_compact_why[0] ? g_compact_why : 0;
}

bool hc_fh_has_copy(void)
{
    if (!g_valid) {
        check();
    }
    return g_copy;
}

void hc_fh_init(const HcFhEnv *e)
{
    if (e) {
        g_e = *e;
    }
}

void hc_fh_invalidate(void) { g_valid = false; g_probe = true; }

const char *hc_fh_note(void)
{
    if (!g_valid) {
        check();
    }
    return g_note;
}

int hc_fh_report_text(char *out, int cap, bool fresh)
{
    int o = 0;
    out[0] = 0;
    if (fresh) {
        check();
    }
    for (int i = 0; i < HC_FH_LINES; i++) {
        char l[160];
        const int n = g_valid ? snprintf(l, sizeof(l), "Flash %s: %s\n", g_v.lab[i], g_v.val[i]) : snprintf(l, sizeof(l), "Flash drive: not read yet (F8, tab 3)\n");
        if (n > 0 && n < (int)sizeof(l) && o + n < cap && (!g_valid || g_v.lab[i][0])) {
            memcpy(out + o, l, (size_t)n + 1);
            o += n;
        }
        if (!g_valid) {
            break;
        }
    }
    return o;
}

void hc_fh_view(HcFhView *v, int cells)
{
    if (!g_valid) {
        check();
    }
    *v = g_v;
    cells = cells > HC_FH_CELLS ? HC_FH_CELLS : cells < 1 ? 1 : cells;
    if (!g_total) {
        return;
    }
    uint32_t per = (g_total + (uint32_t)cells - 1) / (uint32_t)cells;      // every cell stands for the same number of clusters; the last may hold fewer
    per = per ? per : 1;
    v->per_cell = per;
    v->ncell = (int)((g_total + per - 1) / per);
    for (int k = 0; k < v->ncell; k++) {
        const uint32_t a = (uint32_t)k * per, b = a + per > g_total ? g_total : a + per;
        v->cell[k] = (uint8_t)cell_class(g_map, a, b);
    }
}

const char *hc_fh_legend(int cls)
{
    static const char *const n[HFC_N] = { "free", "slots", "files", "lost" };
    return cls >= 0 && cls < HFC_N ? n[cls] : "";
}

bool hc_fh_known(uint32_t *total, uint32_t *free_run)
{
    *total = g_known;
    *free_run = g_known_free;
    return g_known != 0;
}

uint32_t hc_fh_app_slot(void) { return hs_app_slot(); }

bool hc_fh_app_slot_set(uint32_t v, char *why, int n)
{
    why[0] = 0;
    if (v < 256 || v > 1024 || v % 64) {
        return false;
    }
    if (!hs_app_slot_set(v)) {
        char b[96];
        copy(why, n, hc_save_failed_text(b, sizeof(b), "Application slot: host.cfg could not be written"));
        return false;
    }
    fh_board_set_app_clusters(v);                                  // D6: the boot check and the next start take it at once (and every start sets it again from host.cfg)
    g_valid = false;
    return true;
}

uint32_t hc_fh_app_slot_next(int dir)
{
    const uint32_t v = hs_app_slot();
    return dir < 0 ? (v <= 256 ? 1024 : v - 64) : (v >= 1024 ? 256 : v + 64);
}

void hc_fh_app_slot_text(char *note, int n)
{
    const uint32_t v = hs_app_slot();
    char s[24];
    mib(s, sizeof(s), (uint64_t)v * 4096);
    // the slot is made at the host's next start, and only from a free run of that size (the Slots line says `needs room` when there is none); a larger slot that is there stays (a slot is never given back, D1)
    snprintf(note, (size_t)n, "Application slot %u clusters (%s), from the next start", (unsigned)v, s);
}

bool hc_fh_backup_medium(void) { return g_medium && g_mname[0]; }
const char *hc_fh_backup_text(void) { return hc_fh_backup_medium() ? g_mname : "DDR2"; }

void hc_fh_backup_step(char *note, int n)
{
    medium_probe();
    if (!g_mname[0]) {
        g_medium = false;
        copy(note, n, "Backup: DDR2. No SD card or USB stick is in");
        return;
    }
    g_medium = !g_medium;
    snprintf(note, (size_t)n, g_medium ? "Backup on the %s: survives a power cut" : "Backup in DDR2: fast, lost with the power%s", g_medium ? g_mname : "");
}

bool hc_fh_busy(void) { return g_busy; }
bool hc_fh_stoppable(void) { return g_busy && g_stop_ok; }

void hc_save_busy_text(const char *who, char *out, int n) { snprintf(out, (size_t)n, "Not saved: the flash drive is busy (%s)", who); }

const char *hc_save_failed_text(char *out, int n, const char *fallback)
{
    const char *gone = setloc_menu_text(' ');                    // T358 S8: the medium of the settings is not there: every save that cannot land says the same words
    if (gone[0]) {
        snprintf(out, (size_t)n, "%s", gone);
        return out;
    }
    const char *who = fdrive_holder();
    if (!who) {
        return fallback;
    }
    hc_save_busy_text(who, out, n);
    return out;
}

void hc_fh_busy_text(const char *who, char *t, int n) { snprintf(t, (size_t)n, "Busy (%s): try again later", who); }

const char *hc_fh_blocked(void)
{
    static char t[120];
    if (g_busy) {
        return "A flash job runs already";
    }
    const char *who = fh_board_busy();                             // the drive's lock in another task (the boot check), or a file of /Flash open for writing (FTP)
    if (who) {
        hc_fh_busy_text(who, t, (int)sizeof(t));
        return t;
    }
    return 0;
}

void hc_fh_compact_question(bool cut, const char *medium, char *q, int n)
{
    if (cut) {
        copy(q, n, "Write the rewrite back (do not power off)? RETURN = yes, <- = no");
    } else if (medium && medium[0]) {
        snprintf(q, (size_t)n, "Compact /Flash, backup on the %s? RETURN = yes, <- = no", medium);
    } else {
        copy(q, n, "Compact /Flash, backup in DDR2? RETURN = yes, <- = no");
    }
}

void hc_fh_compact_ask(char *q, int n)
{
    if (!g_valid) {
        check();
    }
    hc_fh_compact_question(g_cut || g_pending, hc_fh_backup_medium() ? g_mname : "", q, n);
}

// The one-line notes after an action (UX review 2026-12-18): the action first, the cause in the log; each fits one line at 480p (the bench measures them with every reason).
void hc_fh_note_free(const FhResult &r, bool ok, char *note, int n)
{
    if (ok) {
        if (r.freed) {
            snprintf(note, (size_t)n, "Freed %u lost clusters. Every file is as it was.", (unsigned)r.freed);
        } else {
            copy(note, n, "No lost clusters: nothing to free.");
        }
    } else {
        snprintf(note, (size_t)n, "Nothing freed: %s", r.why ? r.why : "?");
    }
}

void hc_fh_note_restore(const FhResult &r, bool ok, char *note, int n)
{
    if (ok) {
        snprintf(note, (size_t)n, "Wrote %u files back from the backup. Every file is there again.", (unsigned)r.files);
    } else {
        printf("[host] flash drive: the files were not written back: %s\n", r.why ? r.why : "?");     // the cause is in the log; the note holds the action
        copy(note, n, "Not written back. Do not power off: Compact tries again");
    }
}

void hc_fh_note_compact(const FhResult &r, bool ok, bool medium, char *note, int n)
{
    if (ok) {
        if (r.why && r.why[0]) {                                   // the rewrite is done; a leftover (the backup or its marker stays) is the one thing to say
            snprintf(note, (size_t)n, "Compacted. %c%s", r.why[0] >= 'a' && r.why[0] <= 'z' ? r.why[0] - 32 : r.why[0], r.why + 1);
        } else if (!r.files) {
            if (r.freed) {
                snprintf(note, (size_t)n, "Freed %u lost clusters. Nothing to compact.", (unsigned)r.freed);
            } else {
                copy(note, n, r.split ? "Packed already: bad or unfreeable clusters split the free space." : "Nothing to compact: the free space is one run.");
            }
        } else {
            snprintf(note, (size_t)n, "Compacted %u files: largest free run %u clusters (was %u)", (unsigned)r.files, (unsigned)r.largest_after, (unsigned)r.largest_before);
        }
        return;
    }
    printf("[host] flash drive: not compacted: %s\n", r.why ? r.why : "?");
    if (r.backup_left) {                                           // the drive was emptied and the files stayed in the backup: the action, not the cause
        copy(note, n, medium ? "Not compacted. Keep the medium in: next start restores files" : "Not compacted. Do not power off: Compact writes the files back");
    } else if (r.restored) {
        copy(note, n, "Not compacted. Every file was written back from the backup");
    } else {
        snprintf(note, (size_t)n, "Not compacted: %s", r.why ? r.why : "?");
    }
}

// An action holds the drive's lock from its first read to its last write; it never waits for it.
static bool begin_action(char *note, int n, FhIo *io)
{
    const char *b = hc_fh_blocked();
    if (b) {
        copy(note, n, b);
        return false;
    }
    if (!fh_board_io(io)) {
        copy(note, n, "There is no flash drive.");
        return false;
    }
    if (!fh_board_try_hold("an F8 action")) {
        copy(note, n, "Flash drive busy: try again later");
        return false;
    }
    g_busy = true;
    g_stop_ok = true;
    return true;
}

static void end_action(void)
{
    g_busy = false;
    g_valid = false;
    g_probe = true;
    fh_board_release();
}

bool hc_fh_free_lost(char *note, int n)
{
    FhIo io;
    if (!begin_action(note, n, &io)) {
        return false;
    }
    FhResult r;
    memset(&r, 0, sizeof(r));
    g_stop_ok = false;                                             // no stop point: the job is a few writes
    const bool ok = fh_free_lost(io, &r);
    end_action();
    hc_fh_note_free(r, ok, note, n);
    return ok;
}

// The backup of a cut rewrite, wherever it is (DDR2 kept over a reset, or any medium that is in): null when none of this drive's is there.
static FhSink *due_backup(const FhIo &io) { return fh_board_find_backup(io); }

bool hc_fh_compact(char *note, int n)
{
    FhIo io;
    if (!begin_action(note, n, &io)) {
        return false;
    }
    FhResult r;
    memset(&r, 0, sizeof(r));
    // a rewrite that was cut (here or at the last start) is written back first: Compact is its retry, never a second rewrite over its backup
    FhSink *back = due_backup(io);
    if (back) {
        g_stop_ok = false;                                         // a cut rewrite's restore ignores a stop: its backup is the only copy
        const bool ok = fh_restore(io, *back, prog, 0, &r);
        delete back;
        end_action();
        hc_fh_note_restore(r, ok, note, n);
        return ok;
    }
    char nm[24] = "";
    FhSink *sink = hc_fh_backup_medium() ? fh_board_sink_medium(nm, sizeof(nm)) : fh_board_sink_ddr2();
    if (!sink) {
        end_action();
        copy(note, n, "Not compacted: the backup place is not there");
        return false;
    }
    const bool ok = fh_compact(io, *sink, prog, 0, &r);
    delete sink;
    end_action();
    hc_fh_note_compact(r, ok, hc_fh_backup_medium(), note, n);
    return ok;
}

bool hc_fh_delete_copy(char *note, int n)
{
    FhIo io;
    if (!begin_action(note, n, &io)) {
        return false;
    }
    g_stop_ok = false;
    const int res = fh_delete_core_copy(io);                       // Q10 review: the result of the drive, never the page's old value
    end_action();
    copy(note, n, res == FH_DEL_REMOVED ? "Core copy deleted; the next large core start writes it again"
                : res == FH_DEL_REFUSED ? "The core copy could not be deleted" : "There is no core copy on the drive");
    const bool ok = res == FH_DEL_REMOVED;
    return ok;
}
