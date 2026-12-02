/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Internal glue shared by psp_port.c and psp_media.c.  Not part of the seam. */
#ifndef PORT_PSP_INTERNAL_H
#define PORT_PSP_INTERNAL_H

#include <stdint.h>

#define PSP_FB_STRIDE 512
#define PSP_FB_HEIGHT 272
#define PSP_FB_SIZE   (PSP_FB_STRIDE * PSP_FB_HEIGHT * 2)

/* Offset of the draw buffer inside VRAM (the frame the UI is building). */
uint32_t psp_gfx_draw_offset(void);

#endif
