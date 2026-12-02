/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tiny JPEG header scanner shared by the ports.  It only reads the SOF marker:
 * no pixel data is decoded and no libjpeg/PSP headers are involved. */
#ifndef PF_JPEGDIM_H
#define PF_JPEGDIM_H

#include <stddef.h>
#include <stdint.h>

/* Reads the frame size from a JPEG byte stream.  Returns 1 and fills w/h on a
 * valid SOF marker (baseline, extended, progressive and the arithmetic-coded
 * variants), or 0 for a truncated/invalid stream or zero dimensions. */
int pf_jpeg_dimensions(const uint8_t *data, size_t len, int *w, int *h);

/* Returns 1 when the stream's SOF marker is progressive, 0 otherwise. */
int pf_jpeg_progressive(const uint8_t *data, size_t len);

#endif
