/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Jellyfin trickplay thumbnails: one preview image per seek step.
 *
 * The server stores a tile grid of small JPEG stills; `Trickplay` in
 * PlaybackInfo describes the tile geometry, and
 * `/Videos/{item}/Trickplay/{width}/{index}.jpg` returns one tile.  This
 * header owns only the pure position -> thumbnail -> sprite maths. */
#ifndef JELLY_TRICKPLAY_H
#define JELLY_TRICKPLAY_H

#include "base/base.h"

#define PF_TRICK_PREVIEW_W 160
#define PF_TRICK_PREVIEW_H 90

/* Thumbnail index for a playback position, clamped to [0, thumb_count). */
int pf_trick_thumb_index(long long pos_ticks, int interval_ms, int thumb_count);
/* Locates a thumbnail inside its tile.  cols/rows are the tile grid
 * (TileWidth/TileHeight), thumb_w/h the size of one still.  Returns 1 and
 * fills the outputs, or 0 when the geometry is unusable. */
int pf_trick_locate(int thumb_index, int cols, int rows, int thumb_w,
                    int thumb_h, int *tile_index, int *sx, int *sy);

#endif
