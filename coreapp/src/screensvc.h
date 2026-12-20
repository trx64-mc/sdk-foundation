// PROVENANCE: follows the model of TRX64-Ultimate's software/ultimate-app/software/io/c64/trx_video.cc (GPL-3.0, commit f2df567fc): the freeze takes the pixel layer from the LVGL menu
// (trx_lv_yield_layer), the application draws into the buffer that is not shown and flips the layer to it at the next frame start (trx_video_tw_bar, flip_to). Changed: no code is copied; the layer
// is not taken for good but handed back (trx_lv_suspend/resume of the MultiCore port), the buffers are the caller's, not the base's, and the placement is the caller's (output pixels).
//
// The screen service of the base (T335, T239.3 SDK group `screen`): who holds the pixel layer for a caller, and the layer's registers while it does. Pure logic: the layer's registers are a PxPort
// (the board's trx_io_write32 or a test's recorder), the board (the UI task's layer, the frozen state, the output's size) is the ScreenHost below. The calls are svc_screen.h.
//
// The holder: the service tells the overlay service (OverlaySvc::app) that the layer is the caller's: LVGL idles, nothing of the base is drawn. The base gets the layer back by the same call
// (the menu key, the end of the caller, the caller's give_back()), and LVGL redraws the whole screen and writes the layer's registers again, which is "exactly the state before".
#ifndef COREAPP_SCREENSVC_H
#define COREAPP_SCREENSVC_H

#include <stdint.h>
#include <stdbool.h>
#include "svc_screen.h"
#include "video.h"

#define SCR_OWNER_NONE (-100)
#define SCR_FREEZE_WAIT_MS 5000              // a freeze() request that has not become a freeze by then is dropped
#define SCR_FLIP_MAX_W 960                   // the layer's line buffer (trx_lv_port.h: W <= 960)
#define SCR_OUT_MAX_W 1920
#define SCR_OUT_MAX_H 1080

struct ScreenOut {
    uint32_t caps;                           // SCR_CAP_* the layer has
    int out_w, out_h;                        // the active area of the mode, 0: not known
    int canvas_w, canvas_h;
    bool pic;                                // the base knows where the live picture lies
    int pic_x, pic_y, pic_w, pic_h;
};

// The board, as the service asks it.
class ScreenHost {
public:
    virtual ~ScreenHost() { }
    // A mutex around the service's state and the layer's registers (calls come from any task); not a critical section: the register writes of a flip call into FreeRTOS. It is never held across layer_app().
    virtual void lock() { }
    virtual void unlock() { }
    // The machine is held for the menu (the core has started, the menu is open): the state take() needs.
    virtual bool frozen() = 0;
    virtual bool started() = 0;
    // The layer is the caller's (on) / the base's again (off): OverlaySvc::app. true when the UI task has done it before the call returns; false when it did not within its 200 ms (or the overlay is not up).
    virtual bool layer_app(bool on) = 0;
    // The text calls made before are drawn (OverlaySvc::flush_text).
    virtual void flush_text() { }
    virtual void out_info(ScreenOut *o) = 0;
    // The menu key's open: the main loop starts a freeze as the key does (uiapp_local_open). The main loop only.
    virtual void open_menu() = 0;
    virtual uint32_t now_ms() { return 0; }
    virtual void log(const char *line) { (void)line; }
};

class ScreenSvc {
public:
    ScreenSvc(PxPort *px, ScreenHost *host);

    // The core is up / gone. clear(): a holder is dropped without a call, the layer is the base's.
    void set_enabled(bool on);
    bool enabled() const { return enabled_; }

    // The SDK calls. `owner` is the library's slot (OverlaySvc's numbering) or an application's.
    int take(int owner, void (*lost)(void *), void *user);
    int give_back(int owner);
    int info(int owner, SvcScreenInfo *out);
    int show(int owner, const SvcSurface *buffer, int x, int y, int out_w, int out_h);
    int wait_flip(int owner, uint32_t timeout_ms);
    int key(int owner, bool on, uint16_t rgb565);
    int alpha(int owner, uint8_t a);
    int freeze(int owner, uint32_t flags, void (*lost)(void *), void *user);
    // D1: the owner ended (a library released, an application that returned): the layer is the base's again, no call.
    void drop_owner(int owner);
    static const char *error(int code);

    // The main loop's side (the UI task).
    bool held() const { return owner_ != SCR_OWNER_NONE; }
    // D6: the menu key. true: the caller held the picture, it is the base's again and `lost` was called, and the key is spent.
    bool menu_key();
    // The menu is closing for another reason (a library's exit_to_machine, the REST close): the same take-back, with `lost`. true: it held.
    bool menu_closing() { return take_back(true); }
    // One pass: a freeze() request is opened (the menu key's path) and, with SCR_FREEZE_TAKE, taken when the machine is held; a request that waits longer than SCR_FREEZE_WAIT_MS goes.
    void pass();

private:
    bool take_back(bool call_lost);
    void write_set(const SvcSurface *b, int x, int y, int ow, int oh);
    uint32_t ctrl(bool on) const;
    int check(int owner) const;                // SCR_OK when `owner` holds the picture
    PxPort *px_;
    ScreenHost *host_;
    bool enabled_;
    int owner_;
    void (*lost_)(void *);
    void *lost_user_;
    // what the layer shows now (only while the picture is held)
    bool on_, flip_pending_;
    int bw_, bh_, x_, y_, ow_, oh_;
    uint32_t key_reg_;
    uint8_t alpha_;
    // a freeze() request
    bool freeze_req_, freeze_take_, opened_;
    int freeze_owner_;
    void (*freeze_lost_)(void *);
    void *freeze_user_;
    uint32_t freeze_at_;
};

#endif
