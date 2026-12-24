// The kernel's side of the hotkeys block (T354 step 2): what the loop and the menu ask of the keys. The block (hotkeys.h, rawkeys.h; hotkeys.cc, rawkeys.cc, hotkeys_block.cc) exports ONE table, "hotkeys",
// and puts its rows and operations at the place BS_KEYS (libtab.h); the kernel reaches it only through the functions below (names with hkx_ and rkx_), so an application built without the block has
// no hotkey, no F8 Hotkeys row, no `hotkeys.apply`, a USB keyboard that reaches the core as it is and raw keys that are no menu key's business. What a key is and how a key is read stay in the
// kernel (hkrec.h, keysin.cc): the keys down, learning a key by pressing it (the pad-key rows of the padkeys library learn too, whether or not the block is there).
#ifndef COREAPP_HKAPI_H
#define COREAPP_HKAPI_H

#include <stdint.h>
#include "ctx.h"
#include "hkrec.h"
#include "libtab.h"
#include "padkeys_api.h"

#define HOTKEYS_API_NAME "hotkeys"

struct HotkeysApi {
    uint32_t size;                                                              // sizeof(HotkeysApi), the table's first word (libslot.h)
    const char *(*extend_tasks)(CoreDesc *d, Setting *store, int cap);          // the items of the core's hotkey tasks, behind d's settings (the bundle merge)
    void (*task_keys_text)(const CoreCtx *c, int ti, char *out, int n);         // the keys that run task ti now ("CTRL + T"), "" when none
    bool (*learn_item)(const CoreCtx *c, int set);                              // the setting is the modifier or an action's key item
    bool (*learn_is_modifier)(const CoreCtx *c, int set);
    int (*learn_value)(CoreCtx *c, int set, const HkKeys &got, char *line, int n);
    bool (*value_refused)(CoreCtx *c, int set, int v, char *line, int n);
    int (*sys_of)(const Setting &s);                                            // the system action (HKS_*) whose hotkey row this is, -1 for any other setting
    int (*sys_kind)(int s);                                                     // the F8 System row (EntryKind) of action s
    void (*apply)(CoreCtx *c);                                                  // the map into the mask registers and the USB filter (the core's start)
    uint32_t (*poll)(CoreCtx *c);                                               // the loop's side: the actions that fired
    bool (*perform)(CoreCtx *c, uint32_t fired, char *line, int n);             // does them; true: tell the console
    void (*usb_matrix_filter)(uint8_t mtx[8], uint8_t *restore);                // the USB keyboard's matrix without the action keys of a held combination
    void (*set_usage_map)(uint8_t (*usage_matrix)(uint8_t usage));              // which matrix key a HID usage makes (the report filter)
    void (*raw_configure)(const RawKeySpec *spec);                              // the USB keyboard as the core's own key events (rawkeys.h)
    void (*raw_reset)(void);
    void (*raw_report)(const uint8_t report[8]);
    void (*raw_menu)(CoreCtx *c, bool open);
    bool (*raw_pace)(CoreCtx *c);
    bool (*raw_active)(void);
};

static inline const HotkeysApi *hotkeys_api(void)
{
    const HotkeysApi *a = (const HotkeysApi *)libtab_export(HOTKEYS_API_NAME, 1);
    return a && a->size >= sizeof(HotkeysApi) ? a : 0;
}

// ---- the kernel's own: the keys down and learning (keysin.cc) ---------------------------------------------------------------------------
// The physical keys now: the USB keyboard's raw matrix plus CoreIo::keys_read (what HkLoop::poll looks at).
HkKeys hk_read_keys(CoreCtx *c);
// The USB keyboard's raw matrix as the keyboard task saw it last (hk_usb_capture stores it).
HkKeys hk_usb_keys();
void hk_usb_capture(const uint8_t mtx[8], const uint8_t *restore);
// The hook of the USB keyboard driver (run.cc): the raw state is kept; the block, when there is one, takes the action keys out.
void hkx_usb_matrix_filter(uint8_t mtx[8], uint8_t *restore);
// The USB keyboard's report (usb_hid.cc sink): the SHIFT of the latest press and the modifiers are kept for every core (the menu reads them); the block, when there is one, takes the raw keys.
void rawkeys_usb_report(const uint8_t report[8]);
uint8_t rawkeys_usb_mods();
uint32_t rawkeys_usb_press(bool *shift);
// A pad-key row (the padkeys library): learning a key picks its list entry. Independent of the block.
int hk_pad_learn_value(CoreCtx *c, int set, const HkKeys &got, char *line, int n);

// ---- what the kernel asks of the block; each is "nothing" in an application without it ---------------------------------------------------
const char *hkx_extend_tasks(CoreDesc *d, Setting *store, int cap);             // null: no room problem, or no block
void hkx_task_keys_text(const CoreCtx *c, int ti, char *out, int n);            // ""
bool hkx_learn_item(const CoreCtx *c, int set);                                 // a pad-key row still learns
bool hkx_learn_is_modifier(const CoreCtx *c, int set);
int hkx_learn_value(CoreCtx *c, int set, const HkKeys &got, char *line, int n);
bool hkx_value_refused(CoreCtx *c, int set, int v, char *line, int n);
int hkx_sys_of(const Setting &s);                                               // -1
int hkx_sys_kind(int s);                                                        // -1
void hkx_apply(CoreCtx *c);
uint32_t hkx_poll(CoreCtx *c);                                                  // 0
bool hkx_perform(CoreCtx *c, uint32_t fired, char *line, int n);                // false
void hkx_set_usage_map(uint8_t (*usage_matrix)(uint8_t usage));
void rkx_configure(const RawKeySpec *spec);
void rkx_reset(void);
void rkx_menu(CoreCtx *c, bool open);
bool rkx_pace(CoreCtx *c);                                                      // false
bool rkx_active(void);                                                          // false: F10 is a menu key

// The generic side of the table "padkeys" (padkeys_api.h): found through libtab_export, so the header the SDK ships does not need libtab.h.
static inline const PadkeysApi *padkeys_api(void)
{
    const PadkeysApi *a = (const PadkeysApi *)libtab_export(PADKEYS_API_NAME, 1);
    return a && a->size >= sizeof(PadkeysApi) ? a : 0;
}

// The generic side: false (not a pad-key row) in an app without the library.
static inline bool padkeys_is_row(const Setting &s)
{
    const PadkeysApi *a = padkeys_api();
    return a && a->row(&s);
}

#endif
