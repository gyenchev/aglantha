/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "vpn/wg_crypto.h"
#include "vpn/blake2s.h"
#include "port/port.h"
#include "third_party/monocypher/monocypher.h"

#include <limits.h>
#include <string.h>

void wg_hash(uint8_t out[32], const void *data, size_t len)
{
    wg_blake2s(out, 32, data, len);
}

void wg_hash2(uint8_t out[32], const void *a, size_t alen,
              const void *b, size_t blen)
{
    WgBlake2s ctx;
    wg_blake2s_init(&ctx, 32, NULL, 0);
    wg_blake2s_update(&ctx, a, alen);
    wg_blake2s_update(&ctx, b, blen);
    wg_blake2s_final(&ctx, out);
}

void wg_mac(uint8_t out[16], const uint8_t *key, size_t keylen,
            const void *data, size_t len)
{
    wg_blake2s_keyed(out, 16, key, keylen, data, len);
}

void wg_hmac(uint8_t out[32], const void *data, size_t len,
             const uint8_t key[32], size_t keylen)
{
    uint8_t block[64];
    uint8_t inner[32];
    uint8_t pad[64];
    WgBlake2s ctx;
    size_t i;

    memset(block, 0, sizeof(block));
    if (keylen > sizeof(block)) {
        wg_blake2s(block, 32, key, keylen);
    } else {
        memcpy(block, key, keylen);
    }
    for (i = 0; i < sizeof(pad); i++) pad[i] = (uint8_t)(block[i] ^ 0x36);
    wg_blake2s_init(&ctx, 32, NULL, 0);
    wg_blake2s_update(&ctx, pad, sizeof(pad));
    wg_blake2s_update(&ctx, data, len);
    wg_blake2s_final(&ctx, inner);
    for (i = 0; i < sizeof(pad); i++) pad[i] = (uint8_t)(block[i] ^ 0x5c);
    wg_blake2s_init(&ctx, 32, NULL, 0);
    wg_blake2s_update(&ctx, pad, sizeof(pad));
    wg_blake2s_update(&ctx, inner, sizeof(inner));
    wg_blake2s_final(&ctx, out);
}

/* HKDF with HMAC-BLAKE2s, matching WireGuard's KDF. */
static void kdf(uint8_t *out, size_t outlen, const uint8_t key[32],
                const void *input, size_t len, uint8_t counter)
{
    uint8_t secret[32];
    uint8_t t[32];
    uint8_t buf[33];
    uint8_t one = 1;
    wg_hmac(secret, input, len, key, 32);
    wg_hmac(t, &one, 1, secret, 32);
    if (counter >= 2) {
        memcpy(buf, t, 32);
        buf[32] = 2;
        wg_hmac(t, buf, 33, secret, 32);
    }
    if (counter >= 3) {
        memcpy(buf, t, 32);
        buf[32] = 3;
        wg_hmac(t, buf, 33, secret, 32);
    }
    memcpy(out, t, outlen > 32 ? 32 : outlen);
}

void wg_kdf1(uint8_t out1[32], const uint8_t key[32], const void *input, size_t len)
{
    kdf(out1, 32, key, input, len, 1);
}

void wg_kdf2(uint8_t out1[32], uint8_t out2[32], const uint8_t key[32],
             const void *input, size_t len)
{
    kdf(out1, 32, key, input, len, 1);
    kdf(out2, 32, key, input, len, 2);
}

void wg_kdf3(uint8_t out1[32], uint8_t out2[32], uint8_t out3[32],
             const uint8_t key[32], const void *input, size_t len)
{
    kdf(out1, 32, key, input, len, 1);
    kdf(out2, 32, key, input, len, 2);
    kdf(out3, 32, key, input, len, 3);
}

int wg_is_zero(const uint8_t *buf, size_t len)
{
    uint8_t v = 0;
    size_t i;
    for (i = 0; i < len; i++) v |= buf[i];
    return v == 0;
}

int wg_x25519(uint8_t shared[32], const uint8_t secret[32],
              const uint8_t public_key[32])
{
    crypto_x25519(shared, secret, public_key);
    return wg_is_zero(shared, 32) ? 0 : 1;
}

void wg_x25519_public(uint8_t public_key[32], const uint8_t secret[32])
{
    crypto_x25519_public_key(public_key, secret);
}

static void make_nonce(uint8_t nonce[12], uint64_t counter)
{
    int i;
    memset(nonce, 0, 12);
    for (i = 0; i < 8; i++) nonce[4 + i] = (uint8_t)(counter >> (i * 8));
}

void wg_aead_encrypt(uint8_t *cipher, uint8_t tag[16], const uint8_t key[32],
                     uint64_t counter, const void *ad, size_t adlen,
                     const void *plain, size_t len)
{
    crypto_aead_ctx ctx;
    uint8_t nonce[12];
    make_nonce(nonce, counter);
    crypto_aead_init_ietf(&ctx, key, nonce);
    crypto_aead_write(&ctx, cipher, tag, (const uint8_t *)ad, adlen,
                      (const uint8_t *)plain, len);
}

int wg_aead_decrypt(uint8_t *plain, const uint8_t tag[16],
                    const uint8_t key[32], uint64_t counter,
                    const void *ad, size_t adlen,
                    const void *cipher, size_t len)
{
    crypto_aead_ctx ctx;
    uint8_t nonce[12];
    make_nonce(nonce, counter);
    crypto_aead_init_ietf(&ctx, key, nonce);
    return crypto_aead_read(&ctx, plain, tag, (const uint8_t *)ad, adlen,
                            (const uint8_t *)cipher, len) == 0 ? 1 : 0;
}

void wg_xaead_encrypt(uint8_t *cipher, uint8_t tag[16], const uint8_t key[32],
                      const uint8_t nonce[24], const void *ad, size_t adlen,
                      const void *plain, size_t len)
{
    crypto_aead_ctx ctx;
    crypto_aead_init_x(&ctx, key, nonce);
    crypto_aead_write(&ctx, cipher, tag, (const uint8_t *)ad, adlen,
                      (const uint8_t *)plain, len);
}

int wg_xaead_decrypt(uint8_t *plain, const uint8_t tag[16],
                     const uint8_t key[32], const uint8_t nonce[24],
                     const void *ad, size_t adlen,
                     const void *cipher, size_t len)
{
    crypto_aead_ctx ctx;
    crypto_aead_init_x(&ctx, key, nonce);
    return crypto_aead_read(&ctx, plain, tag, (const uint8_t *)ad, adlen,
                            (const uint8_t *)cipher, len) == 0 ? 1 : 0;
}

int wg_verify16(const uint8_t a[16], const uint8_t b[16])
{
    return crypto_verify16(a, b) == 0;
}

void wg_wipe(void *p, size_t len)
{
    if (p && len) crypto_wipe(p, len);
}

static int b64val(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

int wg_base64_encode(const uint8_t *in, size_t len, char *out, size_t cap)
{
    static const char tbl[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i, o = 0;
    if (!in || !out) return PF_E_ARG;
    for (i = 0; i < len; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        size_t rem = len - i;
        if (rem > 1) v |= (uint32_t)in[i + 1] << 8;
        if (rem > 2) v |= (uint32_t)in[i + 2];
        if (o + 4 >= cap) return PF_E_MEM;
        out[o++] = tbl[(v >> 18) & 63];
        out[o++] = tbl[(v >> 12) & 63];
        out[o++] = rem > 1 ? tbl[(v >> 6) & 63] : '=';
        out[o++] = rem > 2 ? tbl[v & 63] : '=';
    }
    out[o] = 0;
    return (int)o;
}

int wg_base64_decode(const char *text, uint8_t *out, size_t out_cap)
{
    size_t len = 0;
    uint32_t acc = 0;
    int bits = 0;
    if (!text || !out) return PF_E_ARG;
    /* The result is returned as int, so more than INT_MAX bytes could not be
     * reported anyway; clamping also keeps len from overflowing any math. */
    if (out_cap > (size_t)INT_MAX) out_cap = (size_t)INT_MAX;
    for (; *text && *text != '='; text++) {
        int v;
        char c = *text;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        v = b64val(c);
        if (v < 0) return PF_E_PARSE;
        acc = (acc << 6) | (uint32_t)v;   /* unsigned: no signed-shift UB */
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (len >= out_cap) return PF_E_MEM;
            out[len++] = (uint8_t)((acc >> bits) & 0xFFu);
            acc &= (1u << bits) - 1u;     /* keep only the unemitted bits */
        }
    }
    return (int)len;
}

void wg_random_bytes(void *buf, size_t len)
{
    static uint8_t seed[32];
    static uint64_t counter;
    static int ready;
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0;

    if (!ready) {
        uint8_t raw[64];
        uint8_t mix[96];
        uint8_t hw[32];
        int hwlen;
        port_random_bytes(raw, sizeof(raw));
        hwlen = port_hw_id(hw, sizeof(hw));
        if (hwlen < 0) hwlen = 0;
        memcpy(mix, raw, 64);
        if (hwlen > 32) hwlen = 32;
        if (hwlen) memcpy(mix + 64, hw, (size_t)hwlen);
        memset(mix + 64 + hwlen, 0, sizeof(mix) - 64 - (size_t)hwlen);
        wg_hash(seed, mix, sizeof(mix));
        wg_hash2(seed, seed, 32, &counter, sizeof(counter));
        counter = 0;
        ready = 1;
        wg_wipe(raw, sizeof(raw));
        wg_wipe(mix, sizeof(mix));
        wg_wipe(hw, sizeof(hw));
    }
    while (done < len) {
        uint8_t block[64];
        uint8_t stir[96];
        uint8_t nonce[8];
        size_t take = len - done < sizeof(block) ? len - done : sizeof(block);
        int i;
        for (i = 0; i < 8; i++) nonce[i] = (uint8_t)(counter >> (i * 8));
        crypto_chacha20_djb(block, NULL, sizeof(block), seed, nonce, 0);
        counter++;
        memcpy(p + done, block, take);
        done += take;
        memcpy(stir, seed, 32);
        memcpy(stir + 32, block, 64);
        wg_hash2(seed, stir, 96, &counter, sizeof(counter));
        wg_wipe(block, sizeof(block));
        wg_wipe(stir, sizeof(stir));
    }
    /* Stir in fresh platform timing so a stalled PRNG state is not permanent. */
    {
        uint8_t timing[16];
        uint32_t us = port_now_us();
        uint32_t ms = port_now_ms();
        memcpy(timing, &us, 4);
        memcpy(timing + 4, &ms, 4);
        memcpy(timing + 8, &counter, 8);
        wg_hash2(seed, seed, 32, timing, sizeof(timing));
        wg_wipe(timing, sizeof(timing));
    }
}
