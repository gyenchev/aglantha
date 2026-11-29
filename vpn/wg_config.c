/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "vpn/wg_config.h"
#include "vpn/wg_crypto.h"
#include "port/port.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

/* ------------------------------------------------------------------ IP */
static int parse_ipv4(const char *s, WgIp *out)
{
    unsigned parts[4];
    int n = 0;
    const char *p = s;
    while (n < 4) {
        unsigned v = 0;
        int digits = 0;
        while (*p >= '0' && *p <= '9') {
            v = v * 10u + (unsigned)(*p - '0');
            if (v > 255u) return 0;
            p++;
            digits++;
        }
        if (!digits) return 0;
        parts[n++] = v;
        if (n == 4) break;
        if (*p != '.') return 0;
        p++;
    }
    if (*p) return 0;
    out->family = 4;
    out->addr[0] = (uint8_t)parts[0];
    out->addr[1] = (uint8_t)parts[1];
    out->addr[2] = (uint8_t)parts[2];
    out->addr[3] = (uint8_t)parts[3];
    if (out->prefix < 0 || out->prefix > 32) out->prefix = 32;
    return 1;
}

static int hex16(const char *s, size_t n, unsigned *out)
{
    unsigned v = 0;
    size_t i;
    if (n == 0 || n > 4) return 0;
    for (i = 0; i < n; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
        else return 0;
    }
    *out = v;
    return 1;
}

/* Minimal IPv6 parser, enough for configs exported by wg-quick. */
static int parse_ipv6(const char *s, WgIp *out)
{
    uint16_t words[8];
    int count = 0, gap = -1;
    const char *p = s;
    memset(out->addr, 0, sizeof(out->addr));
    if (*p == ':') {
        if (p[1] != ':') return 0;
        gap = 0;
        p += 2;
    }
    while (*p) {
        const char *start = p;
        unsigned v;
        while ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') ||
               (*p >= 'A' && *p <= 'F')) p++;
        if (p == start) break;
        if (!hex16(start, (size_t)(p - start), &v)) return 0;
        if (count >= 8) return 0;
        words[count++] = (uint16_t)v;
        if (*p == ':') {
            p++;
            if (*p == ':') {
                if (gap >= 0) return 0;
                gap = count;
                p++;
            }
        } else break;
    }
    if (*p) return 0;
    if (gap >= 0) {
        int tail = count - gap;
        int i;
        if (count >= 8) return 0;
        for (i = 0; i < tail; i++) words[7 - i] = words[count - 1 - i];
        for (i = gap; i < 8 - tail; i++) words[i] = 0;
        count = 8;
    }
    if (count != 8) return 0;
    {
        int i;
        for (i = 0; i < 8; i++) {
            out->addr[i * 2] = (uint8_t)(words[i] >> 8);
            out->addr[i * 2 + 1] = (uint8_t)words[i];
        }
    }
    out->family = 6;
    if (out->prefix < 0 || out->prefix > 128) out->prefix = 128;
    return 1;
}

int wg_ip_parse(const char *text, WgIp *out)
{
    char buf[96];
    char *slash;
    if (!text || !out) return 0;
    memset(out, 0, sizeof(*out));
    out->prefix = -1;
    pf_strlcpy(buf, text, sizeof(buf));
    slash = strchr(buf, '/');
    if (slash) {
        *slash = 0;
        out->prefix = pf_parse_int(slash + 1, -1);
    }
    if (!buf[0]) return 0;
    if (strchr(buf, ':')) {
        if (!parse_ipv6(buf, out)) return 0;
    } else {
        if (!parse_ipv4(buf, out)) return 0;
    }
    if (out->prefix < 0) out->prefix = out->family == 4 ? 32 : 128;
    return 1;
}

int wg_ip_format(const WgIp *ip, char *buf, size_t cap)
{
    if (!ip || !buf || !cap) return 0;
    if (ip->family == 4) {
        return snprintf(buf, cap, "%u.%u.%u.%u", ip->addr[0], ip->addr[1],
                        ip->addr[2], ip->addr[3]);
    }
    if (ip->family == 6) {
        return snprintf(buf, cap,
                        "%02x%02x:%02x%02x:%02x%02x:%02x%02x:"
                        "%02x%02x:%02x%02x:%02x%02x:%02x%02x",
                        ip->addr[0], ip->addr[1], ip->addr[2], ip->addr[3],
                        ip->addr[4], ip->addr[5], ip->addr[6], ip->addr[7],
                        ip->addr[8], ip->addr[9], ip->addr[10], ip->addr[11],
                        ip->addr[12], ip->addr[13], ip->addr[14], ip->addr[15]);
    }
    buf[0] = 0;
    return 0;
}

static int prefix_bytes(int prefix)
{
    return prefix / 8;
}

int wg_ip_contains(const WgIp *prefix, const uint8_t *addr, int family)
{
    int full, rem, i;
    if (!prefix || !addr || prefix->family != family) return 0;
    full = prefix_bytes(prefix->prefix);
    rem = prefix->prefix % 8;
    for (i = 0; i < full; i++)
        if (prefix->addr[i] != addr[i]) return 0;
    if (rem) {
        uint8_t mask = (uint8_t)(0xFFu << (8 - rem));
        if ((prefix->addr[full] & mask) != (addr[full] & mask)) return 0;
    }
    return 1;
}

int wg_ip_equal(const WgIp *a, const WgIp *b)
{
    return a && b && a->family == b->family && a->prefix == b->prefix &&
           memcmp(a->addr, b->addr, a->family == 4 ? 4 : 16) == 0;
}

int wg_config_route_peer(const WgConfig *cfg, const uint8_t *dest, int family)
{
    int i, j, best = -1, best_prefix = -1;
    if (!cfg || !dest) return -1;
    for (i = 0; i < cfg->peer_count; i++) {
        const WgPeerConfig *p = &cfg->peers[i];
        if (!p->enabled) continue;
        for (j = 0; j < p->allowed_count; j++) {
            const WgIp *a = &p->allowed[j];
            if (a->family == family && wg_ip_contains(a, dest, family) &&
                a->prefix > best_prefix) {
                best_prefix = a->prefix;
                best = i;
            }
        }
    }
    return best;
}

/* --------------------------------------------------------------- config */
static char *trim(char *s)
{
    char *e;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' ||
                     e[-1] == '\n')) *--e = 0;
    return s;
}

static void strip_comment(char *s)
{
    char quote = 0;
    for (; *s; s++) {
        if (*s == '"' || *s == '\'') {
            if (!quote) quote = *s;
            else if (quote == *s) quote = 0;
        } else if (!quote && (*s == '#' || *s == ';')) {
            *s = 0;
            return;
        }
    }
}

static int add_ip_list(WgIp *list, int *count, int max, char *value)
{
    char *p = value;
    while (p && *p) {
        char *comma = strpbrk(p, ", \t");
        if (comma) *comma = 0;
        p = trim(p);
        if (*p) {
            WgIp ip;
            if (!wg_ip_parse(p, &ip)) return 0;
            if (*count >= max) return 0;
            list[(*count)++] = ip;
        }
        if (!comma) break;
        p = comma + 1;
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
    }
    return 1;
}

static int parse_endpoint(WgPeerConfig *peer, const char *value,
                          char *err, size_t cap)
{
    char host[WG_MAX_ENDPOINT];
    const char *port = NULL;
    size_t n;
    if (!value || !*value) {
        snprintf(err, cap, "Endpoint is empty");
        return 0;
    }
    if (value[0] == '[') {
        const char *close = strchr(value, ']');
        if (!close) {
            snprintf(err, cap, "Endpoint IPv6 address is missing ']'");
            return 0;
        }
        n = (size_t)(close - value - 1);
        if (n >= sizeof(host)) {
            snprintf(err, cap, "Endpoint host is too long");
            return 0;
        }
        memcpy(host, value + 1, n);
        host[n] = 0;
        port = close[1] == ':' ? close + 2 : NULL;
    } else {
        const char *colon = strrchr(value, ':');
        if (colon && strchr(value, ':') == colon) {
            n = (size_t)(colon - value);
            if (n >= sizeof(host)) {
                snprintf(err, cap, "Endpoint host is too long");
                return 0;
            }
            memcpy(host, value, n);
            host[n] = 0;
            port = colon + 1;
        } else {
            pf_strlcpy(host, value, sizeof(host));
        }
    }
    if (!host[0]) {
        snprintf(err, cap, "Endpoint host is empty");
        return 0;
    }
    pf_strlcpy(peer->endpoint_host, host, sizeof(peer->endpoint_host));
    peer->endpoint_port = port && *port ? pf_parse_int(port, 0) : 51820;
    if (peer->endpoint_port <= 0 || peer->endpoint_port > 65535) {
        snprintf(err, cap, "Endpoint port is invalid");
        return 0;
    }
    peer->have_endpoint = 1;
    return 1;
}

static int decode_key(const char *b64, uint8_t out[32], const char *what,
                      char *err, size_t cap)
{
    int n = wg_base64_decode(b64, out, 32);
    if (n != 32) {
        snprintf(err, cap, "%s is not a 32-byte base64 key", what);
        return 0;
    }
    return 1;
}

PfResult wg_config_parse(WgConfig *cfg, const char *text, size_t len,
                         char *err, size_t errcap)
{
    size_t pos = 0;
    int section = 0;             /* 0 none, 1 interface, 2 peer */
    int have_private = 0;
    int have_address = 0;
    int line_no = 0;
    WgPeerConfig *peer = NULL;
    char local_err[160];
    if (!cfg || !text) return PF_E_ARG;
    memset(cfg, 0, sizeof(*cfg));
    cfg->mtu = 1420;
    cfg->endpoint_port = 51820;
    if (err && errcap) err[0] = 0;
    if (!err) { err = local_err; errcap = sizeof(local_err); }

    while (pos < len) {
        size_t start = pos, n;
        char line[512];
        char *s, *eq;
        line_no++;
        while (pos < len && text[pos] != '\n') pos++;
        n = pos - start;
        if (pos < len) pos++;
        if (n >= sizeof(line)) n = sizeof(line) - 1;
        memcpy(line, text + start, n);
        line[n] = 0;
        if (line_no == 1 && (unsigned char)line[0] == 0xEF) {
            memmove(line, line + 3, strlen(line + 3) + 1);
        }
        strip_comment(line);
        s = trim(line);
        if (!*s) continue;
        if (*s == '[') {
            if (!strcasecmp(s, "[Interface]")) {
                section = 1;
                peer = NULL;
            } else if (!strcasecmp(s, "[Peer]")) {
                if (cfg->peer_count >= WG_MAX_PEERS) {
                    snprintf(err, errcap, "Too many peers (max %d)", WG_MAX_PEERS);
                    return PF_E_UNSUPPORTED;
                }
                section = 2;
                peer = &cfg->peers[cfg->peer_count++];
                memset(peer, 0, sizeof(*peer));
                peer->enabled = 1;
                peer->keepalive = 0;
            } else {
                section = 0;
                peer = NULL;
            }
            continue;
        }
        eq = strchr(s, '=');
        if (!eq) {
            snprintf(err, errcap, "Line %d: expected key = value", line_no);
            return PF_E_PARSE;
        }
        *eq = 0;
        {
            char *key = trim(s);
            char *val = trim(eq + 1);
            if (section == 1) {
                if (!strcasecmp(key, "PrivateKey")) {
                    if (!decode_key(val, cfg->private_key, "PrivateKey", err, errcap))
                        return PF_E_PARSE;
                    have_private = 1;
                } else if (!strcasecmp(key, "Address")) {
                    if (!add_ip_list(cfg->addresses, &cfg->address_count,
                                     WG_MAX_ADDRESSES, val)) {
                        snprintf(err, errcap, "Line %d: invalid Address", line_no);
                        return PF_E_PARSE;
                    }
                    have_address = 1;
                } else if (!strcasecmp(key, "DNS")) {
                    if (!add_ip_list(cfg->dns, &cfg->dns_count, WG_MAX_DNS, val)) {
                        snprintf(err, errcap, "Line %d: invalid DNS address", line_no);
                        return PF_E_PARSE;
                    }
                } else if (!strcasecmp(key, "MTU")) {
                    cfg->mtu = pf_parse_int(val, 1420);
                } else if (!strcasecmp(key, "ListenPort")) {
                    cfg->listen_port = pf_parse_int(val, 0);
                } else if (!strcasecmp(key, "Table") ||
                           !strcasecmp(key, "FwMark") ||
                           !strcasecmp(key, "SaveConfig") ||
                           !strcasecmp(key, "PreUp") ||
                           !strcasecmp(key, "PostUp") ||
                           !strcasecmp(key, "PreDown") ||
                           !strcasecmp(key, "PostDown")) {
                    /* wg-quick-only options.  The PSP has no shell or route
                     * table, so they are accepted and ignored. */
                }
            } else if (section == 2 && peer) {
                if (!strcasecmp(key, "PublicKey")) {
                    if (!decode_key(val, peer->public_key, "PublicKey", err, errcap))
                        return PF_E_PARSE;
                } else if (!strcasecmp(key, "PresharedKey")) {
                    if (val[0] && strcmp(val, "-")) {
                        if (!decode_key(val, peer->psk, "PresharedKey", err, errcap))
                            return PF_E_PARSE;
                        peer->has_psk = 1;
                    }
                } else if (!strcasecmp(key, "Endpoint")) {
                    if (!parse_endpoint(peer, val, err, errcap)) return PF_E_PARSE;
                } else if (!strcasecmp(key, "AllowedIPs")) {
                    if (!add_ip_list(peer->allowed, &peer->allowed_count,
                                     WG_MAX_ALLOWED, val)) {
                        snprintf(err, errcap, "Line %d: invalid AllowedIPs", line_no);
                        return PF_E_PARSE;
                    }
                } else if (!strcasecmp(key, "PersistentKeepalive")) {
                    peer->keepalive = !strcasecmp(val, "off") ? 0 :
                                      pf_parse_int(val, 0);
                    if (peer->keepalive < 0) peer->keepalive = 0;
                    if (peer->keepalive > 65535) peer->keepalive = 65535;
                } else if (!strcasecmp(key, "Name")) {
                    /* ignored; peers are identified by their public key */
                }
            }
        }
    }

    if (!have_private) {
        snprintf(err, errcap, "Config is missing [Interface] PrivateKey");
        return PF_E_PARSE;
    }
    if (!have_address || cfg->address_count == 0) {
        snprintf(err, errcap, "Config is missing [Interface] Address");
        return PF_E_PARSE;
    }
    if (cfg->peer_count == 0) {
        snprintf(err, errcap, "Config has no [Peer] section");
        return PF_E_PARSE;
    }
    {
        int i, have_endpoint = 0;
        for (i = 0; i < cfg->peer_count; i++) {
            WgPeerConfig *p = &cfg->peers[i];
            if (!wg_is_zero(cfg->private_key, 32) &&
                !memcmp(cfg->private_key, p->public_key, 32)) {
                snprintf(err, errcap, "Peer %d public key equals the interface key", i + 1);
                return PF_E_PARSE;
            }
            if (p->allowed_count == 0) {
                /* Match wg-quick's most useful default for a client config. */
                p->allowed[0].family = 4;
                p->allowed[0].prefix = 0;
                memset(p->allowed[0].addr, 0, sizeof(p->allowed[0].addr));
                p->allowed_count = 1;
            }
            if (p->have_endpoint) have_endpoint = 1;
        }
        if (!have_endpoint) {
            snprintf(err, errcap, "Config has no peer Endpoint to connect to");
            return PF_E_PARSE;
        }
    }
    if (cfg->mtu < 1280 || cfg->mtu > 1500) cfg->mtu = 1420;
    if (cfg->listen_port < 0 || cfg->listen_port > 65535) cfg->listen_port = 0;
    wg_x25519_public(cfg->local_public, cfg->private_key);

    /* Legacy aliases used by the lwIP/statistics layer. */
    memcpy(cfg->peer_public, cfg->peers[0].public_key, 32);
    memcpy(cfg->psk, cfg->peers[0].psk, 32);
    cfg->has_psk = cfg->peers[0].has_psk;
    {
        int ai = 0, di = 0, i;
        for (i = 0; i < cfg->address_count; i++)
            if (cfg->addresses[i].family == 4) { ai = i; break; }
        for (i = 0; i < cfg->dns_count; i++)
            if (cfg->dns[i].family == 4) { di = i; break; }
        wg_ip_format(&cfg->addresses[ai], cfg->address, sizeof(cfg->address));
        cfg->prefix = cfg->addresses[ai].prefix;
        if (cfg->dns_count)
            wg_ip_format(&cfg->dns[di], cfg->dns_first, sizeof(cfg->dns_first));
    }
    pf_strlcpy(cfg->endpoint_host, cfg->peers[0].endpoint_host,
               sizeof(cfg->endpoint_host));
    cfg->endpoint_port = cfg->peers[0].endpoint_port;
    cfg->keepalive = cfg->peers[0].keepalive;
    return PF_OK;
}

PfResult wg_config_load(WgConfig *cfg, const char *path,
                        char *err, size_t errcap)
{
    static char buf[16384];
    size_t len = 0;
    int r = port_fs_read_file(path, buf, sizeof(buf) - 1, &len);
    if (r != PF_OK) {
        snprintf(err, errcap, "Cannot read %s", path ? path : "WireGuard config");
        return PF_E_IO;
    }
    buf[len] = 0;
    return wg_config_parse(cfg, buf, len, err, errcap);
}
