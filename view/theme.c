/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "view/theme.h"
#include "model/settings.h"
#include "port/port.h"

#define RGB565(r, g, b) \
    ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))

static const Theme themes[PF_THEME_COUNT] = {
    /* Night: deep blue glass with a cool cyan highlight. */
    {
        .bg         = RGB565(7, 12, 22),
        .bg_alt     = RGB565(14, 23, 38),
        .panel      = RGB565(22, 34, 54),
        .panel_hi   = RGB565(36, 54, 82),
        .text       = RGB565(236, 244, 255),
        .text_dim   = RGB565(158, 178, 206),
        .text_faint = RGB565(94, 112, 140),
        .accent     = RGB565(82, 198, 255),
        .accent_dim = RGB565(38, 108, 166),
        .on_accent  = RGB565(6, 14, 24),
        .good       = RGB565(76, 220, 148),
        .warn       = RGB565(255, 190, 86),
        .bad        = RGB565(255, 106, 118),
        .selection  = RGB565(236, 244, 255),
        .bar_bg     = RGB565(36, 54, 82),
        .bar_fg     = RGB565(82, 198, 255),
        .shadow     = RGB565(3, 6, 12),
    },
    /* Midnight: near-black with a soft teal glow. */
    {
        .bg         = RGB565(4, 8, 12),
        .bg_alt     = RGB565(9, 18, 24),
        .panel      = RGB565(15, 28, 38),
        .panel_hi   = RGB565(28, 48, 62),
        .text       = RGB565(230, 246, 248),
        .text_dim   = RGB565(144, 172, 180),
        .text_faint = RGB565(84, 104, 114),
        .accent     = RGB565(92, 232, 212),
        .accent_dim = RGB565(32, 124, 116),
        .on_accent  = RGB565(2, 12, 12),
        .good       = RGB565(100, 226, 158),
        .warn       = RGB565(255, 200, 94),
        .bad        = RGB565(255, 110, 124),
        .selection  = RGB565(230, 246, 248),
        .bar_bg     = RGB565(28, 48, 62),
        .bar_fg     = RGB565(92, 232, 212),
        .shadow     = RGB565(0, 3, 5),
    },
    /* High contrast: black, white and yellow, still glassy. */
    {
        .bg         = 0x0000,
        .bg_alt     = RGB565(18, 18, 18),
        .panel      = RGB565(30, 30, 30),
        .panel_hi   = RGB565(58, 58, 58),
        .text       = 0xFFFF,
        .text_dim   = RGB565(200, 200, 200),
        .text_faint = RGB565(128, 128, 128),
        .accent     = RGB565(255, 224, 0),
        .accent_dim = RGB565(150, 130, 0),
        .on_accent  = 0x0000,
        .good       = RGB565(0, 230, 120),
        .warn       = RGB565(255, 224, 0),
        .bad        = RGB565(255, 60, 60),
        .selection  = 0xFFFF,
        .bar_bg     = RGB565(58, 58, 58),
        .bar_fg     = RGB565(255, 224, 0),
        .shadow     = 0x0000,
    },
};

const Theme *theme_get(int id)
{
    if (id < 0 || id >= PF_THEME_COUNT) id = 0;
    return &themes[id];
}
