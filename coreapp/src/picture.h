// The "Picture" setting every core application has (T107, ADR-0057): the person chooses the HDMI mode, and the
// picture's scale and position follow. It is added to the core's own settings when the application starts, so no
// descriptor declares it and a core added tomorrow has it with no line of its own.
#ifndef COREAPP_PICTURE_H
#define COREAPP_PICTURE_H

#include "desc.h"
#include "ctx.h"
#include "edid.h"
#include "picmodes.h"

// The operation behind the Picture item (the base contributor registers it, picture_register).
#define PICTURE_OP "picture.apply"
#define SCALE_OP   "scale.apply"           // T107 D8
#define SMOOTH_OP  "smooth.apply"          // T164 Q3
#define FOLLOW_OP  "follow.apply"          // T234
#define ANALOG_OP  "analog.apply"          // T259 P5 D12
#define AVCOL_OP   "avcolour.apply"        // T259 D32

// T164 G11-G14: what the application knows about the screen and the gateware when it builds the items.
struct PictureEnv {
    uint16_t mask;            // the rows the screen takes (video_modes_offered(), EDID_ROW_MASK when nobody asked)
    uint16_t native;          // T187 D5: the rows its short video descriptors flag as native (0: none known)
    bool gateware;            // the host's status register answered (video_gateware_present()): Scale and Smoothing, the exact mode, the 1 s status wait
    int sys;                  // the machine's 50/60 Hz family (VID_SYS_*), -1: what video_current says
    bool vic_scale;           // T222: the gateware scales the VIC's picture with a scale register (video_gateware_vic_scale()): a core with no frame buffer gets a Scale item
    bool vic_smooth;          // T227: that gateware also smooths (video_gateware_vic_smooth(), register 0x4F0B): the Scale item gets a Smoothing item after it
    bool follow;              // T234: the gateware has Frame follow (video_gateware_follow(), register 0x4F02): a frame-buffer core gets the item Frame follow after the others. Last: the initialisers of the tests leave it 0
    bool no_edid;             // T235 §5: no EDID or a corrupt one (mask is then EDID_LIST_NONE, which a valid EDID naming exactly the six television rows gives too). Last, as follow
    bool av;                  // T259 P5: the gateware has the A/V port register (video_gateware_av(), 0x4F0A): every core gets the item Analog. Last, as follow
    bool av_col;              // T259 D32: the gateware also has the A/V colour system setting (video_gateware_av_colour(), 0x4F0A b6:5): the item A/V colour follows Analog. Last, as follow
    uint32_t edid_id;         // T288 D5: picture_edid_id of the EDID bytes read, 0: none. Last, as follow: the initialisers of the tests leave it 0
};

// out = *d with the Picture item after d's own settings; for every frame-buffer core on a host whose gateware scales (env->gateware), Scale and
// Smoothing follow it; a core whose picture is the VIC (no frame buffer) on a gateware with the VIC scaler (env->vic_scale, T222) gets Scale (0x4F01), and Smoothing too when env->vic_smooth (T227, 0x4F0B). `store` holds the merged array (SETTINGS_MAX items) and has to outlive `out`. Returns null, or the reason when the core has no
// room for the items or declares a key itself. The menu, the boot sequence and the settings read the merged copy (CoreCtx::desc points at it), never
// the table's original. The Picture list is "Default from Host", "Default from EDID" and the resolutions of video_modes_hdmi_list() for the mask and the machine's family (D11a, Q6; T259 D12, T235 D4: no rate in the choice, the rate is the machine's);
// T316 D2: for a frame-buffer core on the gateware whose descriptor names its table (CoreDesc::picture_rows), every resolution of the table, each at the System Mode's rate where the table
// has that row, whatever the screen names; the page marks the rows the screen's EDID names. On a gateware that has the A/V port register (env->av) the item Analog follows the others (from Host, Off, RGB, S-Video; T259 D12, D13);
// env null: every row, no gateware.
const char *picture_extend(const CoreDesc *d, CoreDesc *out, Setting *store, const PictureEnv *env = 0);
// The board's answer, for run.cc: reads the EDID and probes the gateware.
void picture_env_read(PictureEnv *env, int sys);

// T187 D5: what the mode list of the Picture page shows (PictureModes, picmodes.h; the host fills the same struct): row 0 Default from Host, row 1 Default from EDID, row n + 1 the n-th
// resolution (the order of the item's values).
void picture_modes(CoreCtx *c, PictureModes *out);

// Index of the Picture item in c->desc->settings, -1 when the descriptor is not an extended one.
int picture_index(const CoreDesc *d);

// The item's apply (WHEN_LIVE). value 0 is Default from Host: the mode the host is set to (host.cfg [Video] Mode, read at picture_start; D10c) when the screen takes it,
// else the mode the host handed over, else the best the screen offers (D11c; without the gateware the core's own wish); value 1 is Default from EDID: the screen's preferred (native) mode;
// value n + 1 is the n-th resolution of the list, at the machine's rate (T259 D12). Sets the mode when it differs from the one the picture is in, then lets the scale
// and the position follow, and starts the confirm-or-revert wait of Q7 (picture_service).
void picture_apply(CoreCtx *c, int value);

// Index of the Scale / Smoothing items (a frame-buffer core on a gateware host has them), -1 otherwise; their applies.
int scale_index(const CoreDesc *d);
int smooth_index(const CoreDesc *d);
int follow_index(const CoreDesc *d);                 // T234: -1 when the gateware has no Frame follow
int avcol_index(const CoreDesc *d);                 // T259 D32: -1 when the gateware has no A/V colour setting
int analog_index(const CoreDesc *d);                 // T259 P5: -1 when the gateware has no A/V port register
void scale_apply(CoreCtx *c, int value);
void smooth_apply(CoreCtx *c, int value);
void analog_apply(CoreCtx *c, int value);            // T259 P5 D12: 0 from Host (the host's F8 row Analogue out, boot.cfg video=), 1 Off, 2 RGB, 3 S-Video: written to 0x4F0A
void avcol_apply(CoreCtx *c, int value);            // T259 D32: 0 Auto (NTSC at 60 Hz and NTSC-50, else PAL), 1 NTSC, 2 PAL: written to 0x4F0A b6:5
void analog_layer(bool shown);                       // T259 D25: the core's shown picture is in the pixel layer (RGB565): the A/V port shows the layer, as HDMI
void follow_apply(CoreCtx *c, int value);            // T234: 0 Off (the host's standard 50 Hz rows, no follow loop), 1 On (T188); the gateware re-tunes like for a mode change

// Start-up: the application is in `hdmi_now` (what the host handed over, -1: nothing) in system `sys` (-1: nothing).
// Takes the mode the stored choice says (Default from Host when there is none), through the same path as a change at run time.
// Returns the mode the picture is in.
int picture_start(CoreCtx *c, int sys, int hdmi_now);

// T224 D2/D3: "Boot safe graphics mode". Puts Picture = Default from Host, Scale = Integer, Smoothing = Off in force for this run (Settings::override_value: nothing is written, the stored values
// stay in the .cfg); only those of the three the core has. Call after the settings are read and before picture_start. Returns how many it overrode.
int picture_safe(CoreCtx *c);

// T140 D24: the System Mode (0 PAL, 1 NTSC, 2 PAL-60, 3 NTSC-50, the order of t_video_mode) of a core whose clock follows it: the HDMI mode stays, the
// host's PLL and scan registers go to `sys` through the same call a change of the Picture makes, video_current and the Video follow. The caller writes the
// core's own format bits (CoreIo::video_format) after it. No change, no call. T316 (2): off the VIC path the HDMI moves only to a row the Picture list offers (EDID_ROW_MASK; an opted-in
// table's row when the choice in force is a resolution of that list); otherwise the row stays, and the page's System Mode, the list's family and the capture's family still follow `sys`.
void picture_set_system(CoreCtx *c, int sys);

void picture_register(OpRegistry &r);       // Picture, Scale and Smoothing

// T164 G12, Q7: called on every pass of the application's loop, menu open or not. Every ~500 ms it looks at the hot-plug line and the screen's
// signature; a screen it has not seen is read again, the list is rebuilt, and when the running row is not in the new mask the best row is applied
// once. Every mode change (menu, REST, web) is held for the host's Confirm time (T395 D5, picture_confirm_ms): picture_confirm_key() keeps it, the time running out puts the
// previous mode and the previous Picture value back. Returns PS_* bits.
#define PICTURE_POLL_MS    500
#define PS_LIST_CHANGED 1       // the Picture list or the mode changed: the menu is built again
#define PS_CONFIRM_ASK  2       // a confirm wait began: show the question
#define PS_CONFIRM_END  4       // it ended (kept or reverted): take the question away
int picture_service(CoreCtx *c);
bool picture_confirm_pending();
int picture_confirm_left_s();   // whole seconds left
uint32_t picture_confirm_ms();  // T395 D5: the whole time of the question: the host's choice, frozen when the question began
void picture_confirm_key();     // any key keeps the mode
// T288 D5: the fingerprint of an EDID's bytes. picture_auto(true) brackets the application of the stored settings at a start (boot_apply_settings): a Picture change in there asks only when the
// EDID names no row of the family that runs and this screen did not keep it before (picture_screen_confirmed: the core's settings hold it). A person's change always asks.
uint32_t picture_edid_id(const uint8_t *edid, int len);
void picture_auto(bool on);
bool picture_screen_confirmed(Settings *st, int hz);
int picture_confirm_hint_hz(void);                                  // T288 D2: 50 or 60 when the question up asks about a family the screen's EDID does not report, else 0
bool picture_confirm_keeps_family(void);                            // T288 D6: true on the VIC path: the timeout brings back the resolution, not the rate
void picture_confirm_names(char *now, int nn, char *prev, int pn);   // T187 D5: "1280 x 720, 50.0 Hz" (the mode that came up) and the mode that comes back
const char *picture_take_result(void);   // T187 D4: the chip text once the question ended (kept / back to ...), null when there is none; read once
void picture_confirm_revert();  // the previous mode comes back now (the answer "no" of the service)


#endif
