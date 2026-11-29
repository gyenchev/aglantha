/* SPDX-License-Identifier: GPL-3.0-or-later */
/* WireGuard cryptographic primitives: BLAKE2s KDF/MAC, X25519, ChaCha20-Poly1305. */
#ifndef VPN_WG_CRYPTO_H
#define VPN_WG_CRYPTO_H

#include "base/base.h"

#define WG_KEY_LEN 32
#define WG_TAG_LEN 16

void   wg_hash(uint8_t out[32], const void *data, size_t len);
void   wg_hash2(uint8_t out[32], const void *a, size_t alen,
                const void *b, size_t blen);
void   wg_mac(uint8_t out[16], const uint8_t *key, size_t keylen,
              const void *data, size_t len);
void   wg_hmac(uint8_t out[32], const void *data, size_t len,
               const uint8_t key[32], size_t keylen);
void   wg_kdf1(uint8_t out1[32], const uint8_t key[32],
               const void *input, size_t len);
void   wg_kdf2(uint8_t out1[32], uint8_t out2[32], const uint8_t key[32],
               const void *input, size_t len);
void   wg_kdf3(uint8_t out1[32], uint8_t out2[32], uint8_t out3[32],
               const uint8_t key[32], const void *input, size_t len);

int    wg_x25519(uint8_t shared[32], const uint8_t secret[32],
                 const uint8_t public_key[32]);
void   wg_x25519_public(uint8_t public_key[32], const uint8_t secret[32]);

void   wg_aead_encrypt(uint8_t *cipher, uint8_t tag[16], const uint8_t key[32],
                       uint64_t counter, const void *ad, size_t adlen,
                       const void *plain, size_t len);
int    wg_aead_decrypt(uint8_t *plain, const uint8_t tag[16],
                       const uint8_t key[32], uint64_t counter,
                       const void *ad, size_t adlen,
                       const void *cipher, size_t len);

/* XChaCha20-Poly1305, used by WireGuard cookie replies. */
void   wg_xaead_encrypt(uint8_t *cipher, uint8_t tag[16], const uint8_t key[32],
                        const uint8_t nonce[24], const void *ad, size_t adlen,
                        const void *plain, size_t len);
int    wg_xaead_decrypt(uint8_t *plain, const uint8_t tag[16],
                        const uint8_t key[32], const uint8_t nonce[24],
                        const void *ad, size_t adlen,
                        const void *cipher, size_t len);

int    wg_verify16(const uint8_t a[16], const uint8_t b[16]);
void   wg_wipe(void *p, size_t len);

int    wg_base64_encode(const uint8_t *in, size_t len, char *out, size_t cap);
int    wg_base64_decode(const char *text, uint8_t *out, size_t out_cap);
void   wg_random_bytes(void *buf, size_t len);
int    wg_is_zero(const uint8_t *buf, size_t len);

#endif
