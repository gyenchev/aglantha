/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Baked bitmap font: 16x16 cells in a 256x256 RGBA atlas. */
#ifndef VIEW_FONT_H
#define VIEW_FONT_H

#include "base/base.h"

#define FONT_ATLAS_W 256
#define FONT_ATLAS_H 256
#define FONT_CELLS   256
#define FONT_COLS    16
#define FONT_CELL_SIZE 16
#define FONT_LINE_H   18

/* Cyrillic block U+0400..U+04FF lives in a second 256x256 atlas. */
#define FONT_CYR_FIRST 0x0400
#define FONT_CYR_LAST  0x04FF
#define FONT_CYR_CELLS (FONT_CYR_LAST - FONT_CYR_FIRST + 1)

typedef struct FontGlyph {
    uint8_t advance;
    uint8_t width;
    uint8_t height;
    uint8_t reserved;
} FontGlyph;

typedef struct FontExtra {
    uint16_t codepoint;
    uint8_t  cell;
} FontExtra;

extern const unsigned char font_atlas_pixels[FONT_ATLAS_W * FONT_ATLAS_H * 4]
    __attribute__((aligned(16)));
extern const FontGlyph font_glyphs[FONT_CELLS];
extern const unsigned char font_cyr_atlas_pixels[FONT_ATLAS_W * FONT_ATLAS_H * 4]
    __attribute__((aligned(16)));
extern const FontGlyph font_cyr_glyphs[FONT_CYR_CELLS];
extern const FontExtra font_extra_glyphs[];
extern const int font_extra_count;

void font_init(void);
int  font_cell(uint32_t codepoint);
int  font_advance(uint32_t codepoint);

#endif
