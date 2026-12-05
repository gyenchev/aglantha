/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Jellyfin connection description: host/port/base path + credentials.
 * Loaded from the environment (host tests) or a jellyfin.txt style file. */
#ifndef PF_CONFIG_H
#define PF_CONFIG_H

#include "base/prefs.h"

typedef struct PfConnConfig {
    char host[128];
    int  port;
    char base_path[6144];    /* "" or "/prefix"; also carries a one-shot URL path */
    int  tls;                /* https; verified with the bundled roots */
    char user[96];
    char password[160];
    char server_name[96];
    char device_name[64];
    int  no_vpn;             /* public internet host; never use the tunnel */
} PfConnConfig;

void     pf_conn_defaults(PfConnConfig *c);
int      pf_conn_has_host(const PfConnConfig *c);
/* Accepts "host", "host:port", "http://host:port/prefix". */
PfResult pf_conn_set_url(PfConnConfig *c, const char *url);
/* Builds scheme://host:port/base (no trailing slash). */
void     pf_conn_base_url(const PfConnConfig *c, char *buf, size_t cap);
/* Appends an API path (must start with '/') to the base path. */
void     pf_conn_path(const PfConnConfig *c, const char *api_path, char *buf, size_t cap);

void     pf_conn_to_prefs(const PfConnConfig *c, PfPrefs *p, int include_password);
void     pf_conn_from_prefs(PfConnConfig *c, const PfPrefs *p);

/* key=value file; returns PF_E_NOTFOUND if the file does not exist. */
PfResult pf_conn_load_file(PfConnConfig *c, const char *path, int *found);
/* Env first (JELLYFIN_HOST/PORT/USER/PASSWORD), then the listed files. */
PfResult pf_conn_load_auto(PfConnConfig *c, const char *const *files, int nfiles,
                           const char **source_out);

#endif
