/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Moved from the host and PSP port writers so the exact byte stream is
 * testable.  Only the pixel unpacking is shared; the ports still own their
 * native framebuffers. */
#include "base/ppm.h"
#include "base/base.h"
#include "port/port.h"

#define PPM_ROW_PIXELS 480

int pf_ppm_write(const uint8_t *fb, int stride, int w, int h, const char *path)
{
    char hdr[40];
    uint8_t row[PPM_ROW_PIXELS * 3];
    int fd, n, x, y;
    if (!fb || !path || w <= 0 || h <= 0 || stride < w) return PF_E_ARG;
    fd = port_fs_open(path, PORT_OPEN_WRITE | PORT_OPEN_CREATE | PORT_OPEN_TRUNC,
                      0644);
    if (fd < 0) return PF_E_IO;
    n = snprintf(hdr, sizeof(hdr), "P6\n%d %d\n255\n", w, h);
    if (port_fs_write(fd, hdr, n) != n) { port_fs_close(fd); return PF_E_IO; }
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; ) {
            int chunk = PF_MINV(w - x, PPM_ROW_PIXELS);
            int i;
            for (i = 0; i < chunk; i++) {
                const uint8_t *p = fb + ((size_t)y * (size_t)stride +
                                         (size_t)x + (size_t)i) * 2u;
                uint16_t v = (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
                uint16_t r = (v >> 11) & 31u;
                uint16_t g = (v >> 5) & 63u;
                uint16_t b = v & 31u;
                row[i * 3 + 0] = (uint8_t)((r << 3) | (r >> 2));
                row[i * 3 + 1] = (uint8_t)((g << 2) | (g >> 4));
                row[i * 3 + 2] = (uint8_t)((b << 3) | (b >> 2));
            }
            if (port_fs_write(fd, row, chunk * 3) != chunk * 3) {
                port_fs_close(fd);
                return PF_E_IO;
            }
            x += chunk;
        }
    }
    port_fs_close(fd);
    return PF_OK;
}
