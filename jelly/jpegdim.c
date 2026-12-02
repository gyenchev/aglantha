/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Moved verbatim from port/psp_port.c's jpeg_dimensions(). */
#include "jelly/jpegdim.h"

static int jpeg_parse(const uint8_t *d, size_t n, int *w, int *h,
                      int *progressive)
{
    size_t i = 2;
    *w = *h = 0;
    *progressive = 0;
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return 0;
    while (i + 4 <= n) {
        uint8_t marker;
        int len;
        if (d[i] != 0xFF) { i++; continue; }
        marker = d[i + 1];
        i += 2;
        if (marker == 0xD8 || marker == 0xD9 ||
            (marker >= 0xD0 && marker <= 0xD7) || marker == 0x01)
            continue;
        if (i + 2 > n) return 0;
        len = (d[i] << 8) | d[i + 1];
        if (len < 2 || i + (size_t)len > n) return 0;
        if ((marker >= 0xC0 && marker <= 0xC3) ||
            (marker >= 0xC5 && marker <= 0xC7) ||
            (marker >= 0xC9 && marker <= 0xCB) ||
            (marker >= 0xCD && marker <= 0xCF)) {
            if (len < 7) return 0;
            *h = (d[i + 3] << 8) | d[i + 4];
            *w = (d[i + 5] << 8) | d[i + 6];
            *progressive = (marker == 0xC2 || marker == 0xC6 ||
                            marker == 0xCA || marker == 0xCE);
            return *w > 0 && *h > 0;
        }
        i += (size_t)len;
    }
    return 0;
}

int pf_jpeg_dimensions(const uint8_t *data, size_t len, int *w, int *h)
{
    int progressive;
    if (!data || !w || !h) return 0;
    return jpeg_parse(data, len, w, h, &progressive);
}

int pf_jpeg_progressive(const uint8_t *data, size_t len)
{
    int w, h, progressive;
    if (!data) return 0;
    return jpeg_parse(data, len, &w, &h, &progressive) ? progressive : 0;
}
