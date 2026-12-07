/* SPDX-License-Identifier: GPL-3.0-or-later */
/* User-space TCP/IP over WireGuard. */
#ifndef VPN_VPN_H
#define VPN_VPN_H

#include "base/base.h"
#include "vpn/wg.h"

PfResult vpn_start(const char *config_path, char *err, size_t errcap);
void     vpn_init(void);
void     vpn_stop(void);
void     vpn_cancel(void);
void     vpn_maintenance(void);
/* The pump owns the tunnel lifecycle.  manage() runs under the VPN lock
 * before each service pass, so the model can start/stop the tunnel without
 * putting that work on a request lane. */
typedef void (*VpnPumpHook)(void *ud);
void     vpn_pump_start(VpnPumpHook manage, void *ud);
void     vpn_pump_stop(void);
int      vpn_pump_running(void);
int      vpn_started(void);
int      vpn_up(void);
const char *vpn_state(void);
const char *vpn_error(void);
void        vpn_get_stats(WgStats *out);

int  vpn_tcp_connect(const char *host, int port, int timeout_ms,
                     char *err, size_t errcap);
int  vpn_tcp_send(int fd, const void *buf, size_t len, int timeout_ms);
int  vpn_tcp_recv(int fd, void *buf, size_t len, int timeout_ms);
void vpn_tcp_close(int fd);

#endif
