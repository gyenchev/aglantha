/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Device-bound credential store.  Passwords and session tokens are sealed with
 * XChaCha20-Poly1305 under a key derived from the console's hardware identity,
 * so settings.txt never holds them in plain text. */
#ifndef PF_SECRET_H
#define PF_SECRET_H

#include "base/base.h"

#define PF_SECRET_PASSWORD_MAX 128
#define PF_SECRET_TOKEN_MAX    300

typedef struct PfSecrets {
    char password[PF_SECRET_PASSWORD_MAX];
    char token[PF_SECRET_TOKEN_MAX];
} PfSecrets;

/* Path of the sealed credential file that belongs to a settings file:
 * "<settings path>.secrets" next to it. */
void pf_secret_path(const char *settings_path, char *buf, size_t cap);

/* Saves or replaces the sealed file.  An empty password and token removes it.
 * Returns PF_E_UNSUPPORTED when the console exposes no hardware identity. */
PfResult pf_secret_save(const char *path, const PfSecrets *s);

/* PF_E_NOTFOUND when there is no file, PF_E_AUTH when the file was sealed on a
 * different console or has been tampered with, PF_E_PARSE when it is not one of
 * ours.  The output is cleared before anything else. */
PfResult pf_secret_load(const char *path, PfSecrets *s);

#endif
