/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Binary PPM (P6) framebuffer dump shared by the host and PSP ports. */
#ifndef PF_PPM_H
#define PF_PPM_H

#include <stdint.h>

/* Writes w*h pixels from an RGB565 framebuffer as a binary PPM.
 * stride is in pixels (usually the framebuffer width), fb points at 16-bit
 * little-endian words with red in bits 15..11.  Returns PF_OK, PF_E_ARG for
 * bad dimensions/stride, or PF_E_IO. */
int pf_ppm_write(const uint8_t *fb, int stride, int w, int h, const char *path);

#endif
