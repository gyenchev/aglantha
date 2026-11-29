/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "vpn/blake2s.h"

#include <string.h>

static const uint32_t blake2s_iv[8] = {
    0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au,
    0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u
};

static const uint8_t blake2s_sigma[10][16] = {
    { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },
    { 14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3 },
    { 11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4 },
    { 7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8 },
    { 9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13 },
    { 2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9 },
    { 12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11 },
    { 13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10 },
    { 6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5 },
    { 10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0 }
};

static uint32_t rotr32(uint32_t v, int n)
{
    return (v >> n) | (v << (32 - n));
}

#define G(a, b, c, d, x, y)          \
    do {                             \
        a = a + b + x;               \
        d = rotr32(d ^ a, 16);       \
        c = c + d;                   \
        b = rotr32(b ^ c, 12);       \
        a = a + b + y;               \
        d = rotr32(d ^ a, 8);        \
        c = c + d;                   \
        b = rotr32(b ^ c, 7);        \
    } while (0)

static void compress(WgBlake2s *ctx, const uint8_t block[64], int last)
{
    uint32_t v[16];
    uint32_t m[16];
    int i;
    for (i = 0; i < 16; i++)
        m[i] = (uint32_t)block[i * 4] |
               ((uint32_t)block[i * 4 + 1] << 8) |
               ((uint32_t)block[i * 4 + 2] << 16) |
               ((uint32_t)block[i * 4 + 3] << 24);
    for (i = 0; i < 8; i++) { v[i] = ctx->h[i]; v[i + 8] = blake2s_iv[i]; }
    v[12] ^= ctx->t[0];
    v[13] ^= ctx->t[1];
    if (last) v[14] = ~v[14];
    for (i = 0; i < 10; i++) {
        const uint8_t *s = blake2s_sigma[i];
        G(v[0], v[4], v[8], v[12], m[s[0]], m[s[1]]);
        G(v[1], v[5], v[9], v[13], m[s[2]], m[s[3]]);
        G(v[2], v[6], v[10], v[14], m[s[4]], m[s[5]]);
        G(v[3], v[7], v[11], v[15], m[s[6]], m[s[7]]);
        G(v[0], v[5], v[10], v[15], m[s[8]], m[s[9]]);
        G(v[1], v[6], v[11], v[12], m[s[10]], m[s[11]]);
        G(v[2], v[7], v[8], v[13], m[s[12]], m[s[13]]);
        G(v[3], v[4], v[9], v[14], m[s[14]], m[s[15]]);
    }
    for (i = 0; i < 8; i++) ctx->h[i] ^= v[i] ^ v[i + 8];
}

static void add_counter(WgBlake2s *ctx, uint32_t inc)
{
    uint32_t old = ctx->t[0];
    ctx->t[0] += inc;
    if (ctx->t[0] < old) ctx->t[1]++;
}

void wg_blake2s_init(WgBlake2s *ctx, size_t outlen,
                     const uint8_t *key, size_t keylen)
{
    int i;
    memset(ctx, 0, sizeof(*ctx));
    for (i = 0; i < 8; i++) ctx->h[i] = blake2s_iv[i];
    ctx->outlen = outlen;
    ctx->h[0] ^= 0x01010000u ^ ((uint32_t)keylen << 8) ^ (uint32_t)outlen;
    if (key && keylen > 0) {
        uint8_t block[64];
        memset(block, 0, sizeof(block));
        memcpy(block, key, keylen > 32 ? 32 : keylen);
        memcpy(ctx->buf, block, 64);
        ctx->buflen = 64;
    }
}

void wg_blake2s_update(WgBlake2s *ctx, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    if (len == 0) return;
    if (ctx->buflen + len > 64) {
        size_t take = 64 - ctx->buflen;
        memcpy(ctx->buf + ctx->buflen, p, take);
        add_counter(ctx, 64);
        compress(ctx, ctx->buf, 0);
        ctx->buflen = 0;
        p += take;
        len -= take;
        while (len > 64) {
            add_counter(ctx, 64);
            compress(ctx, p, 0);
            p += 64;
            len -= 64;
        }
    }
    memcpy(ctx->buf + ctx->buflen, p, len);
    ctx->buflen += len;
}

void wg_blake2s_final(WgBlake2s *ctx, uint8_t *out)
{
    size_t i;
    uint8_t full[32];
    add_counter(ctx, (uint32_t)ctx->buflen);
    memset(ctx->buf + ctx->buflen, 0, 64 - ctx->buflen);
    compress(ctx, ctx->buf, 1);
    for (i = 0; i < 8; i++) {
        full[i * 4] = (uint8_t)(ctx->h[i]);
        full[i * 4 + 1] = (uint8_t)(ctx->h[i] >> 8);
        full[i * 4 + 2] = (uint8_t)(ctx->h[i] >> 16);
        full[i * 4 + 3] = (uint8_t)(ctx->h[i] >> 24);
    }
    memcpy(out, full, ctx->outlen > 32 ? 32 : ctx->outlen);
}

void wg_blake2s(uint8_t *out, size_t outlen, const void *data, size_t len)
{
    WgBlake2s ctx;
    wg_blake2s_init(&ctx, outlen, NULL, 0);
    wg_blake2s_update(&ctx, data, len);
    wg_blake2s_final(&ctx, out);
}

void wg_blake2s_keyed(uint8_t *out, size_t outlen,
                      const void *key, size_t keylen,
                      const void *data, size_t len)
{
    WgBlake2s ctx;
    wg_blake2s_init(&ctx, outlen, (const uint8_t *)key, keylen);
    wg_blake2s_update(&ctx, data, len);
    wg_blake2s_final(&ctx, out);
}
