/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Transport selection: PSP/LAN sockets or the in-app WireGuard stack. */
#ifndef IO_NET_H
#define IO_NET_H

#include "base/base.h"

void pf_net_use_vpn(int on);
int  pf_net_is_vpn(void);
/* Lifecycle for the VPN transport lock.  The lock serialises the WireGuard
 * engine, which is single-owner, while plain TCP lanes stay independent. */
void pf_net_lock_init(void);
void pf_net_lock_shutdown(void);
void pf_net_vpn_lock(void);
void pf_net_vpn_unlock(void);

int  pf_net_connect(const char *host, int port, int timeout_ms, int vpn,
                    char *err, size_t errcap);
int  pf_net_send(int fd, const void *buf, size_t len, int timeout_ms);
int  pf_net_recv(int fd, void *buf, size_t len, int timeout_ms);
void pf_net_close(int fd);

/* Cumulative application bytes moved over the TCP transport (wrapped
 * counters).  The debug overlay samples them to show RX/TX speed. */
void pf_net_traffic(uint32_t *rx_bytes, uint32_t *tx_bytes);

#endif
