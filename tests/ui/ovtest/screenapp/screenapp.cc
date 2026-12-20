// The test application of the screen scenario S4 (T335 D1): an application takes the picture while the machine is frozen, shows a picture of its own, stays two seconds and RETURNS
// without calling give_back. The base has to take the picture back when the application ends (screensvc.cc drop_owner, called from LibLoader's release of the image), so the
// menu shows again. Built by tests/ui/ovtest/build.sh against the SDK package (APP_KIND app); the feature starts it with the operation app.open.
#include "libapi.h"
#include "libfmt.h"
#include "svc_screen.h"

enum { W = 64, H = 36 };

extern "C" __attribute__((visibility("default"))) int app_main(const LibApi *api, AppCtx *ctx)
{
    (void)ctx;
    if (!LIB_API_COVERS(api, screen) || !api->screen) {
        return 1;
    }
    if (api->screen->take(0, 0) != SCR_OK) {
        return 2;
    }
    void *raw = api->mem->malloc(W * H * 2 + 15);
    SvcScreenInfo i;
    i.size = sizeof(i);
    if (!raw || api->screen->info(&i) != SCR_OK || !i.out_w || !i.out_h) {
        return 3;
    }
    uint16_t *px = (uint16_t *)(((uintptr_t)raw + 15) & ~(uintptr_t)15);
    for (int k = 0; k < W * H; k++) {
        px[k] = 0xF800;                                                      // red: nothing white
    }
    const int f = i.out_w / 2 / W < i.out_h / 2 / H ? i.out_w / 2 / W : i.out_h / 2 / H;
    const int ow = (i.caps & SCR_CAP_FREE_SIZE) ? i.out_w / 2 : W * (f < 1 ? 1 : f > 3 ? 3 : f);
    const int oh = (i.caps & SCR_CAP_FREE_SIZE) ? i.out_h / 2 : H * (f < 1 ? 1 : f > 3 ? 3 : f);
    const SvcSurface sf = { px, (uint32_t)W * H * 2, W, H };
    if (api->screen->show(&sf, (i.out_w - ow) / 2, (i.out_h - oh) / 2, ow, oh) == SCR_OK) {
        api->screen->wait_flip(200);
    }
    for (int s = 0; s < 40; s++) {                                           // two seconds, 50 ms apiece
        api->sys->delay_us(50000);
        api->sys->yield();
    }
    return 0;                                                                // no give_back: the base takes the picture back
}
