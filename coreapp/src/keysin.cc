// The keys, the kernel's side (T354 step 2): the keys down (the USB keyboard's raw matrix and the machine's), learning a key by pressing it, the USB keyboard's SHIFT for the menu, and the functions through which the loop and
// the menu ask the hotkeys block (hkapi.h) - each of them nothing, false or -1 in an application without it. No global object with a constructor.
#include "hkapi.h"
#include "desc.h"
#include "io.h"
#include <string.h>
#include <stdio.h>

// ---- the keys down -------------------------------------------------------------------------------------------------------------------------
static volatile uint32_t g_usb_lo, g_usb_hi;
static volatile uint8_t g_usb_restore;

static uint64_t pack(const uint8_t mtx[8])
{
    uint64_t k = 0;
    for (int i = 0; i < 8; i++) {
        k |= (uint64_t)mtx[i] << (8 * i);
    }
    return k;
}

void hk_usb_capture(const uint8_t mtx[8], const uint8_t *restore)
{
    uint64_t raw = pack(mtx);
    g_usb_lo = (uint32_t)raw;
    g_usb_hi = (uint32_t)(raw >> 32);
    g_usb_restore = restore ? (uint8_t)(*restore & 1) : 0;
}

HkKeys hk_usb_keys()
{
    HkKeys k;
    k.k = ((uint64_t)g_usb_hi << 32) | g_usb_lo;
    k.restore = g_usb_restore != 0;
    return k;
}

HkKeys hk_read_keys(CoreCtx *c)
{
    HkKeys keys = hk_usb_keys();
    uint8_t mt[8];
    bool rs = false;
    if (c->io && c->io->keys_read(mt, &rs)) {
        for (int i = 0; i < 8; i++) {
            keys.k |= (uint64_t)mt[i] << (8 * i);
        }
        keys.restore = keys.restore || rs;
    }
    return keys;
}

void hkx_usb_matrix_filter(uint8_t mtx[8], uint8_t *restore)
{
    if (const HotkeysApi *a = hotkeys_api()) {
        a->usb_matrix_filter(mtx, restore);                 // keeps the raw state itself (hk_usb_capture), then takes the action keys out
        return;
    }
    hk_usb_capture(mtx, restore);
}

// ---- learning (T207) -----------------------------------------------------------------------------------------------------------------------
void HkLearn::begin(const HkKeys &now, bool modifier, uint32_t t, bool pad)
{
    pad_ = pad;
    ign_k_ = now.k;
    ign_r_ = now.restore;
    peak_k_ = last_k_ = 0;
    peak_r_ = last_r_ = false;
    mod_ = modifier;
    since_ = t;
}

bool HkLearn::poll(const HkKeys &now, uint32_t t, HkKeys *got)
{
    ign_k_ &= now.k;
    ign_r_ = ign_r_ && now.restore;
    const uint64_t ck = now.k & ~ign_k_;
    const bool cr = now.restore && !ign_r_;
    const uint64_t shifts = (1ull << 15) | (1ull << 52);
    if (pad_ && ck && !(ck & ~shifts) && !cr) {            // pad-key row: SHIFT held alone is the start of SHIFT + cursor, keep waiting
        if (peak_k_ & ~shifts) {                           // the key was released while SHIFT is still held: the keys that were held
            got->k = peak_k_;
            got->restore = false;
            return true;
        }
        peak_k_ = 0;
        last_k_ = 0;
        since_ = t;
        return false;
    }
    if (!ck && !cr) {
        if (mod_ && (peak_k_ || peak_r_)) {                // released before it settled: the keys that were held
            got->k = peak_k_;
            got->restore = peak_r_;
            return true;
        }
        return false;
    }
    if (!mod_) {
        got->k = 0;
        got->restore = false;
        if (ck) {
            got->k = ck & (~ck + 1);                       // the lowest key index
        } else {
            got->restore = true;
        }
        return true;
    }
    peak_k_ |= ck;
    peak_r_ = peak_r_ || cr;
    if (ck != last_k_ || cr != last_r_) {
        last_k_ = ck;
        last_r_ = cr;
        since_ = t;
        return false;
    }
    if (t - since_ >= HK_LEARN_SETTLE_MS) {
        got->k = ck;
        got->restore = cr;
        return true;
    }
    return false;
}

int hk_pad_learn_value(CoreCtx *c, int set, const HkKeys &got, char *line, int n)
{
    (void)c;
    (void)set;
    const PadkeysApi *pk = padkeys_api();
    if (got.restore) {                                      // RESTORE has no matrix place, so it is no entry of the list (it said "No key" before)
        snprintf(line, n, "%s", pk ? pk->not_available : "");
        return -1;
    }
    return pk ? pk->learn_value(got.k, line, n) : -1;
}

// ---- the USB keyboard's SHIFT for the menu (T296 D2), kept for every core, raw keys or not -----------------------------------------------------
static volatile uint8_t g_usb_mods;
static volatile uint32_t g_press;                                   // one word: (press count << 1) | SHIFT at the latest press, so a reader never sees a count with the SHIFT of another press
static uint8_t g_prev_usages[6];

uint8_t rawkeys_usb_mods()
{
    return g_usb_mods;
}

uint32_t rawkeys_usb_press(bool *shift)
{
    const uint32_t p = g_press;
    *shift = (p & 1) != 0;
    return p >> 1;
}

void rawkeys_usb_report(const uint8_t report_in[8])
{
    g_usb_mods = report_in[0];
    bool fresh = false;
    for (int i = 0; i < 6; i++) {
        const uint8_t u = report_in[2 + i];
        bool was = false;
        for (int j = 0; j < 6; j++) {
            was = was || g_prev_usages[j] == u;
        }
        fresh = fresh || (u > 3 && !was);                // 1-3 are the keyboard's error codes (rollover)
    }
    memcpy(g_prev_usages, report_in + 2, 6);
    if (fresh) {
        g_press = ((((g_press >> 1) + 1) << 1) | ((report_in[0] & 0x22) != 0 ? 1u : 0u));
    }
    if (const HotkeysApi *a = hotkeys_api()) {
        a->raw_report(report_in);                         // a core with a rawkeys record takes the report; the block filters the hotkey combination out of it
    }
}

// ---- the block's functions, or nothing -----------------------------------------------------------------------------------------------------
const char *hkx_extend_tasks(CoreDesc *d, Setting *store, int cap)
{
    const HotkeysApi *a = hotkeys_api();
    return a ? a->extend_tasks(d, store, cap) : 0;
}

void hkx_task_keys_text(const CoreCtx *c, int ti, char *out, int n)
{
    const HotkeysApi *a = hotkeys_api();
    if (a) {
        a->task_keys_text(c, ti, out, n);
    } else {
        out[0] = 0;
    }
}

bool hkx_learn_item(const CoreCtx *c, int set)
{
    const HotkeysApi *a = hotkeys_api();
    return (a && a->learn_item(c, set)) || (set >= 0 && set < c->desc->nsettings && padkeys_is_row(c->desc->settings[set]));   // T232: the pad-key rows learn the same way
}

bool hkx_learn_is_modifier(const CoreCtx *c, int set)
{
    const HotkeysApi *a = hotkeys_api();
    return a && a->learn_is_modifier(c, set);
}

int hkx_learn_value(CoreCtx *c, int set, const HkKeys &got, char *line, int n)
{
    line[0] = 0;
    if (set >= 0 && set < c->desc->nsettings && padkeys_is_row(c->desc->settings[set])) {      // T232: pad-key row: the key's matrix place picks the list entry
        if (!got.restore && !got.k) {
            snprintf(line, n, "No key");
            return -1;
        }
        return hk_pad_learn_value(c, set, got, line, n);
    }
    const HotkeysApi *a = hotkeys_api();
    if (!a) {
        snprintf(line, n, "Not a hotkey");
        return -1;
    }
    return a->learn_value(c, set, got, line, n);
}

bool hkx_value_refused(CoreCtx *c, int set, int v, char *line, int n)
{
    const HotkeysApi *a = hotkeys_api();
    if (!a) {
        line[0] = 0;
        return false;
    }
    return a->value_refused(c, set, v, line, n);
}

int hkx_sys_of(const Setting &s)
{
    const HotkeysApi *a = hotkeys_api();
    return a ? a->sys_of(s) : -1;
}

int hkx_sys_kind(int s)
{
    const HotkeysApi *a = hotkeys_api();
    return a ? a->sys_kind(s) : -1;
}

void hkx_apply(CoreCtx *c)
{
    if (const HotkeysApi *a = hotkeys_api()) {
        a->apply(c);
    } else if (c->io) {
        static const uint8_t zero[11] = {};                 // no block: no key is an action, the host's mask registers hold nothing (what hk_apply wrote for a map with no key)
        c->io->hotkey_regs(zero);
    }
}

uint32_t hkx_poll(CoreCtx *c)
{
    const HotkeysApi *a = hotkeys_api();
    return a ? a->poll(c) : 0;
}

bool hkx_perform(CoreCtx *c, uint32_t fired, char *line, int n)
{
    const HotkeysApi *a = hotkeys_api();
    if (!a) {
        line[0] = 0;
        return false;
    }
    return a->perform(c, fired, line, n);
}

void hkx_set_usage_map(uint8_t (*usage_matrix)(uint8_t usage))
{
    if (const HotkeysApi *a = hotkeys_api()) {
        a->set_usage_map(usage_matrix);
    }
}

void rkx_configure(const RawKeySpec *spec)
{
    if (const HotkeysApi *a = hotkeys_api()) {
        a->raw_configure(spec);
    }
}

void rkx_reset(void)
{
    if (const HotkeysApi *a = hotkeys_api()) {
        a->raw_reset();
    }
}

void rkx_menu(CoreCtx *c, bool open)
{
    if (const HotkeysApi *a = hotkeys_api()) {
        a->raw_menu(c, open);
    }
}

bool rkx_pace(CoreCtx *c)
{
    const HotkeysApi *a = hotkeys_api();
    return a && a->raw_pace(c);
}

bool rkx_active(void)
{
    const HotkeysApi *a = hotkeys_api();
    return a && a->raw_active();
}
