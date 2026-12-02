/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "jelly/trickplay.h"

int pf_trick_thumb_index(long long pos_ticks, int interval_ms, int thumb_count)
{
    long long index;
    if (interval_ms <= 0 || thumb_count <= 0) return 0;
    index = pos_ticks / 10000LL / interval_ms;
    if (index < 0) index = 0;
    if (index >= thumb_count) index = thumb_count - 1;
    return (int)index;
}

int pf_trick_locate(int thumb_index, int cols, int rows, int thumb_w,
                    int thumb_h, int *tile_index, int *sx, int *sy)
{
    int per_tile;
    if (cols <= 0 || rows <= 0 || thumb_w <= 0 || thumb_h <= 0) return 0;
    if (thumb_index < 0) thumb_index = 0;
    per_tile = cols * rows;
    if (per_tile <= 0) return 0;
    if (tile_index) *tile_index = thumb_index / per_tile;
    if (sx) *sx = (thumb_index % cols) * thumb_w;
    if (sy) *sy = ((thumb_index % per_tile) / cols) * thumb_h;
    return 1;
}
