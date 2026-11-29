/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef VIEW_THEME_H
#define VIEW_THEME_H

#include "base/base.h"

typedef struct Theme {
    uint16_t bg;
    uint16_t bg_alt;
    uint16_t panel;
    uint16_t panel_hi;
    uint16_t text;
    uint16_t text_dim;
    uint16_t text_faint;
    uint16_t accent;
    uint16_t accent_dim;
    uint16_t on_accent;
    uint16_t good;
    uint16_t warn;
    uint16_t bad;
    uint16_t selection;
    uint16_t bar_bg;
    uint16_t bar_fg;
    uint16_t shadow;
} Theme;

const Theme *theme_get(int id);

#define UI_HEADER_H   24
#define UI_FOOTER_H   24
#define UI_BODY_Y     (UI_HEADER_H + 2)
#define UI_BODY_H     (272 - UI_HEADER_H - UI_FOOTER_H - 4)
#define UI_MARGIN     10
#define UI_LINE       18

#endif
