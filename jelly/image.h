/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef JELLY_IMAGE_H
#define JELLY_IMAGE_H

#include "base/base.h"

/* Nearest-neighbour RGBA8888 -> RGB565 scaling.
 * crop=1 fills the destination and crops the source (backdrops);
 * crop=0 fits inside and letterboxes (posters). */
void pf_image_scale_565(const uint8_t *rgba, int sw, int sh,
                        uint16_t *dst, int dw, int dh, int crop,
                        uint16_t background);
/* Same, but taking a sub-rectangle of the source (trickplay tiles). */
void pf_image_scale_rect_565(const uint8_t *rgba, int sw, int sh,
                             int rx, int ry, int rw, int rh,
                             uint16_t *dst, int dw, int dh,
                             uint16_t background);

#endif
