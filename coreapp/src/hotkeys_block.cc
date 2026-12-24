// The hotkeys block (T354 step 2): the hotkeys while a core runs (hotkeys.cc) and the USB keyboard as the core's own key events (rawkeys.cc). The kernel names none of it: it walks the table (libtab.h) for the rows and the operation at the place
// BS_KEYS, and asks the table "hotkeys" (hkapi.h HotkeysApi) for everything else. This file is the part a native unit links as it is. No global object with a constructor (the loop's state is made at its first use).
#include "hotkeys.h"
#include "rawkeys.h"

// The F8 rows of the hotkey map (hk_extend) after the picture and home rows, before the application's look; the operation hotkeys.apply between the base set's and the power operations.
const char *hotkeys_extend(int slot, CoreDesc *d, Setting *store)
{
    return slot == BS_KEYS ? hk_extend(d, d, store) : 0;
}

void hotkeys_base_ops(OpRegistry &r, int slot)
{
    if (slot == BS_KEYS) {
        hk_register(r);
    }
}

static HkLoop &loop()
{
    static HkLoop l;
    return l;
}

static uint32_t t_poll(CoreCtx *c)
{
    return loop().poll(c);
}

static bool t_perform(CoreCtx *c, uint32_t fired, char *line, int n)
{
    return loop().perform(c, fired, line, n);
}

static const HotkeysApi g_hotkeys = {
    sizeof(HotkeysApi), hk_extend_tasks, hk_task_keys_text, hk_learn_item, hk_learn_is_modifier, hk_learn_value, hk_value_refused, hk_sys_of, hk_sys_kind, hk_apply,
    t_poll, t_perform, hk_usb_matrix_filter, hk_usb_set_usage_map,
    rawkeys_configure, rawkeys_reset, rawkeys_take_report, rawkeys_menu, rawkeys_pace, rawkeys_active,
};

const void *hotkeys_table(void)
{
    return &g_hotkeys;
}
