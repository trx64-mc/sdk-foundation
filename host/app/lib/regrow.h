// What F5 says about one row of the registry client, for the board's list and for the web page alike: the version the row shows, and what RETURN does on it. Plain functions over
// RcRow, so tests/hostapp/test_regclient.cc holds them against what RegClient::install really answers. Not part of the app's boundary (regapp.h does not include it).
#ifndef HOST_REGROW_H
#define HOST_REGROW_H

#include "regclient.h"

// A row marked installed shows the version that is installed: the list may hold another one (a patch whose newer version does not fit yet, RCF_HOLDS, or a list that is behind)
inline const char *rc_row_version(const RcRow &r, const char *listed)
{
    return r.mark == RCM_INSTALLED && r.installed[0] ? r.installed : listed;
}

// "install", "update" or "bind" (a file without a source record is replaced and gets one); "" when the row is refused: by the client (RCR_CURRENT, RCR_OTHER_SOURCE, RCR_NO_FIT, no entry)
// or, for a host that is not newer than the one that runs, here alone (T391 D5: the client downloads it, D)
inline const char *rc_row_act(const RcRow &r, int kind)
{
    if (r.entry < 0 || (r.flags & (RCF_OTHER_SOURCE | RCF_PENDING))) {   // T407 E5: not read yet: no action
        return "";
    }
    if (kind == RCK_HOST) {
        return (r.flags & RCF_HOST_NEWER) ? "update" : "";
    }
    const bool there = (r.flags & RCF_INSTALLED) != 0, bind = r.mark == RCM_NOSOURCE;
    if (kind == RCK_PATCH) {
        if ((there && !bind && !(r.flags & RCF_NEWER)) || ((r.flags & RCF_HOLDS) && r.fit != RCP_FITS)) {
            return "";
        }
        return bind ? "bind" : there ? "update" : "install";
    }
    return r.mark == RCM_INSTALLED ? "" : bind ? "bind" : r.mark == RCM_UPDATE || r.mark == RCM_SKIPPED ? "update" : "install";
}

#endif
