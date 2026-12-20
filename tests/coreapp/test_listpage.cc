// T296: the core application's default for every list: + and - page (the key table, menukeytab.cc, stage KS_PAGING), ahead of the volume keys, behind the core's own key table (KS_CORE), so a
// view can take the keys for itself; Page Down / Page Up are the same intent. The list code's default keys (listwin.h) are the table's keys. No negative control: not a flash or persistence operation.
#include "check.h"
#include "menuintent.h"
#include "listwin.h"
#include "keyboard.h"

static const KeyRow *row_of(int stage, int key, int *cursor)
{
    return menu_keymap_next(stage, key, cursor, 0, 0);
}

int main()
{
    // the table: + and - in the paging stage are a page, the same intent as Page Down / Page Up of the main stage
    int c = 0;
    const KeyRow *down = row_of(KS_PAGING, LISTWIN_KEY_DOWN, &c);
    c = 0;
    const KeyRow *up = row_of(KS_PAGING, LISTWIN_KEY_UP, &c);
    CHECK(down && down->intent == MI_PAGE && down->arg == listwin_key(LISTWIN_KEY_DOWN));
    CHECK(up && up->intent == MI_PAGE && up->arg == listwin_key(LISTWIN_KEY_UP));
    c = 0;
    const KeyRow *pgdn = row_of(KS_MAIN, KEY_PAGEDOWN, &c);
    c = 0;
    const KeyRow *pgup = row_of(KS_MAIN, KEY_PAGEUP, &c);
    CHECK(pgdn && pgdn->intent == MI_PAGE && pgdn->arg == 1 && pgup && pgup->intent == MI_PAGE && pgup->arg == -1);
    CHECK_EQ(menu_keymap_key_of(MI_PAGE, 1), KEY_PAGEDOWN);               // a remote "page" intent names the page keys, not the default + / -
    CHECK_EQ(menu_keymap_key_of(MI_PAGE, -1), KEY_PAGEUP);
    // the order of the stages is the override: the core's own table, then the paging, then the volume, then the grammar
    CHECK(KS_CORE < KS_PAGING && KS_PAGING < KS_VOLUME && KS_VOLUME < KS_MAIN && KS_APP < KS_PAGING && KS_PICK < KS_PAGING && KS_ENTRY < KS_PAGING);
    // the volume rows are logical keys (T296 D2: menu_volume_key (menukeytab.cc) turns the key and the SHIFT into them); no character is a row of the volume stage
    c = 0;
    CHECK(row_of(KS_VOLUME, KEY_VOL_UP, &c) != 0);
    c = 0;
    CHECK(row_of(KS_VOLUME, KEY_VOL_DOWN, &c) != 0);
    c = 0;
    CHECK(row_of(KS_VOLUME, '{', &c) == 0 && row_of(KS_VOLUME, '+', &c) == 0 && row_of(KS_VOLUME, '_', &c) == 0);
    c = 0;
    CHECK(row_of(KS_PAGING, '{', &c) == 0);
    // the old browser-only intent is gone: the browser's + and - are the default
    CHECK(menu_intent_by_name("page_browser") < 0);
    CHECK(menu_intent_by_name("page") > 0);
    DONE("test_listpage");
}
