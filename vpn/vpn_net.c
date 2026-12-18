/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "vpn/vpn.h"
#include "vpn/wg.h"
#include "vpn/wg_config.h"
#include "io/net.h"
#include "base/log.h"
#include "base/mem.h"
#include "port/port.h"

#include "lwip/init.h"
#include "lwip/def.h"
#include "lwip/ip.h"
#include "lwip/netif.h"
#include "lwip/ip_addr.h"
#include "lwip/ip4_addr.h"
#include "lwip/tcp.h"
#include "lwip/pbuf.h"
#include "lwip/dns.h"
#include "lwip/timeouts.h"

#include <string.h>

#define VPN_MAX_CONN 4
#define VPN_RXQ_MAX 64
#define VPN_FRAME_MAX 1600
/* After this long without any handshake the endpoint is almost certainly
 * unreachable or rejecting us silently, so say so instead of "connecting". */
#define VPN_NO_REPLY_MS 30000u

/* One slot per outstanding lwIP DNS request. The storage is static because
 * lwIP may invoke dns_cb() long after vpn_resolve() has timed out and returned:
 * a stack frame would be dead by then. A slot is only handed out while
 * in_use == 0, and the callback clears in_use, so a slot cannot be recycled
 * before its request's callback has run. lwIP invokes the callback exactly
 * once per accepted request (dns.c: dns_call_found() clears req->found before
 * returning, and the retry timeout path flushes the entry). */
#define VPN_DNS_SLOTS 4

typedef struct DnsWait {
    int in_use;                 /* owned by vpn_resolve() until cb or error */
    int done;
    int ok;
    ip_addr_t addr;
} DnsWait;

static DnsWait g_dns_wait[VPN_DNS_SLOTS];

typedef struct VpnConn {
    int used;
    struct tcp_pcb *pcb;
    int connected;
    int closed;
    int failed;
    int rx_logged;
    char err[96];
    struct pbuf *rxq[VPN_RXQ_MAX];
    int rxq_head;
    int rxq_tail;
    int rxq_count;
    size_t rx_off;
} VpnConn;

static WgTunnel *g_wg;
static WgConfig g_cfg;
static struct netif g_netif;
static int g_lwip_ready;
static int g_started;
static char g_state[24] = "off";
static char g_err[160];
static VpnConn g_conns[VPN_MAX_CONN];
static volatile int g_vpn_up_flag;
static PortMutex *g_stats_mutex;
static WgStats g_stats_snapshot;
static uint32_t g_stats_log_ms;
static PortNetState g_last_net_state = PORT_NET_DOWN;
static uint32_t g_last_reopen_ms;
static uint32_t g_net_generation;
static uint32_t g_hs_fail_ms;

static void vpn_publish_up(int up)
{
    __sync_lock_test_and_set(&g_vpn_up_flag, up ? 1 : 0);
}

static void vpn_stats_lock(void)
{
    if (g_stats_mutex) port_mutex_lock(g_stats_mutex);
}

static void vpn_stats_unlock(void)
{
    if (g_stats_mutex) port_mutex_unlock(g_stats_mutex);
}

static void vpn_refresh_stats(void)
{
    WgStats stats;
    WgStats previous;
    int changed, first_data;
    uint32_t now;
    if (g_wg) wg_get_stats(g_wg, &stats);
    else memset(&stats, 0, sizeof(stats));
    if (g_cfg.endpoint_host[0]) {
        pf_strlcpy(stats.endpoint_host, g_cfg.endpoint_host,
                   sizeof(stats.endpoint_host));
        stats.endpoint_port = g_cfg.endpoint_port;
    }
    vpn_stats_lock();
    previous = g_stats_snapshot;
    g_stats_snapshot = stats;
    vpn_stats_unlock();
    changed = stats.up != previous.up ||
              stats.rx_packets != previous.rx_packets ||
              stats.tx_packets != previous.tx_packets ||
              strcmp(stats.endpoint_host, previous.endpoint_host) ||
              stats.endpoint_port != previous.endpoint_port;
    first_data = (!previous.rx_packets && stats.rx_packets) ||
                 (!previous.tx_packets && stats.tx_packets);
    now = port_now_ms();
    if (changed && (stats.up != previous.up || first_data ||
                    !g_stats_log_ms ||
                    (uint32_t)(now - g_stats_log_ms) >= 2000u)) {
        g_stats_log_ms = now;
        pf_logf("vpn stats: %s:%d up=%d rx=%llu/%u tx=%llu/%u",
                stats.endpoint_host, stats.endpoint_port, stats.up,
                (unsigned long long)stats.rx_bytes, stats.rx_packets,
                (unsigned long long)stats.tx_bytes, stats.tx_packets);
    }
}

static err_t vpn_netif_output(struct netif *netif, struct pbuf *p,
                              const ip4_addr_t *ipaddr);
static err_t vpn_ip_input(struct pbuf *p, struct netif *netif);

/* ----------------------------------------------------------- lwIP glue */
u32_t sys_now(void)
{
    return (u32_t)port_now_ms();
}

static err_t vpn_netif_init(struct netif *netif)
{
    netif->name[0] = 'w';
    netif->name[1] = 'g';
    netif->mtu = (u16_t)(g_cfg.mtu > 0 ? g_cfg.mtu : 1420);
    netif->flags = NETIF_FLAG_BROADCAST;
    netif->output = vpn_netif_output;
    netif->linkoutput = NULL;
    return ERR_OK;
}

static err_t vpn_netif_output(struct netif *netif, struct pbuf *p,
                              const ip4_addr_t *ipaddr)
{
    uint8_t packet[VPN_FRAME_MAX];
    (void)netif; (void)ipaddr;
    if (!g_wg || (size_t)p->tot_len + 32 > sizeof(packet)) return ERR_BUF;
    pbuf_copy_partial(p, packet, p->tot_len, 0);
    {
        int r = wg_send_ip(g_wg, packet, p->tot_len);
        /* Stats are published from vpn_service()/vpn_maintenance().  Refreshing
         * here took the snapshot mutex (and compared endpoint strings) for
         * every outgoing packet, on the lwIP output path. */
        return r == PF_E_ARG ? ERR_RTE : (r < 0 ? ERR_IF : ERR_OK);
    }
}

static err_t vpn_ip_input(struct pbuf *p, struct netif *netif)
{
    (void)netif;
    return ip_input(p, &g_netif);
}

static void vpn_inject(const uint8_t *packet, size_t len)
{
    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
    if (!p) return;
    if (pbuf_take(p, packet, (u16_t)len) != ERR_OK) {
        pbuf_free(p);
        return;
    }
    (void)ip_input(p, &g_netif);
}

/* wg_reopen() closes the UDP socket, forgets the resolved endpoint and queues
 * a fresh handshake, while the established session keeps running until the new
 * one is ready.  That lets a tunnel recover from a stale socket or a link blip
 * without dropping the picture and the status back to "handshaking". */
static void vpn_reopen(void)
{
    if (!g_wg) return;
    wg_reopen(g_wg);
    g_last_reopen_ms = port_now_ms();
    g_err[0] = 0;
}

static void vpn_reopen_if_due(uint32_t min_ms)
{
    if (!g_wg) return;
    if (!pf_elapsed_ms_at_least(g_last_reopen_ms, port_now_ms(), min_ms))
        return;
    pf_logf("vpn: reopening the tunnel socket (%us without a handshake)",
            (unsigned)(min_ms / 1000u));
    vpn_reopen();
}

/* A silent server and a dropped packet look identical on the wire.  Once a
 * handshake has been failing for a while, name the endpoint instead of
 * showing "Handshaking" forever; a success clears it. */
static void vpn_track_handshake(int up, uint32_t now)
{
    if (up) {
        g_hs_fail_ms = 0;
        return;
    }
    if (!g_hs_fail_ms) {
        g_hs_fail_ms = now ? now : 1;
        return;
    }
    if (!g_err[0] &&
        pf_elapsed_ms_at_least(g_hs_fail_ms, now, VPN_NO_REPLY_MS)) {
        pf_strlcpy(g_err,
                   "No reply from the VPN endpoint (port, firewall or peer key)",
                   sizeof(g_err));
        pf_logf("vpn: no reply from %s:%d", g_cfg.endpoint_host,
                g_cfg.endpoint_port);
    }
}

static void vpn_service(void)
{
    uint8_t packet[VPN_FRAME_MAX];
    PortNetState ns;
    uint32_t gen;
    int i;
    if (!g_started) return;
    /* Every pump path (worker loop, TCP send/recv, DNS waits, stream fetches)
     * comes through here, so the link check must live here too.  The generation
     * counter notices a transition even when no pump ran while the link was
     * down.  Like the official clients, the socket is kept for the tunnel's
     * lifetime; only a real link change or a hard UDP error replaces it. */
    ns = port_net_state();
    gen = port_net_generation();
    if (gen != g_net_generation) {
        pf_logf("vpn: link changed, resetting the tunnel (state %d, last %d)",
                (int)ns, (int)g_last_net_state);
        g_net_generation = gen;
        vpn_reopen();
    }
    g_last_net_state = ns;
    if (ns != PORT_NET_CONNECTED) {
        g_hs_fail_ms = 0;
        vpn_publish_up(0);
        pf_strlcpy(g_state, "idle", sizeof(g_state));
        vpn_refresh_stats();
        return;
    }
    wg_tick(g_wg);
    for (i = 0; i < 16; i++) {
        size_t len = 0;
        int r = wg_poll(g_wg, packet, sizeof(packet), &len, 0);
        if (r < 0) {
            pf_strlcpy(g_state, "error", sizeof(g_state));
            pf_strlcpy(g_err, wg_error(g_wg), sizeof(g_err));
            vpn_reopen_if_due(2000u);
            break;
        }
        if (r == 0) break;
        if (len > 0) vpn_inject(packet, len);
    }
    sys_check_timeouts();
    if (g_wg) {
        const char *state = wg_state(g_wg);
        int up = wg_is_up(g_wg) && !strcmp(state, "up");
        pf_strlcpy(g_state, state, sizeof(g_state));
        vpn_publish_up(up);
        if (up) g_err[0] = 0;
        else if (!strcmp(state, "error"))
            pf_strlcpy(g_err, wg_error(g_wg), sizeof(g_err));
        vpn_track_handshake(up, port_now_ms());
    } else {
        vpn_publish_up(0);
    }
    vpn_refresh_stats();
}

void vpn_maintenance(void)
{
    vpn_service();
}

/* A dedicated pump keeps handshakes, keepalives and rekeys running even while
 * a lane owns the tunnel for a long request. */
static PortThread *g_pump;
static volatile int g_pump_run;
static VpnPumpHook g_pump_manage;
static void *g_pump_ud;

static void vpn_pump_main(void *arg)
{
    (void)arg;
    while (pf_atomic_load(&g_pump_run)) {
        pf_net_vpn_lock();
        if (g_pump_manage) g_pump_manage(g_pump_ud);
        vpn_service();
        pf_net_vpn_unlock();
        port_sleep_ms(20);
    }
}

void vpn_pump_start(VpnPumpHook manage, void *ud)
{
    if (g_pump) return;
    g_pump_manage = manage;
    g_pump_ud = ud;
    g_pump_run = 1;
    /* The hook can run vpn_start(), which parses the config and initialises
     * lwIP; give it the same headroom as a worker lane. */
    if (port_thread_start(&g_pump, "vpn", vpn_pump_main, NULL, 96) != PF_OK) {
        pf_logf("vpn: could not start the pump thread");
        g_pump = NULL;
        g_pump_run = 0;
        g_pump_manage = NULL;
        g_pump_ud = NULL;
    }
}

int vpn_pump_running(void)
{
    return g_pump != NULL;
}

void vpn_pump_stop(void)
{
    if (!g_pump) return;
    pf_atomic_store(&g_pump_run, 0);
    if (port_thread_join(g_pump, 2000) == PF_OK) {
        port_thread_destroy(g_pump);
        g_pump = NULL;
        g_pump_manage = NULL;
        g_pump_ud = NULL;
    } else {
        pf_logf("vpn: pump thread did not stop in 2s; leaving it");
    }
}

/* --------------------------------------------------------------- DNS */
static void dns_cb(const char *name, const ip_addr_t *ipaddr, void *arg)
{
    DnsWait *w = (DnsWait *)arg;
    (void)name;
    if (ipaddr) {
        ip_addr_copy(w->addr, *ipaddr);
        w->ok = 1;
    }
    w->done = 1;
    w->in_use = 0;     /* lwIP will not call back again for this request */
}

static DnsWait *dns_wait_alloc(void)
{
    int i;
    for (i = 0; i < VPN_DNS_SLOTS; i++) {
        if (!g_dns_wait[i].in_use) {
            DnsWait *w = &g_dns_wait[i];
            memset(w, 0, sizeof(*w));
            w->in_use = 1;
            return w;
        }
    }
    return NULL;
}

static int vpn_resolve(const char *host, ip_addr_t *out, int timeout_ms)
{
    ip4_addr_t ip4;
    DnsWait *wait;
    err_t err;
    uint32_t start = port_now_ms();

    if (ip4addr_aton(host, &ip4)) {
        ip_addr_copy_from_ip4(*out, ip4);
        return PF_OK;
    }
    wait = dns_wait_alloc();
    if (!wait) {
        /* All slots still wait for a callback that outlived its caller. */
        return PF_E_BUSY;
    }
    err = dns_gethostbyname(host, &wait->addr, dns_cb, wait);
    if (err == ERR_OK) {
        *out = wait->addr;
        wait->in_use = 0;  /* no callback follows a synchronous hit */
        return PF_OK;
    }
    if (err != ERR_INPROGRESS) {
        wait->in_use = 0;  /* request rejected, no callback will arrive */
        return PF_E_NET;
    }
    while (!wait->done) {
        vpn_service();
        if (wait->done) break;
        if ((uint32_t)(port_now_ms() - start) >= (uint32_t)timeout_ms)
            return PF_E_TIMEOUT;   /* slot stays in_use until dns_cb() runs */
        /* Let the pump run while this request waits for the resolver. */
        pf_net_vpn_unlock();
        port_sleep_ms(2);
        port_wait_hook();
        pf_net_vpn_lock();
    }
    if (!wait->ok) return PF_E_NET;
    *out = wait->addr;
    return PF_OK;
}

/* --------------------------------------------------------------- TCP */
static void conn_clear_rx(VpnConn *c)
{
    while (c->rxq_count > 0) {
        pbuf_free(c->rxq[c->rxq_head]);
        c->rxq_head = (c->rxq_head + 1) % VPN_RXQ_MAX;
        c->rxq_count--;
    }
    c->rxq_tail = c->rxq_head;
    c->rx_off = 0;
}

static void conn_reset(VpnConn *c)
{
    memset(c, 0, sizeof(*c));
}

/* Abandon a connection attempt and return its queued pbufs to lwIP. */
static void conn_abort(VpnConn *c)
{
    if (!c) return;
    if (c->pcb) {
        tcp_arg(c->pcb, NULL);
        tcp_recv(c->pcb, NULL);
        tcp_err(c->pcb, NULL);
        tcp_abort(c->pcb);
        c->pcb = NULL;
    }
    conn_clear_rx(c);
    conn_reset(c);
}

/* The tunnel cannot make progress while Wi-Fi is down (vpn_service() returns
 * early), so abort a wait after a short grace instead of polling to the
 * caller's deadline.  port_net_state() is sampled at most every 100 ms. */
static int vpn_wait_link_lost(uint32_t *down_since, uint32_t *checked_ms)
{
    uint32_t now = port_now_ms();
    if ((uint32_t)(now - *checked_ms) < 100u) return 0;
    *checked_ms = now;
    if (port_net_state() == PORT_NET_CONNECTED) {
        *down_since = 0;
        return 0;
    }
    if (!*down_since) {
        *down_since = now;
        return 0;
    }
    return (uint32_t)(now - *down_since) >= 500u;
}

static err_t conn_recv_cb(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    VpnConn *c = (VpnConn *)arg;
    (void)pcb;
    if (err != ERR_OK) {
        c->failed = 1;
        pf_strlcpy(c->err, "TCP receive error", sizeof(c->err));
        if (p) pbuf_free(p);
        return ERR_OK;
    }
    if (!p) {
        c->closed = 1;
        return ERR_OK;
    }
    if (!c->rx_logged) {
        pf_logf("vpn TCP: received first segment (%u bytes)",
                (unsigned)p->tot_len);
        c->rx_logged = 1;
    }
    if (c->rxq_count >= VPN_RXQ_MAX) {
        /* The app is not draining; do not acknowledge, keep the pbuf. */
        return ERR_MEM;
    }
    c->rxq[c->rxq_tail] = p;
    c->rxq_tail = (c->rxq_tail + 1) % VPN_RXQ_MAX;
    c->rxq_count++;
    return ERR_OK;
}

static err_t conn_connected_cb(void *arg, struct tcp_pcb *pcb, err_t err)
{
    VpnConn *c = (VpnConn *)arg;
    (void)pcb;
    if (err == ERR_OK) {
        c->connected = 1;
        pf_logf("vpn TCP: connected");
    }
    else {
        c->failed = 1;
        snprintf(c->err, sizeof(c->err), "TCP connect error %d", (int)err);
        pf_logf("vpn TCP: connect error %d", (int)err);
    }
    return ERR_OK;
}

static void conn_err_cb(void *arg, err_t err)
{
    VpnConn *c = (VpnConn *)arg;
    c->failed = 1;
    c->pcb = NULL;
    snprintf(c->err, sizeof(c->err), "TCP error %d", (int)err);
}

void vpn_get_stats(WgStats *out)
{
    if (!out) return;
    if (!g_stats_mutex) {
        memset(out, 0, sizeof(*out));
        return;
    }
    vpn_stats_lock();
    *out = g_stats_snapshot;
    vpn_stats_unlock();
}

/* Unblocks a handshake in progress; the tunnel stays open until vpn_stop. */
void vpn_cancel(void)
{
    if (g_wg) wg_cancel(g_wg);
}

int vpn_started(void) { return g_started; }
int vpn_up(void) { return __sync_val_compare_and_swap(&g_vpn_up_flag, 0, 0); }
const char *vpn_state(void) { return g_state; }
const char *vpn_error(void)
{
    if (g_err[0]) return g_err;
    return g_wg ? wg_error(g_wg) : "";
}

static void vpn_set_error(const char *msg)
{
    pf_strlcpy(g_err, msg, sizeof(g_err));
    pf_strlcpy(g_state, "error", sizeof(g_state));
    pf_logf("vpn: %s", msg);
}

/* Earlier builds persisted a TAI64N ceiling in these files.  The live
 * timestamp is now in `vpn.ts` (managed by wg.c), which must survive restarts;
 * only these legacy files are dropped. */
static void vpn_drop_legacy_timestamp_state(void)
{
    char path[320];
    snprintf(path, sizeof(path), "%s/vpn.state", port_data_dir());
    port_fs_remove(path);
    snprintf(path, sizeof(path), "%s/vpn.state.a", port_data_dir());
    port_fs_remove(path);
    snprintf(path, sizeof(path), "%s/vpn.state.b", port_data_dir());
    port_fs_remove(path);
}

/* The UI thread reads the snapshot every few seconds; create the mutex before
 * the worker starts instead of racing the first vpn_start(). */
void vpn_init(void)
{
    if (!g_stats_mutex) port_mutex_init(&g_stats_mutex);
}

PfResult vpn_start(const char *config_path, char *err, size_t errcap)
{
    ip4_addr_t ip, mask, gw;
    uint32_t mask_bits;
    char cerr[160] = "";

    if (g_started) vpn_stop();
    vpn_init();
    vpn_drop_legacy_timestamp_state();
    vpn_publish_up(0);
    g_err[0] = 0;
    if (!config_path || wg_config_load(&g_cfg, config_path, cerr, sizeof(cerr)) != PF_OK) {
        vpn_set_error(cerr[0] ? cerr : "WireGuard config not found");
        vpn_refresh_stats();
        if (err) pf_strlcpy(err, g_err, errcap);
        return PF_E_IO;
    }
    vpn_refresh_stats();
    if (!g_lwip_ready) {
        lwip_init();
        g_lwip_ready = 1;
    }
    g_wg = wg_open(&g_cfg, cerr, sizeof(cerr));
    if (!g_wg) {
        vpn_set_error(cerr[0] ? cerr : "WireGuard init failed");
        if (err) pf_strlcpy(err, g_err, errcap);
        return PF_E_NET;
    }
    if (!ip4addr_aton(g_cfg.address, &ip)) {
        wg_close(g_wg);
        g_wg = NULL;
        vpn_set_error("Invalid Address in WireGuard config");
        if (err) pf_strlcpy(err, g_err, errcap);
        return PF_E_PARSE;
    }
    mask_bits = g_cfg.prefix == 0 ? 0 :
                (g_cfg.prefix >= 32 ? 0xFFFFFFFFu : (0xFFFFFFFFu << (32 - g_cfg.prefix)));
    mask.addr = lwip_htonl(mask_bits);
    gw = ip;
    memset(&g_netif, 0, sizeof(g_netif));
    if (!netif_add(&g_netif, &ip, &mask, &gw, NULL, vpn_netif_init, vpn_ip_input)) {
        wg_close(g_wg);
        g_wg = NULL;
        vpn_set_error("Could not create VPN interface");
        if (err) pf_strlcpy(err, g_err, errcap);
        return PF_E_NET;
    }
    netif_set_default(&g_netif);
    netif_set_up(&g_netif);
    netif_set_link_up(&g_netif);
    if (g_cfg.dns_count > 0 && g_cfg.dns[0].family == 4) {
        ip4_addr_t d4;
        ip_addr_t dns;
        char dns_text[48];
        wg_ip_format(&g_cfg.dns[0], dns_text, sizeof(dns_text));
        if (ip4addr_aton(dns_text, &d4)) {
            ip_addr_copy_from_ip4(dns, d4);
            dns_setserver(0, &dns);
        }
    }
    g_started = 1;
    g_last_reopen_ms = port_now_ms();
    g_net_generation = port_net_generation();
    g_hs_fail_ms = 0;
    {
        PortNetState ns = port_net_state();
        pf_logf("diag: vpn start net=%d prev_net=%d", (int)ns,
                (int)g_last_net_state);
        g_last_net_state = ns;
    }
    g_err[0] = 0;
    pf_strlcpy(g_state, "idle", sizeof(g_state));
    vpn_refresh_stats();
    pf_logf("vpn: %s/%d via %s:%d, DNS %s", g_cfg.address, g_cfg.prefix,
            g_cfg.endpoint_host, g_cfg.endpoint_port,
            g_cfg.dns_first[0] ? g_cfg.dns_first : "-");
    if (err && errcap) err[0] = 0;
    return PF_OK;
}

void vpn_stop(void)
{
    int i;
    vpn_publish_up(0);
    for (i = 0; i < VPN_MAX_CONN; i++) {
        if (g_conns[i].used) vpn_tcp_close(i);
    }
    if (g_started) {
        netif_set_down(&g_netif);
        netif_set_link_down(&g_netif);
        netif_remove(&g_netif);
    }
    if (g_wg) {
        wg_close(g_wg);
        g_wg = NULL;
    }
    g_started = 0;
    g_hs_fail_ms = 0;
    pf_strlcpy(g_state, "off", sizeof(g_state));
    vpn_refresh_stats();
}

static int conn_alloc(void)
{
    int i;
    for (i = 0; i < VPN_MAX_CONN; i++)
        if (!g_conns[i].used) return i;
    return -1;
}

int vpn_tcp_connect(const char *host, int port, int timeout_ms,
                    char *err, size_t errcap)
{
    VpnConn *c;
    int idx;
    ip_addr_t ip;
    err_t r;
    uint32_t start;
    int hs_timeout = timeout_ms > 12000 ? 12000 : timeout_ms;

    pf_logf("vpn TCP: start %s:%d", host ? host : "", port);
    if (err && errcap) err[0] = 0;
    if (!g_started) {
        if (err) pf_strlcpy(err, "VPN is not started", errcap);
        return PF_E_NET;
    }
    /* Some network jobs bypass process()'s Wi-Fi ensure; never initiate WG offline. */
    if (port_net_state() != PORT_NET_CONNECTED)
        pf_logf("vpn TCP: waiting for Wi-Fi before handshake");
    {
        PfResult nr;
        /* Wi-Fi association can take seconds; do not hold the VPN lock while
         * waiting, or the pump cannot start/stop the tunnel. */
        pf_net_vpn_unlock();
        nr = port_net_ensure(timeout_ms);
        pf_net_vpn_lock();
        if (nr != PF_OK) {
            const char *msg = nr == PF_E_TIMEOUT
                ? "Wi-Fi connection timed out"
                : "Wi-Fi is not connected";
            vpn_set_error(msg);
            vpn_publish_up(0);
            vpn_refresh_stats();
            if (err) pf_strlcpy(err, msg, errcap);
            return nr;
        }
        if (!g_started) {
            if (err) pf_strlcpy(err, "VPN is not started", errcap);
            return PF_E_NET;
        }
    }
    if (g_last_net_state != PORT_NET_CONNECTED) {
        pf_logf("diag: vpn tcp opens tunnel, last_net=%d",
                (int)g_last_net_state);
        wg_reopen(g_wg);
        g_last_net_state = PORT_NET_CONNECTED;
    } else {
        pf_logf("diag: vpn tcp reuses tunnel, net=%d",
                (int)port_net_state());
    }
    /* The manager keeps handshaking in the background; a request only waits a
     * short while so the UI never sits in a 90-second connect loop. */
    if (!wg_is_up(g_wg)) {
        uint32_t hs_start = port_now_ms();
        int wait_ms = hs_timeout > 3000 ? 3000 : hs_timeout;
        while (!wg_is_up(g_wg) &&
               (uint32_t)(port_now_ms() - hs_start) < (uint32_t)wait_ms) {
            vpn_service();
            if (wg_is_up(g_wg)) break;
            /* Yield the lock so the pump can manage the tunnel too. */
            pf_net_vpn_unlock();
            port_sleep_ms(10);
            port_wait_hook();
            pf_net_vpn_lock();
            if (!g_started) break;
        }
        vpn_refresh_stats();
        pf_strlcpy(g_state, wg_state(g_wg), sizeof(g_state));
        if (wg_is_up(g_wg)) {
            g_err[0] = 0;
            vpn_publish_up(1);
        } else {
            pf_strlcpy(g_err, wg_error(g_wg), sizeof(g_err));
            if (err) pf_strlcpy(err, "VPN is connecting (check the VPN page)",
                                errcap);
            return PF_E_NET;
        }
    }
    pf_logf("vpn TCP: resolve %s", host);
    if (vpn_resolve(host, &ip, 5000) != PF_OK) {
        pf_logf("vpn TCP: resolve failed");
        if (err) snprintf(err, errcap, "VPN DNS could not resolve %s", host);
        return PF_E_NET;
    }
    if (!g_started) {
        if (err) pf_strlcpy(err, "VPN is not started", errcap);
        return PF_E_NET;
    }
    pf_logf("vpn TCP: resolved %s:%d", host, port);
    pf_logf("vpn TCP: allocating PCB");
    idx = conn_alloc();
    if (idx < 0) {
        if (err) pf_strlcpy(err, "VPN has no free connections", errcap);
        return PF_E_BUSY;
    }
    c = &g_conns[idx];
    conn_reset(c);
    c->used = 1;
    c->pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (!c->pcb) {
        c->used = 0;
        if (err) pf_strlcpy(err, "VPN out of TCP memory", errcap);
        return PF_E_MEM;
    }
    pf_logf("vpn TCP: PCB allocated");
    tcp_arg(c->pcb, c);
    tcp_err(c->pcb, conn_err_cb);
    tcp_recv(c->pcb, conn_recv_cb);
    pf_logf("vpn TCP: calling tcp_connect");
    r = tcp_connect(c->pcb, &ip, (u16_t)port, conn_connected_cb);
    pf_logf("vpn TCP: tcp_connect returned %d", (int)r);
    if (r != ERR_OK) {
        conn_abort(c);
        if (err) snprintf(err, errcap, "VPN TCP connect failed (%d)", (int)r);
        return PF_E_NET;
    }
    pf_logf("vpn TCP: connecting to %s:%d", host, port);
    start = port_now_ms();
    while (!c->connected && !c->failed) {
        vpn_service();
        if (c->connected) break;
        if (c->failed) break;
        if ((uint32_t)(port_now_ms() - start) >= (uint32_t)timeout_ms) {
            conn_abort(c);
            if (err) pf_strlcpy(err, "VPN TCP connect timed out", errcap);
            pf_logf("vpn TCP: connect timed out");
            return PF_E_TIMEOUT;
        }
        pf_net_vpn_unlock();
        port_sleep_ms(2);
        port_wait_hook();
        pf_net_vpn_lock();
        /* A stop/restart by the pump tears the connection slot down. */
        if (!c->used || !c->pcb) {
            if (err) pf_strlcpy(err, "VPN is restarting", errcap);
            return PF_E_NET;
        }
    }
    if (c->failed) {
        char msg[sizeof(c->err)];
        pf_strlcpy(msg, c->err[0] ? c->err : "VPN TCP error", sizeof(msg));
        conn_abort(c);
        if (err) pf_strlcpy(err, msg, errcap);
        return PF_E_NET;
    }
    return idx;
}

int vpn_tcp_send(int idx, const void *buf, size_t len, int timeout_ms)
{
    VpnConn *c;
    const uint8_t *p = (const uint8_t *)buf;
    size_t done = 0;
    uint32_t start = port_now_ms();
    uint32_t down_since = 0, link_check = start;
    if (idx < 0 || idx >= VPN_MAX_CONN || !g_conns[idx].used) return PF_E_ARG;
    c = &g_conns[idx];
    while (done < len) {
        u16_t space;
        err_t r;
        size_t chunk;
        if (c->failed || !c->pcb) return PF_E_NET;
        space = tcp_sndbuf(c->pcb);
        if (space == 0) {
            vpn_service();
            if ((uint32_t)(port_now_ms() - start) >= (uint32_t)timeout_ms)
                return PF_E_TIMEOUT;
            if (vpn_wait_link_lost(&down_since, &link_check)) return PF_E_NET;
            pf_net_vpn_unlock();
            port_sleep_ms(2);
            port_wait_hook();
            pf_net_vpn_lock();
            if (!c->used || c->failed || !c->pcb) return PF_E_NET;
            continue;
        }
        chunk = len - done < space ? len - done : space;
        r = tcp_write(c->pcb, p + done, (u16_t)chunk, TCP_WRITE_FLAG_COPY);
        if (r == ERR_OK) {
            tcp_output(c->pcb);
            done += chunk;
            continue;
        }
        if (r == ERR_MEM) {
            vpn_service();
            if ((uint32_t)(port_now_ms() - start) >= (uint32_t)timeout_ms)
                return PF_E_TIMEOUT;
            if (vpn_wait_link_lost(&down_since, &link_check)) return PF_E_NET;
            pf_net_vpn_unlock();
            port_sleep_ms(2);
            port_wait_hook();
            pf_net_vpn_lock();
            if (!c->used || c->failed || !c->pcb) return PF_E_NET;
            continue;
        }
        return PF_E_NET;
    }
    return (int)done;
}

int vpn_tcp_recv(int idx, void *buf, size_t len, int timeout_ms)
{
    VpnConn *c;
    uint32_t start = port_now_ms();
    uint32_t down_since = 0, link_check = start;
    if (idx < 0 || idx >= VPN_MAX_CONN || !g_conns[idx].used) return PF_E_ARG;
    c = &g_conns[idx];
    for (;;) {
        if (c->rxq_count > 0) {
            struct pbuf *p = c->rxq[c->rxq_head];
            size_t avail = p->tot_len - c->rx_off;
            size_t n = len < avail ? len : avail;
            pbuf_copy_partial(p, buf, (u16_t)n, (u16_t)c->rx_off);
            c->rx_off += n;
            if (c->pcb) tcp_recved(c->pcb, (u16_t)n);
            if (c->rx_off >= p->tot_len) {
                pbuf_free(p);
                c->rxq_head = (c->rxq_head + 1) % VPN_RXQ_MAX;
                c->rxq_count--;
                c->rx_off = 0;
            }
            return (int)n;
        }
        if (c->failed) return PF_E_NET;
        if (c->closed) return 0;
        vpn_service();
        if (c->rxq_count > 0 || c->closed || c->failed) continue;
        if ((uint32_t)(port_now_ms() - start) >= (uint32_t)timeout_ms)
            return PF_E_TIMEOUT;
        if (vpn_wait_link_lost(&down_since, &link_check)) return PF_E_NET;
        pf_net_vpn_unlock();
        port_sleep_ms(2);
        port_wait_hook();
        pf_net_vpn_lock();
        /* Re-check only that the slot was not torn down; the loop top drains
         * any data that arrived before the peer closed. */
        if (!c->used || !c->pcb) return PF_E_NET;
    }
}

void vpn_tcp_close(int idx)
{
    VpnConn *c;
    if (idx < 0 || idx >= VPN_MAX_CONN) return;
    c = &g_conns[idx];
    if (!c->used) return;
    if (c->pcb) {
        tcp_arg(c->pcb, NULL);
        tcp_recv(c->pcb, NULL);
        tcp_err(c->pcb, NULL);
        if (tcp_close(c->pcb) != ERR_OK) tcp_abort(c->pcb);
        c->pcb = NULL;
    }
    conn_clear_rx(c);
    conn_reset(c);
}
