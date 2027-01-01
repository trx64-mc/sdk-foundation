// T324 D15: the page Apps. The applications that have screens of their own and ask to be shown (`apps_page` in their app.toml), with name and version, as the rows of
// an ordinary menu of the base: RETURN runs the operation `app.open` (as any client would), `<-` leaves. Nothing of a host or a core is in it: whoever draws an
// application's screens (AppHost::session) draws this menu the same way and gives it the keys. One page at a time, menu task only.
#ifndef COREAPP_APPSPAGE_H
#define COREAPP_APPSPAGE_H

#include "appindex.h"
#include "menuctl.h"

// Builds the page from the index as it stands (again when it is up). Null: no application asks for the page (D16), or no memory. `keep`: the application the cursor is
// put on, when it is on the page (apps_page_selected() of the page that is replaced).
MenuCtl *apps_page_open(CoreCtx *c, const AppIndex &idx, MenuHost *mh, const char *keep = 0);
const char *apps_page_selected(void);     // the name of the application in the cursor, "" without a page
void apps_page_close(void);
MenuCtl *apps_page(void);                 // the page that is up, else null

#endif
