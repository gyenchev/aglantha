/* SPDX-License-Identifier: GPL-3.0-or-later */
/* One table of layout sizes for the three UI scales. */
#ifndef VIEW_METRICS_H
#define VIEW_METRICS_H

typedef struct UiMetrics {
    int header_h, footer_h, margin, body_y, body_h;
    int row_h, tab_h, toggle_h, list_row_h;
    int card_w, card_h, card_gap_x, card_gap_y;
    int poster_w, poster_h, title_h;
} UiMetrics;

/* 0 = Default, 1 = Small, 2 = Extra small. */
const UiMetrics *ui_metrics(void);
/* Index derived from the active text scale, the same source the pages use. */
int ui_metrics_index(void);

#endif
