/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef VIEW_TEXT_H
#define VIEW_TEXT_H

#include "base/base.h"
#include "base/textstyle.h"
#include "view/theme.h"

void font_bind_texture(void);
/* UI text scale as a fraction (1/1, 3/4, 5/8). Applies to every draw. */
void text_set_scale(int num, int den);
void text_get_scale(int *num, int *den);

int  text_width(const char *s, int scale);
int  text_line_height(int scale);
int  text_wrap_line_height(int scale);
/* Blank rows above the tallest glyphs at this scale; subtract it from a y to
 * centre text inside a background box. */
int  text_top_leading(int scale);
int  text_width_n(const char *s, size_t n, int scale);
int  text_draw(int x, int y, const char *s, int scale, uint16_t color);
/* Draws inside max_w, adding an ellipsis when the text does not fit. */
int  text_draw_max(int x, int y, const char *s, int scale, uint16_t color, int max_w);
void text_draw_center(int x, int y, int w, const char *s, int scale, uint16_t color);
/* Returns the height used.  max_lines <= 0 means unlimited. */
int  text_draw_wrapped(int x, int y, int w, int scale, uint16_t color,
                       const char *s, int max_lines);
/* Same, but skips first_line wrapped lines (for scrolling a long text). */
int  text_draw_wrapped_from(int x, int y, int w, int scale, uint16_t color,
                            const char *s, int first_line, int max_lines);
/* Release notes keep explicit blank lines between paragraphs. */
int  text_draw_wrapped_notes_from(int x, int y, int w, int scale,
                                  uint16_t color, const char *s,
                                  int first_line, int max_lines);
/* Wrapped text with every line centred inside [x, x+w]. */
int  text_draw_wrapped_center(int x, int y, int w, int scale, uint16_t color,
                              const char *s, int max_lines);
/* Same, with one palette index per text byte (0 = the default color). */
int  text_draw_wrapped_center_styled(int x, int y, int w, int scale,
                                     uint16_t color, const char *s,
                                     const uint8_t *style,
                                     const uint16_t *palette, int max_lines);
/* Centred wrapped text with a black outline of outline_radius pixels around
 * every glyph (radius 0 draws the fill only).  Lays the lines out once. */
int  text_draw_wrapped_outline(int x, int y, int max_w, int scale,
                               const char *s, uint16_t color,
                               uint16_t outline_color, int outline_radius,
                               int max_lines);
/* Same, with one palette index per text byte (0 = the default color). */
int  text_draw_wrapped_outline_styled(int x, int y, int max_w, int scale,
                                      uint16_t color, const char *s,
                                      const uint8_t *style,
                                      const uint16_t *palette,
                                      uint16_t outline_color,
                                      int outline_radius, int max_lines);
/* Rasterizes every glyph in `s` now, so playback does not hitch later. */
void text_prewarm(const char *s);
/* Number of wrapped lines the text needs at that width. */
int  text_wrap_count(int w, int scale, const char *s);
int  text_wrap_count_notes(int w, int scale, const char *s);
void text_ellipsize(char *dst, size_t cap, const char *src, int max_w, int scale);
void text_draw_shadow(int x, int y, const char *s, int scale, uint16_t color,
                      uint16_t shadow);
/* Draws only the text glyphs, advancing over controller icons without painting
 * them.  Used for shadows of mixed icon/label hints. */
int  text_draw_no_icons(int x, int y, const char *s, int scale, uint16_t color);

#endif
