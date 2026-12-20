// Base 4.5 (T335), group `screen`, the screen service: a library or an application takes the whole picture while the machine is frozen, draws it into buffers of its own, has the base flip
// the pixel layer to the finished one, and gives the picture back. It joins LibApi as `const SvcScreen *screen`, after `wb`; a library built before the group never reads it (its LibApi is
// smaller), a loader without a core leaves it null.
//
// What the group is, in the words of the decisions (T335 D1-D7):
//   - The picture is the caller's from take() until give_back(), the end of the caller (a released library, an application that returns), or the menu key. While it is, the base draws nothing on
//     the pixel layer (no menu, no element, no still); the menu and the machine's freeze go on underneath, and the keys still reach the menu's page or the application's session, only the menu
//     key does not: one press of it belongs to the base, takes the picture back and calls `lost` (D6). What the base restores is exactly what it had: the menu, the layer's registers, its picture.
//   - The caller draws into RGB565 buffers of its own (16-byte aligned, in the memory the base's allocator gives: `api->mem`), never into the one that is shown. show() names the finished buffer;
//     the layer is flipped to it at the next frame start (the layer's PX_BACK), so the picture is never half drawn. Of two buffers, the caller draws into the one that is not shown, calls show(), waits
//     for the flip with wait_flip(), and draws the next picture into the other one.
//   - The picture lies where the caller says, in output pixels of the active area of the video mode (info() says how big it is): the buffer's w x h pixels are shown at x, y, out_w x out_h. A layer
//     with a free output size (SCR_CAP_FREE_SIZE) scales to any out_w x out_h; one without (TRX64-Ultimate's) shows each pixel as a whole factor S x S, S = the largest whole number that fits out_w x out_h
//     (at most 3): the caller lays out for S * w x S * h. A change of the buffer's size or place switches the layer off for a moment (a layer whose geometry changes under a shown frame tears);
//     the same size and place at every call is the flip alone.
//   - The base is black (D2): what the layer does not cover, and the layer before the first show(), is black.
//   - A freeze (the menu key, freeze() of a library) sets the core's Volume register to 0 without changing the stored setting, and the end of the freeze writes the stored value back (D3).
//
// Contracts of the whole group:
//   - Any task may call, but not an interrupt. A call checks its arguments at once and answers with the result below. take() and give_back() wait (200 ms at most) until the base's main loop has
//     taken the layer or given it back; show() writes the layer's registers in the caller's task and does not wait for the flip.
//   - `lost` runs on the base's main loop task, after the layer is the base's again; it must not block, and it must not call take(), show() or give_back() for the picture it lost.
//   - No call takes a CoreCtx.
#ifndef COREAPP_SVC_SCREEN_H
#define COREAPP_SVC_SCREEN_H

#include <stdint.h>
#include <stdbool.h>
#include "svc_overlay.h"                 // SvcSurface

#ifdef __cplusplus
extern "C" {
#endif

// Results. 0 is done; every error is negative; error() says it in words.
enum {
    SCR_OK = 0,
    SCR_E_NOSERVICE = -1,                // the service is not up (no core runs, or the loader has no core)
    SCR_E_NOTFROZEN = -2,                // take() needs the machine held for the menu (freeze() first, or the menu key)
    SCR_E_TAKEN = -3,                    // another library or application holds the picture
    SCR_E_NOTHELD = -4,                  // the caller does not hold the picture (never took it, or the base took it back)
    SCR_E_ARG = -5,                      // a buffer that is not valid (no pixels, `bytes` is not w * h * 2, not 16-byte aligned, w or h 0), a size or a flag the service does not take
    SCR_E_NOFRAME = -6,                  // grab(): the machine has no complete frame
    SCR_E_FLIP = -7,                     // wait_flip(): the flip did not come in time
    SCR_E_LAYER = -8                     // take(): the UI task did not hand the layer over within 200 ms; nothing is held, the base keeps the picture
};

// What the layer can do (SvcScreenInfo::caps).
enum {
    SCR_CAP_FREE_SIZE = 1,               // show() scales to any out_w x out_h (else a whole factor, above)
    SCR_CAP_FLIP = 2,                    // show() flips at the next frame start and wait_flip() waits for it
    SCR_CAP_KEY = 4,                     // key() works: pixels of one colour let what is under the layer through
    SCR_CAP_ALPHA = 8                    // alpha() works: a global alpha of the whole layer
};

// What is true now (SvcScreenInfo::state).
enum {
    SCR_ST_FROZEN = 1,                   // the machine is held for the menu: take() is allowed
    SCR_ST_HELD = 2,                     // the caller holds the picture
    SCR_ST_OTHER = 4                     // another one holds it
};

// Flags of freeze().
enum {
    SCR_FREEZE_TAKE = 1                  // the picture is the caller's as soon as the freeze has begun (no menu shows): take() with the same `lost`
};

typedef struct SvcScreenInfo {
    uint32_t size;                       // the caller sets sizeof(SvcScreenInfo) of its header; info() answers SCR_E_ARG for another value
    uint32_t caps;                       // SCR_CAP_*
    uint32_t state;                      // SCR_ST_*
    uint16_t out_w, out_h;               // the active area of the video mode, output pixels (what show() places the picture in); 0: not known
    uint16_t canvas_w, canvas_h;         // the canvas of the base's menu (text() and the overlay group count in it)
    // Where the live picture of the machine lies in the output, as far as the base knows it: an estimate of the base's own model, not what a core's own scaler shows (a core that scales its picture itself, trx64u,
    // lays it out otherwise: it knows better). pic_w 0: the base does not know.
    int16_t pic_x, pic_y;
    uint16_t pic_w, pic_h;
} SvcScreenInfo;

typedef struct SvcScreen {
    uint32_t size;
    // The picture is the caller's. The machine has to be frozen (SCR_E_NOTFROZEN); one owner at a time (SCR_E_TAKEN; a second take() of the owner replaces `lost`). `lost` (null: none) is called
    // with `user` when the base takes the picture back: by the menu key, or because the menu closes for another reason (a library's exit_to_machine, the person's close); it is not called by give_back()
    // or by the end of the caller.
    int (*take)(void (*lost)(void *user), void *user);
    // The picture is the base's again, as it was before take(). SCR_E_NOTHELD when the caller does not hold it.
    int (*give_back)(void);
    // Fills `out` (its `size` first): what the layer can do, the output and the canvas, the live picture. Valid at any time, also without the picture.
    int (*info)(SvcScreenInfo *out);
    // The buffer is the next picture: its w x h pixels (RGB565, stride w) at x, y of the output, shown out_w x out_h big (see the group's text). The layer is flipped to it at the next frame start;
    // the buffer is the base's to read until the flip is done (wait_flip(), or the next show()) and must not be drawn into. SCR_E_NOTHELD, SCR_E_ARG (out_w or out_h 0, or a size the layer cannot show).
    int (*show)(const SvcSurface *buffer, int x, int y, int out_w, int out_h);
    // Waits until the last show() is flipped, at most timeout_ms. 0 when it is, SCR_E_FLIP when it is not, SCR_E_NOTHELD.
    int (*wait_flip)(uint32_t timeout_ms);
    // The colour key (pixels of exactly this RGB565 colour show what lies under the layer) on or off, and the global alpha of the layer (255 opaque). Both are the caller's while it holds the picture and
    // are the base's again at give_back(); their default at take() is key off, alpha 255.
    int (*key)(bool on, uint16_t rgb565);
    int (*alpha)(uint8_t alpha);
    // Writes `s` into the buffer with the base's fonts (the one of the menu's captions), its top left at x, y, in the RGB565 colour; clipped to the buffer. As the overlay group's text(): drawn by the base's
    // main loop within a frame or two; show() waits for the calls made before it.
    void (*text)(const SvcSurface *buffer, int x, int y, const char *s, uint16_t colour);
    // Paints the frame the machine drew last into the buffer: the picture fitted to pic_w x pic_h pixels with its top left at x, y of the buffer; only the part inside the buffer is written. In the colours of the
    // overlay group's still (the person's palette, or the source the library set with overlay->still_palette). SCR_E_NOFRAME when there is none (the buffer is then unchanged). Not from an interrupt.
    int (*grab)(const SvcSurface *buffer, int x, int y, int pic_w, int pic_h);
    // Starts a freeze as the menu key does (the same path: the core's freeze_start hook, the volume to 0, then the menu, or with SCR_FREEZE_TAKE the picture of the caller). A machine that is held
    // already is not frozen again; with SCR_FREEZE_TAKE the picture is taken. Only files the request: the main loop takes it at its next pass, state in info(). SCR_E_ARG for a flag it does not know,
    // SCR_E_NOSERVICE while the core has not started.
    int (*freeze)(uint32_t flags, void (*lost)(void *user), void *user);
    // The words of an SCR_* code.
    const char *(*error)(int code);
} SvcScreen;

#ifdef __cplusplus
}
#endif

#endif
