/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Wi-Fi/APCTL state, TCP sockets and the UDP transport used by WireGuard. */
#ifndef PORT_NET_H
#define PORT_NET_H

#include "base/base.h"

typedef enum {
    PORT_NET_DOWN = 0,
    PORT_NET_CONNECTED,
    PORT_NET_CONNECTING,
    PORT_NET_FAILED
} PortNetState;

PfResult     port_net_init(void);
void         port_net_shutdown(void);
PortNetState port_net_state(void);
/* Increments on every APCTL state change, so the VPN can notice a link
 * transition that happened between two pump calls. */
uint32_t port_net_generation(void);
PfResult     port_net_ensure(int timeout_ms);   /* may open APCTL dialog? no */
/* Called from the network wait loops so a player can keep feeding its ring
 * from the card while a connect/handshake/receive is stalled. */
typedef void (*PortWaitHook)(void *ctx);
void         port_set_wait_hook(PortWaitHook fn, void *ctx);
void         port_wait_hook(void);
/* Returns the last PSP network profile (1..8) the console connected to,
 * or 0 when the firmware has no last connection. */
int          port_net_last_profile(void);
/* Maps the active PSP connection to its stored infrastructure profile
 * (1..8) and optionally copies the profile name.  Returns 0 when the
 * console is disconnected or the slot cannot be identified. */
int          port_net_current_profile(char *name, size_t cap);
/* Copies the network name the console is connecting to (or is connected to):
 * the SSID when available, otherwise the PSP profile name.  Returns 0 when no
 * name can be determined yet. */
int          port_net_connection_name(char *name, size_t cap);
/* Drops the active APCTL connection (needed before the Wi-Fi dialog opens). */
int          port_net_disconnect(void);
/* Connects one saved infrastructure profile (1..8). */
int          port_net_connect_profile(int id);
int          port_wlan_switch_on(void);
void         port_keep_awake(int active);
int          port_netconf_open(void);           /* PSP network settings dialog */
int          port_netconf_poll(void);           /* 1 done, 0 running, <0 error */
int          port_tcp_connect(const char *host, int port, int timeout_ms,
                              char *err, size_t errcap);
int          port_tcp_send(int fd, const void *buf, size_t len, int timeout_ms);
int          port_tcp_recv(int fd, void *buf, size_t len, int timeout_ms);
void         port_tcp_close(int fd);

/* UDP for the WireGuard transport.  Addresses are IPv4 in network byte order.
 * `port` 0 binds an ephemeral port; otherwise the configured ListenPort. */
int  port_udp_open(int port, char *err, size_t errcap);
int  port_udp_resolve(const char *host, uint32_t *addr_be, char *err, size_t errcap);
int  port_udp_sendto(int fd, uint32_t addr_be, int port, const void *buf,
                     size_t len, int timeout_ms);
/* >0 bytes, PF_E_TIMEOUT, or another negative error. */
int  port_udp_recvfrom(int fd, void *buf, size_t len, int timeout_ms,
                       uint32_t *from_addr_be, int *from_port);
void port_udp_close(int fd);

#endif
