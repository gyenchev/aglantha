/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Base64 (RFC 4648) encoding and decoding. */
#ifndef PF_B64_H
#define PF_B64_H

#include <stddef.h>
#include <stdint.h>

/* Encodes in into out.  cap must leave room for the NUL (like snprintf), so
 * 4*ceil(len/3)+1 bytes are needed.  Returns the encoded length, PF_E_ARG for
 * NULL pointers, or PF_E_MEM when it does not fit. */
int pf_b64_encode(const uint8_t *in, size_t len, char *out, size_t cap);

/* Decodes text into out.  '=' terminates the input, whitespace is skipped and
 * any other non-base64 character is PF_E_PARSE.  Returns the decoded length,
 * PF_E_ARG for NULL pointers, or PF_E_MEM when out_cap is too small. */
int pf_b64_decode(const char *text, uint8_t *out, size_t out_cap);

#endif
