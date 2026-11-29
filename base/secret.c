/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Credentials at rest: a small sealed container bound to the console.
 *
 * The key is BLAKE2b over the hardware identity the port exposes (the WLAN MAC
 * on a PSP).  The payload is XChaCha20-Poly1305 with a random 24-byte nonce and
 * the 8-byte container header as associated data, so a copy from another
 * console or an edited file fails to decrypt instead of yielding garbage. */
#include "base/secret.h"
#include "port/port.h"
#include "third_party/monocypher/monocypher.h"

#define SECRET_MAGIC   "PFSC"
#define SECRET_VERSION 1
#define SECRET_HEAD    8     /* magic, version, flags, reserved */
#define SECRET_NONCE   24
#define SECRET_MAC     16
#define SECRET_BODY    (SECRET_HEAD + SECRET_NONCE + SECRET_MAC)
#define SECRET_MAX     (SECRET_BODY + PF_SECRET_PASSWORD_MAX + PF_SECRET_TOKEN_MAX + 2)

static size_t bounded_len(const char *s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n]) n++;
    return n;
}

static int secret_key(uint8_t key[32])
{
    static const char label[] = "aglantha credential key v1";
    uint8_t hw[32];
    int n;
    memset(hw, 0, sizeof(hw));
    n = port_hw_id(hw, sizeof(hw));
    if (n <= 0) {
        crypto_wipe(hw, sizeof(hw));
        return 0;
    }
    crypto_blake2b_keyed(key, 32, hw, (size_t)n, (const uint8_t *)label,
                         sizeof(label) - 1);
    crypto_wipe(hw, sizeof(hw));
    return 1;
}

void pf_secret_path(const char *settings_path, char *buf, size_t cap)
{
    if (!buf || cap == 0) return;
    buf[0] = 0;
    if (!settings_path) return;
    snprintf(buf, cap, "%s.secrets", settings_path);
}

PfResult pf_secret_save(const char *path, const PfSecrets *s)
{
    uint8_t file[SECRET_MAX];
    uint8_t plain[PF_SECRET_PASSWORD_MAX + PF_SECRET_TOKEN_MAX + 2];
    uint8_t key[32];
    char pw[PF_SECRET_PASSWORD_MAX];
    char tk[PF_SECRET_TOKEN_MAX];
    size_t plen = 0, a, b;
    PfResult r;

    if (!path || !s) return PF_E_ARG;
    if (!s->password[0] && !s->token[0]) {
        port_fs_remove(path);
        return PF_OK;
    }
    if (!secret_key(key)) return PF_E_UNSUPPORTED;

    pf_strlcpy(pw, s->password, sizeof(pw));
    pf_strlcpy(tk, s->token, sizeof(tk));
    a = strlen(pw);
    b = strlen(tk);
    memcpy(plain, pw, a);
    plain[a++] = 0;
    memcpy(plain + a, tk, b);
    a += b;
    plain[a++] = 0;
    plen = a;

    memset(file, 0, SECRET_HEAD);
    memcpy(file, SECRET_MAGIC, 4);
    file[4] = SECRET_VERSION;
    port_random_bytes(file + SECRET_HEAD, SECRET_NONCE);
    crypto_aead_lock(file + SECRET_BODY, file + SECRET_HEAD + SECRET_NONCE, key,
                     file + SECRET_HEAD, file, SECRET_HEAD, plain, plen);

    r = port_fs_write_file_atomic(path, file, SECRET_BODY + plen) == 0
        ? PF_OK : PF_E_IO;
    crypto_wipe(key, sizeof(key));
    crypto_wipe(plain, sizeof(plain));
    crypto_wipe(pw, sizeof(pw));
    crypto_wipe(tk, sizeof(tk));
    crypto_wipe(file, sizeof(file));
    return r;
}

PfResult pf_secret_load(const char *path, PfSecrets *s)
{
    uint8_t file[SECRET_MAX];
    uint8_t plain[PF_SECRET_PASSWORD_MAX + PF_SECRET_TOKEN_MAX + 2];
    uint8_t key[32];
    size_t len = 0, body, n;
    const char *pw, *tk;
    PfResult r;

    if (!path || !s) return PF_E_ARG;
    memset(s, 0, sizeof(*s));
    if (!port_fs_exists(path)) return PF_E_NOTFOUND;
    r = port_fs_read_file(path, file, sizeof(file), &len);
    if (r != PF_OK) return r == PF_E_NOTFOUND ? PF_E_NOTFOUND : PF_E_IO;
    if (len < SECRET_BODY + 2 || memcmp(file, SECRET_MAGIC, 4) ||
        file[4] != SECRET_VERSION) {
        return PF_E_PARSE;
    }
    if (!secret_key(key)) return PF_E_UNSUPPORTED;
    body = len - SECRET_BODY;
    if (crypto_aead_unlock(plain, file + SECRET_HEAD + SECRET_NONCE, key,
                           file + SECRET_HEAD, file, SECRET_HEAD,
                           file + SECRET_BODY, body)) {
        crypto_wipe(key, sizeof(key));
        crypto_wipe(plain, sizeof(plain));
        return PF_E_AUTH;
    }
    crypto_wipe(key, sizeof(key));

    /* "password\0token\0"; both strings are NUL-terminated in the blob. */
    if (plain[body - 1] != 0) goto malformed;
    pw = (const char *)plain;
    n = bounded_len(pw, body);
    if (n + 1 >= body) goto malformed;
    tk = pw + n + 1;
    if (bounded_len(tk, body - n - 1) >= body - n - 1) goto malformed;
    pf_strlcpy(s->password, pw, sizeof(s->password));
    pf_strlcpy(s->token, tk, sizeof(s->token));
    crypto_wipe(plain, sizeof(plain));
    return PF_OK;

malformed:
    crypto_wipe(plain, sizeof(plain));
    memset(s, 0, sizeof(*s));
    return PF_E_PARSE;
}
