/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "io/net.h"
#include "vpn/vpn.h"
#include "port/port.h"

#define VPN_FD_MARK 0x40000000
static volatile int g_vpn;
static uint32_t g_rx_bytes, g_tx_bytes;
static PortMutex *g_vpn_lock;

void pf_net_lock_init(void)
{
    if (!g_vpn_lock) port_mutex_init(&g_vpn_lock);
}

void pf_net_lock_shutdown(void)
{
    if (g_vpn_lock) {
        port_mutex_destroy(g_vpn_lock);
        g_vpn_lock = NULL;
    }
}

void pf_net_vpn_lock(void)
{
    if (g_vpn_lock) port_mutex_lock(g_vpn_lock);
}

void pf_net_vpn_unlock(void)
{
    if (g_vpn_lock) port_mutex_unlock(g_vpn_lock);
}

void pf_net_traffic(uint32_t *rx_bytes, uint32_t *tx_bytes)
{
    if (rx_bytes) *rx_bytes = g_rx_bytes;
    if (tx_bytes) *tx_bytes = g_tx_bytes;
}

void pf_net_use_vpn(int on)
{
    pf_atomic_store(&g_vpn, on ? 1 : 0);
}

int pf_net_is_vpn(void)
{
    return pf_atomic_load(&g_vpn);
}

int pf_net_connect(const char *host, int port, int timeout_ms, int vpn,
                   char *err, size_t errcap)
{
    if (vpn) {
        int fd;
        pf_net_vpn_lock();
        fd = vpn_tcp_connect(host, port, timeout_ms, err, errcap);
        pf_net_vpn_unlock();
        return fd < 0 ? fd : (fd | VPN_FD_MARK);
    }
    return port_tcp_connect(host, port, timeout_ms, err, errcap);
}

int pf_net_send(int fd, const void *buf, size_t len, int timeout_ms)
{
    int n;
    if (fd & VPN_FD_MARK) {
        pf_net_vpn_lock();
        n = vpn_tcp_send(fd & ~VPN_FD_MARK, buf, len, timeout_ms);
        pf_net_vpn_unlock();
    } else {
        n = port_tcp_send(fd, buf, len, timeout_ms);
    }
    if (n > 0) __sync_fetch_and_add(&g_tx_bytes, (uint32_t)n);
    return n;
}

int pf_net_recv(int fd, void *buf, size_t len, int timeout_ms)
{
    int n;
    if (fd & VPN_FD_MARK) {
        pf_net_vpn_lock();
        n = vpn_tcp_recv(fd & ~VPN_FD_MARK, buf, len, timeout_ms);
        pf_net_vpn_unlock();
    } else {
        n = port_tcp_recv(fd, buf, len, timeout_ms);
    }
    if (n > 0) __sync_fetch_and_add(&g_rx_bytes, (uint32_t)n);
    return n;
}

void pf_net_close(int fd)
{
    if (fd < 0) return;
    if (fd & VPN_FD_MARK) {
        pf_net_vpn_lock();
        vpn_tcp_close(fd & ~VPN_FD_MARK);
        pf_net_vpn_unlock();
    } else {
        port_tcp_close(fd);
    }
}
