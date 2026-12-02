/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "base/config.h"
#include "port/port.h"

#include <stdlib.h>

void pf_conn_defaults(PfConnConfig *c)
{
    memset(c, 0, sizeof(*c));
    c->port = 8096;
    pf_strlcpy(c->device_name, "PSP", sizeof(c->device_name));
}

int pf_conn_has_host(const PfConnConfig *c)
{
    return c && c->host[0];
}

static void set_base_path(PfConnConfig *c, const char *path)
{
    size_t n;
    pf_strlcpy(c->base_path, path ? path : "", sizeof(c->base_path));
    n = strlen(c->base_path);
    while (n > 0 && c->base_path[n - 1] == '/') c->base_path[--n] = 0;
}

PfResult pf_conn_set_url(PfConnConfig *c, const char *url)
{
    char tmp[6400];
    char *p, *slash, *colon;
    if (!c || !url) return PF_E_ARG;
    pf_strlcpy(tmp, url, sizeof(tmp));
    p = pf_trim(tmp);
    if (!*p) return PF_E_ARG;
    c->tls = 0;
    c->port = 8096;
    if (pf_has_prefix(p, "https://")) {
        c->tls = 1;
        c->port = 443;
        p += 8;
    } else if (pf_has_prefix(p, "http://")) {
        p += 7;
    }
    /* Split path first. */
    slash = strchr(p, '/');
    if (slash) {
        set_base_path(c, slash);
        *slash = 0;
    } else {
        c->base_path[0] = 0;
    }
    /* Split port, allowing IPv4 or a bracketed IPv6 literal. */
    if (p[0] == '[') {
        char *rb = strchr(p, ']');
        if (!rb) return PF_E_PARSE;
        *rb = 0;
        pf_strlcpy(c->host, p + 1, sizeof(c->host));
        colon = rb + 1;
        if (*colon == ':') c->port = pf_parse_int(colon + 1, 8096);
    } else {
        int colons = 0;
        const char *q;
        for (q = p; *q; q++) if (*q == ':') colons++;
        colon = strrchr(p, ':');
        /* Only treat as port if there is exactly one colon. */
        if (colon && colons == 1) {
            *colon = 0;
            c->port = pf_parse_int(colon + 1, 0);
            if (c->port <= 0 || c->port > 65535) return PF_E_PARSE;
        }
        pf_strlcpy(c->host, p, sizeof(c->host));
    }
    if (!c->host[0]) return PF_E_PARSE;
    if (c->port <= 0 || c->port > 65535) c->port = c->tls ? 443 : 8096;
    return PF_OK;
}

void pf_conn_base_url(const PfConnConfig *c, char *buf, size_t cap)
{
    PfStr s;
    int ipv6;
    if (!c) return;
    /* IPv6 literals are stored without brackets; a URL needs them back. */
    ipv6 = strchr(c->host, ':') != NULL;
    pf_str_init(&s, buf, cap);
    pf_str_printf(&s, "%s://%s%s%s:%d%s", c->tls ? "https" : "http",
                  ipv6 ? "[" : "", c->host, ipv6 ? "]" : "", c->port,
                  c->base_path);
}

void pf_conn_path(const PfConnConfig *c, const char *api_path, char *buf, size_t cap)
{
    if (!api_path) api_path = "/";
    if (api_path[0] != '/')
        snprintf(buf, cap, "%s/%s", c->base_path, api_path);
    else
        snprintf(buf, cap, "%s%s", c->base_path, api_path);
}

void pf_conn_to_prefs(const PfConnConfig *c, PfPrefs *p, int include_password)
{
    pf_prefs_set(p, "server_host", c->host);
    pf_prefs_set_int(p, "server_port", c->port);
    pf_prefs_set_int(p, "server_tls", c->tls);
    pf_prefs_set(p, "server_base", c->base_path);
    pf_prefs_set(p, "server_name", c->server_name);
    pf_prefs_set(p, "user", c->user);
    pf_prefs_set(p, "password", include_password ? c->password : "");
    pf_prefs_set(p, "device_name", c->device_name);
}

void pf_conn_from_prefs(PfConnConfig *c, const PfPrefs *p)
{
    pf_conn_defaults(c);
    pf_strlcpy(c->host, pf_prefs_get(p, "server_host", ""), sizeof(c->host));
    c->port = pf_prefs_get_int(p, "server_port", 8096);
    c->tls = pf_prefs_get_int(p, "server_tls", c->port == 443 ? 1 : 0);
    set_base_path(c, pf_prefs_get(p, "server_base", ""));
    pf_strlcpy(c->user, pf_prefs_get(p, "user", ""), sizeof(c->user));
    pf_strlcpy(c->password, pf_prefs_get(p, "password", ""), sizeof(c->password));
    pf_strlcpy(c->server_name, pf_prefs_get(p, "server_name", ""), sizeof(c->server_name));
    pf_strlcpy(c->device_name, pf_prefs_get(p, "device_name", "PSP"), sizeof(c->device_name));
}

PfResult pf_conn_load_file(PfConnConfig *c, const char *path, int *found)
{
    PfPrefs p;
    const char *v;
    if (found) *found = 0;
    if (!c || !path) return PF_E_ARG;
    pf_conn_defaults(c);
    pf_prefs_clear(&p);
    if (pf_prefs_load(&p, path) != PF_OK) return PF_E_NOTFOUND;
    if (found) *found = 1;

    v = pf_prefs_get(&p, "host", NULL);
    if (!v) v = pf_prefs_get(&p, "url", NULL);
    if (!v) v = pf_prefs_get(&p, "server", NULL);
    if (v) {
        const char *port = pf_prefs_get(&p, "port", NULL);
        if (strchr(v, ':') || strchr(v, '/')) {
            pf_conn_set_url(c, v);
        } else {
            pf_strlcpy(c->host, v, sizeof(c->host));
        }
        if (port && (c->port == 8096 || c->port == 443)) {
            int pv = pf_parse_int(port, 0);
            if (pv > 0 && pv <= 65535) c->port = pv;
        }
    }
    pf_strlcpy(c->user, pf_prefs_get(&p, "user", pf_prefs_get(&p, "username", "")), sizeof(c->user));
    pf_strlcpy(c->password, pf_prefs_get(&p, "password", pf_prefs_get(&p, "pw", "")), sizeof(c->password));
    pf_strlcpy(c->server_name, pf_prefs_get(&p, "server_name", ""), sizeof(c->server_name));
    pf_strlcpy(c->device_name, pf_prefs_get(&p, "device_name", "PSP"), sizeof(c->device_name));
    if (!c->host[0]) return PF_E_PARSE;
    return PF_OK;
}

PfResult pf_conn_load_auto(PfConnConfig *c, const char *const *files, int nfiles,
                           const char **source_out)
{
    const char *env = getenv("JELLYFIN_HOST");
    if (source_out) *source_out = NULL;
    pf_conn_defaults(c);
    if (env && *env) {
        PfResult r = pf_conn_set_url(c, env);
        const char *port = getenv("JELLYFIN_PORT");
        if (port && *port) c->port = pf_parse_int(port, c->port);
        pf_strlcpy(c->user, getenv("JELLYFIN_USER") ? getenv("JELLYFIN_USER") : "", sizeof(c->user));
        pf_strlcpy(c->password, getenv("JELLYFIN_PASSWORD") ? getenv("JELLYFIN_PASSWORD") : "",
                   sizeof(c->password));
        if (getenv("JELLYFIN_DEVICE_NAME"))
            pf_strlcpy(c->device_name, getenv("JELLYFIN_DEVICE_NAME"), sizeof(c->device_name));
        if (source_out) *source_out = "environment";
        return r;
    }
    {
        int i;
        for (i = 0; i < nfiles; i++) {
            int found = 0;
            PfResult r;
            if (!files[i]) continue;
            r = pf_conn_load_file(c, files[i], &found);
            if (found && r == PF_OK) {
                if (source_out) *source_out = files[i];
                return PF_OK;
            }
        }
    }
    if (source_out) *source_out = NULL;
    return PF_E_NOTFOUND;
}
