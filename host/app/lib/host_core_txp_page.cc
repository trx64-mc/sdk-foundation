// The page of the ESP32 question before a start with a patch (host_core_txp.h): a page of the flows (host_core_flow.h), so a file of its own: the tests that link the patch state
// and not the flows do not need hp_page / hp_line.
#include "host_core_txp.h"
#include "host_core_flow.h"
#include <stdio.h>

// T271 D2, D8: what the page says (the screen draws it, Y boots and N goes back; the question is hostui.cc's confirm_patch_esp, so the direct boot and RETURN ask the same).
void hc_patch_esp_page(HcPage *pg, const HcEspAsk &q)
{
    hp_page(pg, HCT_WARN, "Boot anyway?");
    char a[124];
    snprintf(a, sizeof(a), "%s needs ESP32 firmware %s or newer.", q.name, q.needs);
    hp_line(pg, 0, HCT_INK, a);
    if (q.known) {
        snprintf(a, sizeof(a), "The module has %u.%u.", (unsigned)q.major, (unsigned)q.minor);
    } else {
        snprintf(a, sizeof(a), "The module's version could not be read.");
    }
    hp_line(pg, 1, HCT_WARN, a);
    snprintf(a, sizeof(a), "The author tested it with %s.", q.tested[0] ? q.tested : q.needs);
    hp_line(pg, 2, HCT_INK, a);
    hp_line(pg, 3, HCT_MUTED, "The host changes nothing on the module.");
    snprintf(pg->hint, sizeof(pg->hint), "Y boots the patch anyway    N goes back to the menu");
    hp_yesno(pg, "Boot the patch", 'y', "Back to the menu");
}
