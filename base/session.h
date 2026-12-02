/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The signed-in Jellyfin session: access token, user id and server identity.
 * Saved settings, the API context and the worker's session event all carry the
 * same fields, so they share this layout and its buffer sizes. */
#ifndef PF_SESSION_H
#define PF_SESSION_H

/* Sizes match the stored settings so a copy never truncates. */
#define PF_SESSION_TOKEN_MAX          300
#define PF_SESSION_USER_ID_MAX         40
#define PF_SESSION_SERVER_NAME_MAX     96
#define PF_SESSION_SERVER_VERSION_MAX  32
#define PF_SESSION_DEVICE_ID_MAX       48

typedef struct PfSessionInfo {
    char token[PF_SESSION_TOKEN_MAX];
    char user_id[PF_SESSION_USER_ID_MAX];
    char server_name[PF_SESSION_SERVER_NAME_MAX];
    char server_version[PF_SESSION_SERVER_VERSION_MAX];
    char device_id[PF_SESSION_DEVICE_ID_MAX];
} PfSessionInfo;

#endif
