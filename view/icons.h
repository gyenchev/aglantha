/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef VIEW_ICONS_H
#define VIEW_ICONS_H

#include "base/base.h"

#define UI_ICON_ATLAS_W 128
#define UI_ICON_ATLAS_H 128
#define UI_ICON_CELL    32
#define UI_ICON_COLS    4
#define UI_ICON_SIZE    18
#define UI_ICON_ADVANCE 19
#define UI_ICON_COUNT   12

extern const unsigned char icon_atlas_pixels[UI_ICON_ATLAS_W * UI_ICON_ATLAS_H * 4];
extern const char *const ui_icon_names[UI_ICON_COUNT];

void ui_icons_init(void);
/* Returns 0..UI_ICON_COUNT-1 for U+E000..U+E00B, otherwise -1. */
int  ui_icon_index(uint32_t codepoint);

#endif
