/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared focus/scroll model for grid and list pages. */
#ifndef VIEW_LIST_H
#define VIEW_LIST_H

typedef struct UiList {
    int focus;
    int scroll;
    int total;
    int visible;
    int cols;
} UiList;

/* Clamps focus to [0, total-1] and scroll to [0, total-visible].
 * Returns 1 when a field changed. */
int ui_list_clamp(UiList *l);
/* Keeps focus inside the viewport, moving scroll by whole rows (the same
 * rule page_library uses).  Returns 1 when scroll changed. */
int ui_list_ensure(UiList *l);
/* Moves focus by rows*cols and keeps it visible.
 * Returns 1 when focus or scroll changed. */
int ui_list_move(UiList *l, int rows);
/* First visible item. */
int ui_list_first(const UiList *l);

#endif
