#include "webpkg.h"
#include <string.h>

#include "webui_pkg.inc"

const char *webpkg_version() { return WEBUI_PKG_VERSION; }
const char *webpkg_csp() { return WEBUI_PKG_CSP; }
int webpkg_count() { return WEBUI_PKG_COUNT; }
const WebPkgFile *webpkg_at(int i) { return i >= 0 && i < WEBUI_PKG_COUNT ? &webpkg_files[i] : 0; }
const WebPkgFile *webpkg_find(const char *name)
{
    for (int i = 0; i < WEBUI_PKG_COUNT; i++) {
        if (!strcmp(webpkg_files[i].name, name)) {
            return &webpkg_files[i];
        }
    }
    return 0;
}
