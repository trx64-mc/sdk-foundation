// SPDX-License-Identifier: GPL-3.0-or-later
#include "bmp.h"

static void le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

uint32_t bmp565_header(uint8_t *out, int w, int h)
{
    const uint32_t img = (uint32_t)w * 2u * (uint32_t)h, size = BMP565_HEADER + img;
    for (int i = 0; i < BMP565_HEADER; i++) {
        out[i] = 0;
    }
    out[0] = 'B'; out[1] = 'M';
    le32(out + 2, size);
    le32(out + 10, BMP565_HEADER);       // the pixels start after the masks
    le32(out + 14, 40);                  // BITMAPINFOHEADER
    le32(out + 18, (uint32_t)w);
    le32(out + 22, (uint32_t)h);         // positive: bottom-up rows
    out[26] = 1;                         // planes
    out[28] = 16;                        // bits a pixel
    le32(out + 30, 3);                   // BI_BITFIELDS
    le32(out + 34, img);
    le32(out + 38, 2835);                // 72 dpi
    le32(out + 42, 2835);
    le32(out + 54, 0xF800);              // the masks of red, green, blue
    le32(out + 58, 0x07E0);
    le32(out + 62, 0x001F);
    return size;
}

void str_add(char *out, int cap, int *pos, const char *text)
{
    while (*text && *pos < cap - 1) {
        out[(*pos)++] = *text++;
    }
    out[*pos] = 0;
}

void str_num(char *out, int cap, int *pos, uint32_t v, int digits)
{
    char d[12];
    int n = 0;
    do {
        d[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v && n < 11);
    while (n < digits && n < 11) {
        d[n++] = '0';
    }
    while (n && *pos < cap - 1) {
        out[(*pos)++] = d[--n];
    }
    out[*pos] = 0;
}
