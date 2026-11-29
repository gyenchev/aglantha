/* SPDX-License-Identifier: GPL-3.0-or-later */
/* BLAKE2s (RFC 7693), with the keyed variant used by WireGuard. */
#ifndef VPN_BLAKE2S_H
#define VPN_BLAKE2S_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t h[8];
    uint32_t t[2];
    uint8_t  buf[64];
    size_t   buflen;
    size_t   outlen;
} WgBlake2s;

void wg_blake2s_init(WgBlake2s *ctx, size_t outlen,
                     const uint8_t *key, size_t keylen);
void wg_blake2s_update(WgBlake2s *ctx, const void *data, size_t len);
void wg_blake2s_final(WgBlake2s *ctx, uint8_t *out);

/* One-shot helpers. */
void wg_blake2s(uint8_t *out, size_t outlen, const void *data, size_t len);
void wg_blake2s_keyed(uint8_t *out, size_t outlen,
                      const void *key, size_t keylen,
                      const void *data, size_t len);

#endif
