// T187 D5 (GitHub #50): the Picture page both applications show - the host's F8 Picture row and V key, the core's Video > Picture row. The rows, their texts, the
// cursor and the keys live here, once; each application only draws the rows and applies the mode (picture.apply in the core, hv_user_set in the host).
#ifndef COREAPP_PICMODES_H
#define COREAPP_PICMODES_H

#include <stdint.h>
#include "videomode.h"

// A core's page: row 0 is "Default from Host", row 1 "Default from EDID" (T259 D12), row n + 1 the n-th resolution of the list (the order of the Picture item's values, so the
// row index is the item's value). The host's own page: row 0 Auto, then the resolutions. `refresh_dhz` is the pixel
// clock over the raster of the row the gateware is asked for (tenths of Hz, 0: unknown); `now`: the mode the picture is in (Auto's row too when Auto is the choice);
// `native`: the screen flags it as its native one.
struct PictureModeRow {
    char name[48];
    uint32_t refresh_dhz;
    bool now, native;
    int mode;                 // the table row (0-11), -1 for the defaults and for the host's rows (they have a resolution only)
    bool named;               // the screen's EDID names this row (the mark beside the rate)
};
#define PIC_ROWS_MAX 9        // room for the resolutions of a Picture list (at most VID_HDMI_COUNT, 6; 9 is the rows of hdmi_modes.vh that T235's list held)
#define PIC_DEFAULT_ROWS 2    // T259 D12: the rows of a core's Picture item before its resolutions (Default from Host, Default from EDID)
struct PictureModes {
    int n;                    // rows, the defaults included
    int ndefault;             // the rows before the resolutions: PIC_DEFAULT_ROWS in a core, 0 (= 1: Auto) in the host's page
    const char *msys_name;    // T235 D4: the System Mode the rate follows ("PAL 50 Hz"); null: the page says nothing about it (the host's page)
    int cur;                  // the row of the choice in force (a default or a resolution)
    bool fallback;            // a listed row is of the other 50/60 Hz family than the machine's (the screen names none in the machine's)
    bool sys60;               // the machine's family is 60 Hz (for the wording of the fallback line)
    bool no_edid;             // the screen named nothing: the television rows are listed
    bool vic;                 // T288: the VIC path - the gateware runs the machine's family on every row (mode_req.v), so each row shows that family's rate and `native`, and no row is a fallback
    PictureModeRow row[PIC_DEFAULT_ROWS + PIC_ROWS_MAX];
    bool table;               // T316 D2: the resolutions are the core's table, not the screen's list: a row the EDID names carries the mark "EDID" and the foot says what it means
};

// Refresh of a row of the mode table in tenths of Hz (pixel clock over the raster), 0 when the row is unknown. Rows 3, 4, 5 (the PC modes at 50 Hz) are not in the host's table
// (edid_row): a core's table that has one (T316 P4, the Amiga's row 5) runs it at the raster of tools/hdmi_modes.py MODES[(0, 3..5)], exactly 50.000 Hz each: 500.
uint32_t picmodes_row_dhz(int row);
// Fills row i: `hdmi` the resolution it asks for (-1: unknown), `msys` the machine's family, `now_hdmi` the resolution in force (-1: none), `cur_auto` the choice is Auto.
void picmodes_set_row(PictureModes *pm, int i, const char *name, int hdmi, uint16_t mask, uint16_t native, int msys, int now_hdmi, bool cur_auto);
// T316 D2: the same for a row of a core's table (PictureModes::table): `row` is the table row it runs, `named` the screen's mask (the mark "EDID" when it has the row; 0: no marks).
void picmodes_set_row_at(PictureModes *pm, int i, const char *name, int row, uint16_t named, uint16_t native, int msys, int now_hdmi, bool cur_auto);

// "1280 x 720, 50.0 Hz" for the resolution as the screen's list asks for it in family `sys` (the name alone when the raster is unknown, "the previous mode" for none).
void picmodes_mode_text(uint16_t mask, int sys, int hdmi, char *out, int n);

// Text of a row's columns: "50.0 Hz" (empty when unknown) and the tag at its end ("now", "native", "now  native", empty).
void picmodes_refresh_text(const PictureModes *pm, int i, char *out, int n);
void picmodes_tag_text(const PictureModes *pm, int i, char *out, int n);
// The one line above the rows.
void picmodes_info(const PictureModes *pm, char *out, int n);
// The confirm question's body: the mode that came up, the seconds, the mode that comes back, the keys.
void picmodes_confirm(int left_s, const char *now, const char *prev, char *out, int n);
// T288 D2: the same with the hint line under the mode that came up; `hint_hz` 50 or 60 names the family the screen's EDID does not report, 0: no hint (the text of picmodes_confirm).
// `keeps_family` (T288 D6): the VIC path, where the timeout brings back the previous resolution but not its rate: the text says so.
void picmodes_confirm_hint(int left_s, const char *now, const char *prev, int hint_hz, char *out, int n, bool keeps_family = false);
// The hint line alone ("Your screen does not list 50 Hz - it may still work. Do you see the picture?", T288 D6), empty for hint_hz 0.
void picmodes_hint_text(int hint_hz, char *out, int n);
// The keys line of the question (the key bar under the question shows the same, not the page's keys).
const char *picmodes_confirm_keys(void);
// The chip text after the question ended: kept, or the mode that came back.
void picmodes_kept_text(const char *name, char *out, int n);
void picmodes_back_text(const char *prev, char *out, int n);

// The cursor and keys. The application maps its keys to PMK_*.
enum { PMK_UP, PMK_DOWN, PMK_HOME, PMK_END, PMK_OK, PMK_BACK, PMK_OTHER };
enum PmAct { PMA_NONE = 0, PMA_REDRAW, PMA_APPLY, PMA_CLOSE };
// The cursor rule on its own (the core's menu keeps its cursor in the pick stage it shares with other pages).
PmAct picmodes_key(int *sel, int n, int cur, int pmk);
struct PicPage {
    PictureModes pm;
    int sel;
};
void picpage_open(PicPage *p, const PictureModes *pm);                 // the cursor on the choice in force
void picpage_refresh(PicPage *p, const PictureModes *pm, bool keep);   // after a change or a hot-plug; keep: the cursor keeps its mode by name, else the one in force
// PMA_APPLY: apply row p->sel. OK on the choice in force closes (nothing to apply); BACK closes; browsing applies nothing.
PmAct picpage_key(PicPage *p, int pmk);

#endif
