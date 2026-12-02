/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Runtime TrueType font: 16x16 glyph cells in a 512x512 A8 atlas.
 * 512x512 is the GE's maximum texture size. */
#ifndef VIEW_FONT_H
#define VIEW_FONT_H

#include "base/base.h"

#define FONT_ATLAS_W   512
#define FONT_ATLAS_H   512
#define FONT_CELL_SMALL 16
#define FONT_CELL_LARGE 32
#define FONT_COLS_SMALL (FONT_ATLAS_W / FONT_CELL_SMALL)
#define FONT_COLS_LARGE (FONT_ATLAS_W / FONT_CELL_LARGE)
#define FONT_CELLS_SMALL \
    ((FONT_ATLAS_W / FONT_CELL_SMALL) * (FONT_ATLAS_H / FONT_CELL_SMALL))
#define FONT_CELLS_LARGE \
    ((FONT_ATLAS_W / FONT_CELL_LARGE) * (FONT_ATLAS_H / FONT_CELL_LARGE))
#define FONT_CELLS      (FONT_CELLS_SMALL + FONT_CELLS_LARGE)
#define FONT_LINE_H    18
#define FONT_PIXEL_H   14

typedef struct FontGlyph {
    uint16_t u, v;      /* atlas pixel position of the bitmap */
    int16_t  x0, y0;    /* bitmap offset from pen/baseline, raster pixels */
    uint8_t  w, h;
    uint8_t  large;     /* 1 = 32px cell atlas, 0 = 16px cell atlas */
    int16_t  adv_q8;    /* advance in 8.8 fixed-point pixels */
} FontGlyph;

/* Loads the default font (DejaVu Sans) from <data>/fonts.  Returns 0 on
 * success; text drawing stays blank when no font is available.  Calling it
 * again after a successful init is a no-op. */
int  font_init(void);
/* Releases FreeType, every loaded face and the font blobs.  Safe to call
 * more than once and after a failed font_init(). */
void font_shutdown(void);
/* Makes `file` (a name inside <data>/fonts, or empty for the default) the
 * primary face.  DejaVu Sans remains the fallback for missing glyphs. */
int  font_select(const char *file);
const char *font_selected(void);
const char *font_default_name(void);
void font_bind_texture(void);

int  font_has_glyph(uint32_t codepoint);
/* Rasterizes at `px` pixels high.  Fills `g` and returns 1, or returns 0
 * when no loaded font covers the codepoint. */
int  font_glyph(uint32_t codepoint, int px, FontGlyph *g);
int  font_advance(uint32_t codepoint, int px);      /* rounded pixels */
int  font_advance_q8(uint32_t codepoint, int px);   /* 8.8 fixed point */
int  font_ascent(int px);                           /* baseline from line top */
int  font_top_leading(int px);                      /* blank rows above ascenders */
int  font_cache_full(void);
/* Drops every cached glyph and the lookup hash; loaded faces stay. */
void font_cache_trim(void);

#endif
