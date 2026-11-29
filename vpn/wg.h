/* SPDX-License-Identifier: GPL-3.0-or-later */
/* WireGuard protocol engine: Noise IKpsk2, cookies, keypairs, timers. */
#ifndef VPN_WG_H
#define VPN_WG_H

#include "vpn/wg_config.h"

typedef struct WgTunnel WgTunnel;

typedef struct WgPeerStats {
    char     public_key[45];
    char     endpoint_host[WG_MAX_ENDPOINT];
    int      endpoint_port;
    int      up;
    int      handshaking;
    uint32_t handshake_ms;
    uint32_t last_recv_ms;
    uint64_t rx_bytes, tx_bytes;
    uint32_t rx_packets, tx_packets;
    uint32_t rekeys, cookies, retries, drops;
    char     allowed[96];
} WgPeerStats;

typedef struct WgStats {
    int      up;
    uint64_t rx_bytes, tx_bytes;
    uint32_t rx_packets, tx_packets;
    uint32_t handshake_ms, last_recv_ms;
    uint32_t tx_counter, rx_counter;
    int      endpoint_port;
    char     endpoint_host[WG_MAX_ENDPOINT];
    char     address[32];
    char     dns[64];
    int      mtu;

    int      peer_count;
    WgPeerStats peers[WG_MAX_PEERS];
    uint32_t rekeys, cookies, attempts;
    uint32_t drops_queue, drops_replay, drops_decrypt, drops_allowed,
             drops_malformed;
    int      socket_reopens;
} WgStats;

/* Pick the next TAI64N timestamp (seconds only) for a handshake initiation.
 * The server drops initiations whose timestamp is not greater than the last
 * one it accepted for the peer, so the result is always greater than `last`.
 * A non-zero `probe_sec` also jumps that far ahead, which repairs a persisted
 * state that fell behind the server after an unclean exit. */
uint64_t wg_next_timestamp(uint64_t last, uint64_t wall, uint64_t probe_sec);

WgTunnel *wg_open(const WgConfig *cfg, char *err, size_t errcap);
void      wg_close(WgTunnel *t);
/* Opens UDP, resolves endpoints if needed, and runs the handshake for peers
 * that need keys.  Called from the worker after Wi-Fi is up. */
int       wg_handshake(WgTunnel *t, int timeout_ms);
void      wg_cancel(WgTunnel *t);
/* 1 = decrypted IP packet, 0 = timeout/no packet, <0 = tunnel error. */
int       wg_poll(WgTunnel *t, uint8_t *ip_out, size_t cap, size_t *ip_len,
                  int timeout_ms);
void      wg_tick(WgTunnel *t);
int       wg_send_ip(WgTunnel *t, const void *packet, size_t len);
/* Reopen the outer UDP socket after a Wi-Fi reconnect. */
void      wg_reopen(WgTunnel *t);
int       wg_is_up(const WgTunnel *t);
const char *wg_state(const WgTunnel *t);
const char *wg_error(const WgTunnel *t);
void      wg_get_stats(const WgTunnel *t, WgStats *out);

#endif
