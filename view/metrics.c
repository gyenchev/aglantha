/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "view/metrics.h"
#include "view/text.h"
#include "view/theme.h"

/* The values below are the ones the pages use today, copied from the helper
 * that owns each number so a later page migration stays pixel-neutral:
 *
 *   header_h/footer_h/margin/body_y/body_h  theme.h / UI_BODY_*
 *   row_h        settings_row_h()
 *   tab_h        settings_tab_h() and vpn_tab_h() (they agree); kept at
 *                text_line_height(1) + 6 so a tab pill fits its label at
 *                every UI scale
 *   toggle_h     settings.c TOGGLE_H
 *   list_row_h   lib_row_h()
 *   card_*       home_card_w()/home_card_h(); card_gap_x is the 8 px
 *                home_card_stride() - home_card_w() spacing, and
 *                card_gap_y keeps the same 8 px (the rail has no separate
 *                vertical card gap today)
 *   poster_*     lib_card_w()/lib_card_h() in poster-only mode
 *   title_h      text_line_height(1)
 *
 * Default, Small and Extra small map to cfg.ui_size 0, 1 and 2. */
static const UiMetrics g_metrics[3] = {
    {
        UI_HEADER_H, UI_FOOTER_H, UI_MARGIN, UI_BODY_Y, UI_BODY_H,
        24, 24, 16, 24,
        76, 104, 8, 8,
        68, 102, 18
    },
    {
        UI_HEADER_H, UI_FOOTER_H, UI_MARGIN, UI_BODY_Y, UI_BODY_H,
        19, 20, 16, 20,
        64, 96, 8, 8,
        52, 78, 14
    },
    {
        UI_HEADER_H, UI_FOOTER_H, UI_MARGIN, UI_BODY_Y, UI_BODY_H,
        17, 18, 16, 18,
        52, 78, 8, 8,
        46, 68, 12
    }
};

int ui_metrics_index(void)
{
    int num = 1, den = 1;
    text_get_scale(&num, &den);
    if (num <= 0 || den <= 0 || num == den) return 0;
    if (num * 3 == den * 2) return 2;
    if (num * 5 == den * 4) return 1;
    return 0;
}

const UiMetrics *ui_metrics(void)
{
    return &g_metrics[ui_metrics_index()];
}
