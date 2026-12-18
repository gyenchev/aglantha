/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef VIEW_WIDGET_H
#define VIEW_WIDGET_H

#include "view/theme.h"
#include "view/text.h"

void ui_fill(const Theme *t, int x, int y, int w, int h, uint16_t color);
uint16_t ui_mix(uint16_t a, uint16_t b, int n, int d);
void ui_round_rect(int x, int y, int w, int h, int r, uint16_t color);
/* Translucent rounded fills/rings and the player's glass chrome. */
void ui_round_alpha(int x, int y, int w, int h, int r, uint16_t color,
                    uint8_t alpha);
void ui_ring_alpha(int x, int y, int w, int h, int r, int thick,
                   uint16_t color, uint8_t alpha);
void ui_glass_panel(const Theme *t, int x, int y, int w, int h, int r);
void ui_glass_pill(const Theme *t, int x, int y, int w, int h);
void ui_focus_tile(const Theme *t, int x, int y, int w, int h, int r);
void ui_toggle(const Theme *t, int x, int y, int w, int h, int on, int focused);
void ui_slider(const Theme *t, int x, int y, int w, int steps, int index,
               int focused);
void ui_gradient_v(int x, int y, int w, int h, uint16_t top, uint16_t bottom);
void ui_gradient_round(int x, int y, int w, int h, int r, uint16_t top,
                       uint16_t bottom);
void ui_shadow(int x, int y, int w, int h);
int  ui_anim_pct(uint32_t start_ms, int duration_ms);
int  ui_ease(int pct);
/* Smooth focus glow level: base..base+span..base, no snap back to the start. */
int  ui_focus_pulse(int base, int span);
/* The selected-row gradient and accent bar shared by list pages. */
void ui_row_focus(const Theme *t, int x, int y, int w, int h, int focused);
/* The pulsing focus outline from ui_button: spread 2 is the 40/36 glow. */
void ui_focus_glow(const Theme *t, int x, int y, int w, int h, int spread);
void ui_page_enter(void);
/* Shared modal chrome: dim, panel and accent title. */
void ui_modal_frame(const Theme *t, int x, int y, int w, int h,
                    const char *title);
/* Nested clip rectangle; ui_page_enter empties the stack. */
void ui_clip_push(int x, int y, int w, int h);
void ui_clip_pop(void);
void ui_background(const Theme *t, int frame);
void ui_panel(const Theme *t, int x, int y, int w, int h, uint16_t fill,
              uint16_t border);
/* Header status chip: 0 hidden, 1 VPN enabled but not up, 2 VPN up. */
void ui_status_vpn(int state);
/* Header icon shown while Wi-Fi is disconnected. */
void ui_status_offline(int down);
void ui_header(const Theme *t, const char *title, const char *right);
void ui_footer(const Theme *t, const char *hints);
void ui_footer2(const Theme *t, const char *left, const char *right);
void ui_progress(const Theme *t, int x, int y, int w, int h, int pct);
void ui_spinner(const Theme *t, int cx, int cy, int frame);
void ui_button(const Theme *t, int x, int y, int w, int h, const char *label,
               int focused, int enabled);
/* page_detail's action tile: gradient, border, highlight, focus pulse and
 * an on/off state. */
void ui_action(const Theme *t, int x, int y, int w, int h, const char *label,
               int focused, int enabled, int on, uint16_t tone);
void ui_badge(const Theme *t, int x, int y, const char *text, uint16_t fill,
              uint16_t fg);
/* Small tab bar used by the VPN page. */
void ui_tabs(const Theme *t, int x, int y, int w, int h,
             const char *const *labels, int count, int active);
/* Tab bar with a distinct focus ring for arrow-key tab navigation. */
void ui_tabs_ex(const Theme *t, int x, int y, int w, int h,
                const char *const *labels, int count, int active, int focus);
/* Label, primary value and optional secondary value. */
void ui_stat_tile(const Theme *t, int x, int y, int w, int h,
                  const char *label, const char *value, const char *sub,
                  uint16_t value_color);
/* Bar sparkline over a circular sample buffer. */
void ui_sparkline(const Theme *t, int x, int y, int w, int h,
                  const uint32_t *values, int count, int head,
                  unsigned max_value, uint16_t color);
void ui_dim(const Theme *t);
void ui_poster(const Theme *t, int slot, int x, int y, int w, int h,
               const char *title, int focused, int played, int favorite,
               int progress);
void ui_check(const Theme *t, int x, int y, int on, const char *label,
              int focused);
void ui_empty(const Theme *t, int x, int y, int w, int h, const char *title,
              const char *sub);
void ui_loading(const Theme *t, int x, int y, int w, int h, const char *label,
                int frame);
void ui_error(const Theme *t, int x, int y, int w, int h, const char *title,
              const char *msg, const char *hint);
void ui_scrollbar(const Theme *t, int x, int y, int h, int offset, int total,
                  int visible);
void ui_toast(const Theme *t, const char *msg, int bad);
/* Corner glyph shown while the link is down during video playback. */
void ui_link_lost(const Theme *t);
void ui_key_hint(const Theme *t, int x, int y, const char *key, const char *label);

#endif
