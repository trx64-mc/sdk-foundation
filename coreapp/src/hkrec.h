// The records of the keys a core's description brings (T354 step 2, kernel): the hotkey map and its spec (record 5), the keys down, the key learning, and the raw-key spec (record 10). The kernel
// reads them (descrec.cc, the menu); the hotkeys block (hotkeys.h, rawkeys.h) acts on them. Key index: 0-63 = col * 8 + row of the matrix (as MATRIX_KEYB), 64 = RESTORE, HK_NONE = no key.
#ifndef COREAPP_HKREC_H
#define COREAPP_HKREC_H

#include <stdint.h>
#include "ctx.h"

#define HK_NONE 0xFF
#define HK_RESTORE 64
#define HK_NKEYS 65

enum { HKA_MENU, HKA_VOL_UP, HKA_VOL_DOWN, HKA_RESET, HKA_SWAP, HKA_PICTURE, HKA_CORE, HK_NACT };
// T228 R1: the tasks of a core's menu that declare a hotkey (Task::hotkey), in the order of the tasks (tools/descrec.py refuses a fifth). Task j fires as
// bit HK_NACT + j of HkDetect::poll and HkLoop::perform.
#define HK_TASKS_MAX 4
// T305 D3: the system actions of every core with hotkeys, the base's, with no default key and nothing in the descriptor's record: Power cycle and Power off.
// Action s fires as bit HK_SYS_BIT + s of HkDetect::poll and HkLoop::perform; its key raises the question of its F8 System row (HkLoop::perform).
enum { HKS_POWER_CYCLE, HKS_POWER_OFF, HK_NSYS };
#define HK_SYS_BIT (HK_NACT + HK_TASKS_MAX)

struct HkMap {
    uint8_t mod_a, mod_b;                 // the modifier: mod_a HK_NONE = the feature is off; mod_b HK_NONE = mod_a alone
    uint8_t act[HK_NACT];                 // the action keys (HK_NONE: that action has no hotkey)
    uint8_t ntask;                        // T228 R1: how many of task[] hold the keys of the core's hotkey tasks (hk_tasks); 0 in a map written as a literal
    uint8_t task[HK_TASKS_MAX];           // their keys (HK_NONE: no key)
    uint8_t nsys;                         // T305: HK_NSYS when sys[] holds the keys of the system actions (hk_map_of); 0 in a map written as a literal or read from a record
    uint8_t sys[HK_NSYS];                 // their keys (HK_NONE: no key)
};

// What a descriptor brings (CoreDesc::hotkeys; null = the core has no hotkeys, no items, the registers stay off).
struct HkSpec {
    HkMap def;                            // the default map, harmless in this core (spec T181 section 5 has the reason per core)
    const char *vol_key;                  // the setting the volume keys step (null: VOLUME_KEY)
    const char *swap_key;                 // the setting swap-joystick toggles between its values 0 and 1 (null: "Joystick ports")
    uint64_t own_keys;                    // keys (bit = index) that are functions of this core while the modifier is held: no default may be one
    // T194 D12: a function of the core's own (the C128's 40/80 picture). core_op null: the core has none, no F8 item, act[HKA_CORE] stays HK_NONE.
    // Otherwise the operation (no arguments) the hotkey calls, the item's key in the .cfg and its label in the menu; def.act[HKA_CORE] is its default key.
    const char *core_op;
    const char *core_key;
    const char *core_label;
    bool pc_keys;                         // the core is no C64 family keyboard: the items name the keys of the USB keyboard (WIN / CMD, ESC, F12), not the C64's keycaps
};


// The keys down (bit = matrix index, set = down): what the USB keyboard and the machine's matrix hold now.
struct HkKeys {
    uint64_t k;                           // bit = matrix index, set = down
    bool restore;
    bool down(int i) const { return i == HK_RESTORE ? restore : (i >= 0 && i < 64 && ((k >> i) & 1)); }
    HkKeys() : k(0), restore(false) { }
};


// ---- learning a key by pressing it (T207) -----------------------------------------------------------------------------------------------
#define HK_LEARN_SETTLE_MS 350
// Watches the physical keys after the prompt is up. Keys already down when it starts are ignored until they are up (the RETURN that opened the
// prompt). An action key is taken at once (the lowest key index when several arrive together); a modifier is the set of keys held, taken when it
// has not changed for HK_LEARN_SETTLE_MS or when the keys are released.
class HkLearn {
public:
    void begin(const HkKeys &now, bool modifier, uint32_t t_ms, bool pad = false);   // pad: a pad-key row (settle mode; SHIFT held alone does not end it)
    bool poll(const HkKeys &now, uint32_t t_ms, HkKeys *got);
private:
    uint64_t ign_k_ = 0, peak_k_ = 0, last_k_ = 0;
    bool ign_r_ = false, peak_r_ = false, last_r_ = false, mod_ = false, pad_ = false;
    uint32_t since_ = 0;
};

struct RawKeySpec {
    uint16_t reg_key;                     // RAWKEY: a write queues {release, code}; a read says in b0 that 8 more events fit
    const uint8_t *hid;                   // the machine's code for each HID usage 0 .. nhid-1, 0xFF none
    uint8_t nhid;
    const uint8_t *mod;                   // ... for each bit of the report's modifier byte
    uint8_t caps_usage, caps_code;        // the lock key (usage 0xFF: the core has none)
    // Held-keys mode (T141 P2, the C128): the core has no key queue but registers that hold the keys down. With `held` set, reg_key / hid / mod
    // are not used: the application calls held() with the HID usages down (modifier bits as 0xE0 + bit) whenever that set changes, and with
    // none when the menu opens. The menu key is not in the set, F10 stays a menu key (rawkeys_active() is false).
    void (*held)(CoreCtx *c, const uint8_t *usages, int n);
};


#endif
