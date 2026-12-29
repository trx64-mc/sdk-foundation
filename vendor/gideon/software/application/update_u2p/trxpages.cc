// T351: see trxpages.h.
#include "trxpages.h"
#include "trx_screen.h"
#include <string.h>

enum { A_NONE, A_SELECT, A_WARN };              // what pg_tick does with a cell

static pg_cell_fn put;
static char title[PG_W + 1];
static int step_n, step_of;
static uint32_t bar_px;                         // pixels of the bar that are green
static bool bar_drawn;
static uint8_t sh_code[25][40], sh_color[25][40], sh_anim[25][40];
static bool rainbow_on;
static uint32_t rainbow_t0;

static void cell(int x, int y, uint8_t code, uint8_t color, uint8_t anim = A_NONE)
{
    sh_code[y][x] = code;
    sh_color[y][x] = color;
    sh_anim[y][x] = anim;
    put(x, y, code, color);
}

// max: the cells the text may take; inv = reversed letters (a selected row)
static void text_at(int x, int y, int max, uint8_t color, const char *t, uint8_t anim = A_NONE, bool inv = false)
{
    const int len = (int)strlen(t);
    for (int i = 0; i < max && i < len; i++) {
        uint8_t c = (len > max && i >= max - 2) ? '.' : (uint8_t)t[i];
        c = (c < 0x20 || c > 0x7E) ? '?' : c;
        cell(x + i, y, inv ? c | 0x80 : c, color, anim);
    }
}

static int right_len(const char *t)
{
    const int n = (int)strlen(t);
    return n > PG_W ? PG_W : n;
}

static void text_right(int y, uint8_t color, const char *t, uint8_t anim = A_NONE, bool inv = false)
{
    const int n = right_len(t);
    text_at(PG_X + PG_W - n, y, n, color, t, anim, inv);
}

static void blank_row(int y)
{
    for (int x = 0; x < 40; x++) {
        cell(x, y, ' ', PG_GREY);
    }
}

void pg_init(pg_cell_fn fn, const char *t)
{
    put = fn;
    strncpy(title, t, sizeof(title) - 1);
    step_n = step_of = 0;
    rainbow_on = false;
    pg_bar_reset();
}

static int step_text(char *s)                       // "Step 1 / 9"
{
    int n = 0;
    if (step_n) {
        for (const char *w = "Step "; *w; w++) { s[n++] = *w; }
        if (step_n > 9) { s[n++] = (char)('0' + step_n / 10); }
        s[n++] = (char)('0' + step_n % 10);
        s[n++] = ' '; s[n++] = '/'; s[n++] = ' ';
        if (step_of > 9) { s[n++] = (char)('0' + step_of / 10); }
        s[n++] = (char)('0' + step_of % 10);
    }
    s[n] = 0;
    return n;
}

static char head_text[PG_W + 1];
static uint8_t head_color;

static void draw_head(void)
{
    char s[16];
    const int n = step_text(s), len = (int)strlen(head_text);
    blank_row(PG_HEAD_ROW);
    text_at(PG_X, PG_HEAD_ROW, PG_W, head_color, head_text, head_color == PG_YELLOW ? A_WARN : A_NONE);
    if (n && len + 1 + n <= PG_W) {
        text_at(PG_X + PG_W - n, PG_HEAD_ROW, n, PG_CYAN, s);
    }
}

static void bar_cell(int i)
{
    if (i < 0 || i >= SCR_BAR_CELLS) {
        return;
    }
    const uint32_t full = bar_px / 8, part = bar_px % 8, whole = SCR_BAR_CELLS * 8;
    uint8_t code = ' ';
    if ((uint32_t)i < full) {
        code = PG_FULL;
    } else if (bar_px > 0 && bar_px < whole) {              // the tip: the cell the green ends in, dithered beyond it, and one more dithered cell
        if ((uint32_t)i == full) {
            code = part ? PG_TIP + part : PG_DITHER;
        } else if ((uint32_t)i == full + 1 && part) {
            code = PG_DITHER;
        }
    }
    cell(SCR_BAR_X + i, SCR_BAR_ROW, code, PG_GREEN);
}

void pg_bar_reset(void)
{
    bar_px = 0;
    bar_drawn = false;
}

void pg_bar(uint32_t done, uint32_t total)
{
    uint32_t px = total ? (uint32_t)(((uint64_t)(done > total ? total : done) * (SCR_BAR_CELLS * 8)) / total) : 0;
    if (px <= bar_px && bar_drawn) {
        return;
    }
    const uint32_t from = bar_drawn ? bar_px / 8 : 0;
    if (px > bar_px) {
        bar_px = px;
    }
    const uint32_t to = bar_drawn ? bar_px / 8 + 1 : SCR_BAR_CELLS - 1;
    bar_drawn = true;
    for (uint32_t i = from; i <= to; i++) {
        bar_cell((int)i);
    }
}

void pg_step(int step, int total)
{
    step_n = step;
    step_of = total;
    draw_head();
}

void pg_clear(void)
{
    for (int y = PG_TOP; y <= PG_FOOT_ROW; y++) {
        blank_row(y);
    }
}

void pg_frame(void)
{
    for (int y = 0; y < SCR_FRAME_ROWS; y++) {
        for (int x = 0; x < 40; x++) {
            cell(x, y, scr_code[y][x], scr_color[y][x]);
        }
    }
    const int len = right_len(title);
    for (int i = 0; i < len; i++) {                     // the version in reversed letters, in the middle of the bar
        const int x = PG_X + (PG_W - len) / 2 + i;
        cell(x, SCR_TITLE_ROW, (uint8_t)title[i] | 0x80, scr_color[SCR_TITLE_ROW][x]);
    }
    head_text[0] = 0;
    head_color = PG_WHITE;
    draw_head();
    bar_drawn = false;
    pg_bar(0, 1);
    pg_clear();
}

void pg_head(uint8_t color, const char *text)
{
    pg_clear();
    strncpy(head_text, text, sizeof(head_text) - 1);
    head_color = color;
    draw_head();
}

void pg_text(int row, uint8_t color, const char *text)
{
    blank_row(PG_TOP + row);
    text_at(PG_X, PG_TOP + row, PG_W, color, text, color == PG_YELLOW ? A_WARN : A_NONE);
}

void pg_right(int row, uint8_t color, const char *text)
{
    text_right(PG_TOP + row, color, text);
}

void pg_field(int row, const char *label, const char *value)
{
    blank_row(PG_TOP + row);
    text_at(PG_X, PG_TOP + row, 9, PG_MID, label);
    text_at(PG_X + 10, PG_TOP + row, PG_W - 10, PG_WHITE, value);
}

#define SEL_X0 2                // the reversed bar of a selected row: one cell beside the text on both sides
#define SEL_X1 38

static void select_bar(int y, int x0, int x1)
{
    for (int x = x0; x <= x1; x++) {
        cell(x, y, PG_FULL, PG_GREEN, A_SELECT);
    }
}

void pg_answer(int row, const char *left, const char *mid, const char *right, bool selected)
{
    const int y = PG_TOP + row;
    const uint8_t color = selected ? PG_GREEN : PG_GREY, anim = selected ? A_SELECT : A_NONE;
    blank_row(y);
    if (selected) {
        select_bar(y, SEL_X0, SEL_X1);
        cell(PG_X, y, PG_CHECK_INV, color, anim);
    }
    const int rn = right ? right_len(right) : 0;
    int mx = 0;
    if (mid) {                                          // column 20, further left when the right text is long
        const int n = right_len(mid);
        mx = PG_X + PG_W - rn - 1 - n;
        mx = mx > 20 ? 20 : mx < 12 ? 12 : mx;
    }
    const int end = mid ? mx : PG_X + PG_W - rn;
    text_at(PG_X + 2, y, end - (PG_X + 2) - (rn || mid ? 1 : 0), color, left, anim, selected);
    if (mid) {
        text_at(mx, y, PG_X + PG_W - mx - (rn ? rn + 1 : 0), color, mid, anim, selected);
    }
    if (rn) {
        text_right(y, color, right, anim, selected);
    }
}

void pg_buttons(int row, const char *const *names, int sel)
{
    static const int col[2] = { PG_X + 2, PG_X + 13 };
    const int y = PG_TOP + row;
    blank_row(y);
    for (int i = 0; i < 2; i++) {
        if (i == sel) {
            select_bar(y, col[i] - 3, col[i] + (int)strlen(names[i]));
            cell(col[i] - 2, y, PG_CHECK_INV, PG_GREEN, A_SELECT);
        }
        text_at(col[i], y, (int)strlen(names[i]), i == sel ? PG_GREEN : PG_GREY, names[i], i == sel ? A_SELECT : A_NONE, i == sel);
    }
}

void pg_item(int row, pg_state state, const char *name, const char *value)
{
    const int y = PG_TOP + row;
    const uint8_t text = state == PG_DONE ? PG_GREY : state == PG_NOW ? PG_WHITE : PG_MID;
    blank_row(y);
    if (state == PG_DONE) {
        cell(PG_X, y, PG_CHECK, PG_GREEN);
    } else if (state == PG_NOW) {
        cell(PG_X, y, '>', PG_CYAN);
    }
    const int n = right_len(value);
    text_at(PG_X + 2, y, PG_W - 3 - n, text, name);
    text_right(y, state == PG_NOW ? PG_CYAN : text, value);
}

void pg_part(int row, pg_state state, const char *name, const char *value)
{
    const int y = PG_TOP + row;
    blank_row(y);
    text_at(PG_X, y, PG_W - 1 - right_len(value), state == PG_DONE ? PG_GREY : state == PG_NOW ? PG_WHITE : PG_MID, name);
    text_right(y, state == PG_DONE ? PG_GREEN : state == PG_NOW ? PG_CYAN : PG_MID, value);
}

void pg_foot(const char *left, const char *right)
{
    blank_row(PG_FOOT_ROW);
    if (left) {
        text_at(PG_X, PG_FOOT_ROW, PG_W, PG_MID, left);
    }
    if (right) {
        text_right(PG_FOOT_ROW, PG_MID, right);
    }
}

void pg_rainbow(uint32_t ms)
{
    rainbow_on = true;
    rainbow_t0 = ms;
}

static void recolor(int x, int y, uint8_t color)
{
    if (sh_color[y][x] != color) {
        sh_color[y][x] = color;
        put(x, y, sh_code[y][x], color);
    }
}

#define RAINBOW_ROWS 4          // the logo
#define RAINBOW_MS   50         // per column

void pg_tick(uint32_t ms)
{
    const uint8_t green = (ms / 800) & 1 ? PG_LGREEN : PG_GREEN, warn = (ms / 700) & 1 ? PG_WHITE : PG_YELLOW;
    for (int y = PG_HEAD_ROW; y < 25; y++) {
        for (int x = 0; x < 40; x++) {
            if (sh_anim[y][x] != A_NONE) {
                recolor(x, y, sh_anim[y][x] == A_SELECT ? green : warn);
            }
        }
    }
    if (rainbow_on) {
        static const uint8_t bow[8] = { 2, 8, 7, 13, 5, 3, 14, 4 };
        const int head = (int)((ms - rainbow_t0) / RAINBOW_MS);
        for (int y = 0; y < RAINBOW_ROWS; y++) {
            for (int x = 0; x < 40; x++) {
                const int d = head - x;
                recolor(x, y, (d >= 0 && d < 8 && sh_code[y][x] != ' ') ? bow[d] : scr_color[y][x]);
            }
        }
        rainbow_on = head < 48;
    }
}
