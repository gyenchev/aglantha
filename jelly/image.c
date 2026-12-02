/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "jelly/image.h"
#include "port/port.h"

static uint16_t rgba565(const uint8_t *p)
{
    return port_image_rgb565(p[0], p[1], p[2]);
}

/* Widest destination the UI ever scales to is the 512px backdrop texture.
 * Larger requests fall back to the per-pixel division. */
#define PF_IMAGE_SX_MAP_MAX 512

/* Scales the rectangle (rx, ry, rw, rh) of a larger RGBA image into the whole
 * destination.  crop keeps the aspect ratio by centre-cropping; otherwise the
 * source is fitted with letterboxing. */
static void scale_rect_565(const uint8_t *rgba, int sw, int sh,
                           int rx, int ry, int rw, int rh,
                           uint16_t *dst, int dw, int dh, int crop,
                           uint16_t background)
{
    int x, y;
    int64_t sx_num, sy_num;      /* source pixels per dest pixel, 16.16 */
    int64_t ox = 0, oy = 0;      /* source origin in 16.16 */
    const uint8_t *src;
    if (!rgba || !dst || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
    if (rw <= 0 || rh <= 0 || rx < 0 || ry < 0 ||
        rx + rw > sw || ry + rh > sh)
        return;
    src = rgba + ((size_t)ry * (size_t)sw + (size_t)rx) * 4;

    if (crop) {
        /* Scale = max(dw/rw, dh/rh), then centre-crop. */
        if ((int64_t)dw * rh >= (int64_t)dh * rw) {
            sx_num = ((int64_t)rw << 16) / dw;
            sy_num = sx_num;
            oy = (((int64_t)rh << 16) - (int64_t)dh * sy_num) / 2;
        } else {
            sy_num = ((int64_t)rh << 16) / dh;
            sx_num = sy_num;
            ox = (((int64_t)rw << 16) - (int64_t)dw * sx_num) / 2;
        }
    } else {
        int64_t scale_w = ((int64_t)dw << 16) / rw;
        int64_t scale_h = ((int64_t)dh << 16) / rh;
        int64_t scale = PF_MINV(scale_w, scale_h);
        int64_t out_w = (int64_t)rw * scale >> 16;
        int64_t out_h = (int64_t)rh * scale >> 16;
        sx_num = ((int64_t)rw << 16) / PF_MAXV(1, (int)out_w);
        sy_num = ((int64_t)rh << 16) / PF_MAXV(1, (int)out_h);
        ox = 0;
        oy = 0;
        /* Fill background then draw only the fitted rectangle. */
        for (y = 0; y < dh; y++)
            for (x = 0; x < dw; x++) dst[y * dw + x] = background;
        {
            int dx0 = (int)((dw - out_w) / 2);
            int dy0 = (int)((dh - out_h) / 2);
            if (out_w <= PF_IMAGE_SX_MAP_MAX) {
                int sx_map[PF_IMAGE_SX_MAP_MAX];
                /* Division is soft-float on the PSP: build the column map once
                 * and reuse it for every row (posters/backdrops). */
                for (x = 0; x < (int)out_w; x++) {
                    int sx = (int)(((int64_t)x * rw) / out_w);
                    if (sx < 0) sx = 0;
                    if (sx >= rw) sx = rw - 1;
                    sx_map[x] = sx;
                }
                for (y = 0; y < (int)out_h; y++) {
                    int sy = (int)(((int64_t)y * rh) / out_h);
                    if (sy < 0) sy = 0;
                    if (sy >= rh) sy = rh - 1;
                    for (x = 0; x < (int)out_w; x++) {
                        dst[(y + dy0) * dw + (x + dx0)] =
                            rgba565(src + ((size_t)sy * (size_t)sw +
                                           (size_t)sx_map[x]) * 4);
                    }
                }
            } else {
                for (y = 0; y < (int)out_h; y++) {
                    int sy = (int)(((int64_t)y * rh) / out_h);
                    if (sy < 0) sy = 0;
                    if (sy >= rh) sy = rh - 1;
                    for (x = 0; x < (int)out_w; x++) {
                        int sx = (int)(((int64_t)x * rw) / out_w);
                        if (sx < 0) sx = 0;
                        if (sx >= rw) sx = rw - 1;
                        dst[(y + dy0) * dw + (x + dx0)] =
                            rgba565(src + ((size_t)sy * (size_t)sw +
                                           (size_t)sx) * 4);
                    }
                }
            }
        }
        return;
    }

    for (y = 0; y < dh; y++) {
        int sy = (int)((oy + (int64_t)y * sy_num) >> 16);
        if (sy < 0) sy = 0;
        if (sy >= rh) sy = rh - 1;
        for (x = 0; x < dw; x++) {
            int sx = (int)((ox + (int64_t)x * sx_num) >> 16);
            if (sx < 0) sx = 0;
            if (sx >= rw) sx = rw - 1;
            dst[y * dw + x] = rgba565(src + ((size_t)sy * (size_t)sw +
                                             (size_t)sx) * 4);
        }
    }
}

void pf_image_scale_565(const uint8_t *rgba, int sw, int sh,
                        uint16_t *dst, int dw, int dh, int crop,
                        uint16_t background)
{
    scale_rect_565(rgba, sw, sh, 0, 0, sw, sh, dst, dw, dh, crop, background);
}

void pf_image_scale_rect_565(const uint8_t *rgba, int sw, int sh,
                             int rx, int ry, int rw, int rh,
                             uint16_t *dst, int dw, int dh,
                             uint16_t background)
{
    scale_rect_565(rgba, sw, sh, rx, ry, rw, rh, dst, dw, dh, 0, background);
}
