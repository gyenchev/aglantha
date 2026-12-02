/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Byte-order readers/writers, hex helpers and CRC-32.
 *
 * Convention: every reader/writer takes a pointer to a buffer that the caller
 * guarantees is readable (respectively writable) for the width used here.
 * The pointers are never NULL-checked; callers that cannot prove the size must
 * check first.  This keeps the packers branch-free on the hot paths. */
#ifndef PF_BYTES_H
#define PF_BYTES_H

#include <stddef.h>
#include <stdint.h>

/* Big-endian readers. */
uint16_t pf_rd_be16(const uint8_t *p);
uint32_t pf_rd_be32(const uint8_t *p);
uint64_t pf_rd_be64(const uint8_t *p);

/* Little-endian readers. */
uint16_t pf_rd_le16(const uint8_t *p);
uint32_t pf_rd_le32(const uint8_t *p);
uint64_t pf_rd_le64(const uint8_t *p);

/* Big-endian writers. */
void pf_wr_be16(uint8_t *p, uint16_t v);
void pf_wr_be24(uint8_t *p, uint32_t v);
void pf_wr_be32(uint8_t *p, uint32_t v);
void pf_wr_be48(uint8_t *p, uint64_t v);
void pf_wr_be64(uint8_t *p, uint64_t v);

/* Little-endian writers. */
void pf_wr_le16(uint8_t *p, uint16_t v);
void pf_wr_le24(uint8_t *p, uint32_t v);
void pf_wr_le32(uint8_t *p, uint32_t v);
void pf_wr_le64(uint8_t *p, uint64_t v);

/* Names kept from the original base.h: the poster pack file uses them. */
uint16_t pf_get_le16(const uint8_t *p);
uint32_t pf_get_le32(const uint8_t *p);
void     pf_put_le16(uint8_t *p, uint16_t v);
void     pf_put_le32(uint8_t *p, uint32_t v);

/* Returns 0..15 for a hex digit, -1 otherwise. */
int pf_hex_nibble(int c);

/* Parses up to n hex digits, with an optional 0x/0X prefix.  Stops at the
 * first non-hex character and returns the value accumulated so far (0 when
 * there are no digits). */
uint32_t pf_hex_u32(const char *s, size_t n);

/* Byte equality.  pf_buf_eq_ct is constant time for equal lengths and is the
 * one to use for secrets/MAC comparisons. */
int pf_buf_eq(const void *a, const void *b, size_t n);
int pf_buf_eq_ct(const void *a, const void *b, size_t n);

/* CRC-32 (reflected polynomial 0xEDB88320), ~seed in, ~crc out. */
uint32_t pf_crc32(uint32_t seed, const void *data, size_t len);

#endif
