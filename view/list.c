/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "view/list.h"

static int clamp_scroll(UiList *l)
{
    int max = l->total - l->visible;
    int old = l->scroll;
    if (max < 0) max = 0;
    if (l->scroll < 0) l->scroll = 0;
    else if (l->scroll > max) l->scroll = max;
    return l->scroll != old;
}

int ui_list_clamp(UiList *l)
{
    int changed = 0;
    int old_focus, old_scroll;
    if (!l) return 0;
    old_focus = l->focus;
    old_scroll = l->scroll;
    if (l->total <= 0) {
        l->focus = 0;
        l->scroll = 0;
    } else {
        if (l->focus < 0) l->focus = 0;
        else if (l->focus >= l->total) l->focus = l->total - 1;
        clamp_scroll(l);
    }
    if (l->focus != old_focus || l->scroll != old_scroll) changed = 1;
    return changed;
}

int ui_list_ensure(UiList *l)
{
    int old, cols, visible;
    if (!l) return 0;
    old = l->scroll;
    if (l->total <= 0) {
        l->focus = 0;
        l->scroll = 0;
        return l->scroll != old;
    }
    if (l->focus < 0) l->focus = 0;
    else if (l->focus >= l->total) l->focus = l->total - 1;

    cols = l->cols > 0 ? l->cols : 1;
    visible = l->visible > 0 ? l->visible : 1;
    /* Align the viewport to a whole row: one row slides in, never a
     * partial row, so the grid does not shimmer while the focus moves. */
    if (l->focus < l->scroll) {
        l->scroll = l->focus - (l->focus % cols);
    } else if (l->focus >= l->scroll + visible) {
        int rows = visible / cols;
        if (rows < 1) rows = 1;
        l->scroll = l->focus - (l->focus % cols) - (rows - 1) * cols;
    }
    clamp_scroll(l);
    return l->scroll != old;
}

int ui_list_move(UiList *l, int rows)
{
    int old_focus, old_scroll;
    int cols;
    if (!l) return 0;
    old_focus = l->focus;
    old_scroll = l->scroll;
    cols = l->cols > 0 ? l->cols : 1;
    l->focus += rows * cols;
    ui_list_ensure(l);
    return l->focus != old_focus || l->scroll != old_scroll;
}

int ui_list_first(const UiList *l)
{
    if (!l) return 0;
    return l->scroll;
}
