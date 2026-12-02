/* SPDX-License-Identifier: GPL-3.0-or-later */
/* UTF-8 validation/decoding/encoding and CP1251 conversion. */
#ifndef PF_UTF8_H
#define PF_UTF8_H

#include <stddef.h>
#include <stdint.h>

/* Strict UTF-8 check: rejects overlong forms, surrogates and values above
 * U+10FFFF.  Embedded NUL bytes are valid code points here. */
int pf_utf8_valid(const char *s, size_t n);

/* Encodes one code point into out (caller guarantees room for 4 bytes).
 * Returns the number of bytes written (1..4); invalid code points are
 * encoded as U+FFFD. */
int pf_utf8_encode(char *out, uint32_t cp);

/* Decodes one code point from s[0..n).  Returns the number of bytes consumed
 * (1..4), or 0 when the sequence is truncated or invalid. */
int pf_utf8_next(const char *s, size_t n, uint32_t *cp);

/* Converts a NUL-terminated UTF-8 string to UTF-16, matching the PSP OSK's
 * original converter: only ASCII and 2-byte sequences are decoded; every byte
 * of a 3/4-byte sequence and every invalid byte becomes '?'.  out is always
 * NUL-terminated when cap > 0.  Returns the number of UTF-16 units written
 * (excluding the terminator). */
size_t pf_utf8_to_utf16(const char *src, uint16_t *out, size_t cap);

/* Converts up to n UTF-16 units (stopping early at a NUL unit) to UTF-8.
 * Surrogate code units are encoded as-is (3 bytes each), preserving the PSP
 * OSK's original behaviour.  out is NUL-terminated when cap > 0.  Returns the
 * number of bytes written (excluding the terminator). */
size_t pf_utf16_to_utf8(const uint16_t *src, size_t n, char *out, size_t cap);

/* Converts Windows-1251 bytes to UTF-8.  Returns PF_OK, or PF_E_MEM when the
 * output does not fit cap; dst is NUL-terminated whenever cap > 0.  out_len
 * (optional) receives the number of bytes written. */
int pf_cp1251_to_utf8(const uint8_t *src, size_t n, char *dst, size_t cap,
                      size_t *out_len);

#endif
