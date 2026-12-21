// SPDX-License-Identifier: GPL-3.0-or-later
// A 16 bit BMP (BI_BITFIELDS, RGB565) of a frame buffer, and two string helpers; no library call, so the host test builds them as they are.
#ifndef EXAMPLE_BMP_H
#define EXAMPLE_BMP_H

#include <stdint.h>

enum { BMP565_HEADER = 66 };

// Writes the 66 header bytes of a w x h picture, rows bottom-up, w * 2 bytes a row (w even). Returns the size of the whole file.
uint32_t bmp565_header(uint8_t *out, int w, int h);

// Appends text (or the decimal of v, at least `digits` digits) to out at *pos, NUL kept, never past cap.
void str_add(char *out, int cap, int *pos, const char *text);
void str_num(char *out, int cap, int *pos, uint32_t v, int digits);

#endif
