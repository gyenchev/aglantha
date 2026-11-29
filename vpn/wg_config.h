/* SPDX-License-Identifier: GPL-3.0-or-later */
/* WireGuard .conf parsing: interface addresses, DNS, MTU and peers. */
#ifndef VPN_WG_CONFIG_H
#define VPN_WG_CONFIG_H

#include "base/base.h"

#define WG_MAX_PEERS       4
#define WG_MAX_ALLOWED     8
#define WG_MAX_ADDRESSES   4
#define WG_MAX_DNS         4
#define WG_MAX_ENDPOINT    128

typedef struct WgIp {
    int      family;          /* 4 or 6 (6 parsed, not routed by the PSP) */
    int      prefix;          /* 0..32 / 0..128 */
    uint8_t  addr[16];        /* network order bytes */
} WgIp;

typedef struct WgPeerConfig {
    uint8_t  public_key[32];
    uint8_t  psk[32];
    int      has_psk;

    char     endpoint_host[WG_MAX_ENDPOINT];
    int      endpoint_port;
    int      have_endpoint;

    int      keepalive;       /* seconds, 0 = off */
    int      enabled;

    WgIp     allowed[WG_MAX_ALLOWED];
    int      allowed_count;
} WgPeerConfig;

typedef struct WgConfig {
    uint8_t  private_key[32];
    uint8_t  local_public[32];

    WgIp     addresses[WG_MAX_ADDRESSES];
    int      address_count;
    WgIp     dns[WG_MAX_DNS];
    int      dns_count;

    int      mtu;
    int      listen_port;     /* 0 = ephemeral client port */
    int      peer_count;
    WgPeerConfig peers[WG_MAX_PEERS];

    /* Convenience aliases for the first address/peer.  They keep the existing
     * lwIP and statistics code small and are filled by the parser. */
    uint8_t  peer_public[32];
    uint8_t  psk[32];
    int      has_psk;
    char     address[64];
    int      prefix;
    char     dns_first[64];
    char     endpoint_host[WG_MAX_ENDPOINT];
    int      endpoint_port;
    int      keepalive;
} WgConfig;

PfResult wg_config_parse(WgConfig *cfg, const char *text, size_t len,
                         char *err, size_t errcap);
PfResult wg_config_load(WgConfig *cfg, const char *path,
                        char *err, size_t errcap);

int  wg_ip_parse(const char *text, WgIp *out);
int  wg_ip_format(const WgIp *ip, char *buf, size_t cap);
int  wg_ip_contains(const WgIp *prefix, const uint8_t *addr, int family);
int  wg_ip_equal(const WgIp *a, const WgIp *b);
int  wg_config_route_peer(const WgConfig *cfg, const uint8_t *dest, int family);

#endif
