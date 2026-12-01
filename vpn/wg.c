/* SPDX-License-Identifier: GPL-3.0-or-later */
/* WireGuard protocol engine.
 *
 * This is a complete initiator/responder engine for the WireGuard protocol:
 * Noise IKpsk2, PSK, cookie replies (MAC2), keypair rotation, a 2048-bit
 * replay window, transport padding, allowed-IP ingress filtering, persistent
 * keepalive and the protocol timer state machine.  lwIP and the PSP socket
 * layer live above/below it; this file has no platform headers.
 */
#include "vpn/wg.h"
#include "vpn/wg_crypto.h"
#include "base/log.h"
#include "base/mem.h"
#include "port/port.h"

#include <stdio.h>
#include <string.h>

#define WG_CONSTRUCTION "Noise_IKpsk2_25519_ChaChaPoly_BLAKE2s"
#define WG_IDENTIFIER   "WireGuard v1 zx2c4 Jason@zx2c4.com"
#define WG_MAC1_LABEL   "mac1----"
#define WG_COOKIE_LABEL "cookie--"

#define WG_INIT_LEN     148
#define WG_RESP_LEN     92
#define WG_COOKIE_LEN   64
#define WG_DATA_HDR     16
#define WG_TAG_LEN      16
#define WG_MAX_PACKET   1600
#define WG_PAD          16
#define WG_QUEUE_DEPTH  4

#define WG_REKEY_AFTER_MS      120000u
#define WG_REKEY_ATTEMPT_MS     90000u
#define WG_REKEY_TIMEOUT_MS      5000u
#define WG_REKEY_JITTER_MS        334u
#define WG_KEEPALIVE_MS         10000u
#define WG_REJECT_AFTER_MS     180000u
#define WG_COOKIE_MS           120000u
#define WG_SESSION_ZERO_MS     540000u
#define WG_RETRY_BACKOFF_MS     30000u
/* The server rejects an initiation unless its TAI64N timestamp is strictly
 * greater than the last one it accepted for the peer.  The persisted value is
 * therefore a *ceiling*: every timestamp we send must be below it, and it is
 * written before the packet goes out.  Reserving a few minutes at a time
 * keeps the Memory Stick writes rare while still guaranteeing that a battery
 * pull or a forced exit cannot replay a timestamp.  WireGuard accepts future
 * timestamps, so a restart may begin up to this far ahead. */
#define WG_TS_RESERVE_SEC       300ULL
#define WG_TS_VALID_MIN         1600000000ULL

static uint64_t ts_probe_sec(int tries)
{
    /* A failed initiation can still mean the persisted ceiling is behind the
     * server (a lost/corrupt write, or state from an older client).  Step
     * forward on retries; WireGuard only requires an increase. */
    if (tries <= 0) return 0;
    if (tries >= 6) return 24ULL * 3600ULL;
    return 3600ULL << (tries - 1);   /* 1h, 2h, 4h, 8h, 16h, then 24h */
}
#define WG_REKEY_AFTER_MESSAGES (1ULL << 60)
#define WG_REJECT_AFTER_MESSAGES (0xFFFFFFFFFFFFFFFFULL - (1ULL << 13))

#define WG_REPLAY_WORDS 64          /* 2048 bits */
#define WG_REPLAY_BITS  (WG_REPLAY_WORDS * 32)

typedef struct WgKeypair {
    int      valid;
    int      initiator;
    uint32_t local_index;
    uint32_t remote_index;
    uint8_t  send_key[32];
    uint8_t  recv_key[32];
    uint64_t send_counter;
    uint64_t recv_max;
    uint32_t recv_bits[WG_REPLAY_WORDS];
    int      recv_any;
    uint32_t created_ms;
} WgKeypair;

typedef struct WgQueued {
    uint16_t len;
    uint8_t  data[WG_MAX_PACKET];
} WgQueued;

typedef struct WgPeer {
    const WgPeerConfig *cfg;

    uint32_t endpoint_addr;
    int      endpoint_port;
    int      resolved;
    uint32_t resolved_ms;

    uint8_t  ss[32];            /* static-static DH, precomputed */

    int      hs_pending;
    int      hs_attempts;
    int      hs_ts_tries;       /* initiations since the last success */
    int      hs_want;
    uint32_t hs_local_index;
    uint32_t hs_last_ms;
    uint32_t hs_retry_at;
    uint8_t  hs_hash[32];
    uint8_t  hs_chain[32];
    uint8_t  hs_eph_priv[32];

    uint8_t  cookie[WG_TAG_LEN];
    uint32_t cookie_ms;
    int      cookie_valid;
    uint8_t  last_mac1[WG_TAG_LEN];
    int      have_mac1;

    WgKeypair prev;
    WgKeypair cur;
    WgKeypair next;

    uint32_t last_handshake_ms;
    uint32_t last_recv_ms;
    uint32_t last_send_ms;
    uint32_t last_keepalive_ms;

    WgQueued queue[WG_QUEUE_DEPTH];
    int      queue_head;
    int      queue_count;

    uint32_t rekeys;
    uint32_t cookies;
    uint32_t retries;
    uint32_t drops;
    uint64_t rx_bytes;
    uint64_t tx_bytes;
    uint32_t rx_packets;
    uint32_t tx_packets;
} WgPeer;

struct WgTunnel {
    WgConfig cfg;
    WgPeer peers[WG_MAX_PEERS];
    int udp_fd;
    int cancelled;
    uint64_t last_timestamp;
    uint32_t last_tick_ms;
    uint32_t last_error_ms;
    int socket_reopens;

    uint32_t drops_queue;
    uint32_t drops_replay;
    uint32_t drops_decrypt;
    uint32_t drops_allowed;
    uint32_t drops_malformed;

    char state[24];
    char error[160];
};

/* --------------------------------------------------------------- helpers */
static uint64_t g_ts_ceil;   /* persisted: every sent timestamp is below this */
static uint64_t g_ts_last;   /* last timestamp used in this process */
static int g_ts_loaded;
static int g_ts_slot;

static uint64_t ts_read_slot(const char *path)
{
    char buf[96];
    size_t len = 0;
    unsigned long long v = 0;
    if (port_fs_read_file(path, buf, sizeof(buf) - 1, &len) != PF_OK) return 0;
    buf[len] = 0;
    if (sscanf(buf, "v1 %llu", &v) == 1 && v > 1600000000ULL)
        return (uint64_t)v;
    return 0;
}

static void ts_load(void)
{
    char path[320];
    uint64_t a, b;
    if (g_ts_loaded) return;
    g_ts_loaded = 1;
    snprintf(path, sizeof(path), "%s/vpn.state.a", port_data_dir());
    a = ts_read_slot(path);
    snprintf(path, sizeof(path), "%s/vpn.state.b", port_data_dir());
    b = ts_read_slot(path);
    if (a || b) {
        g_ts_ceil = a > b ? a : b;
        g_ts_slot = a > b ? 1 : 0;
        return;
    }
    /* Migrate the first implementation's single file. */
    snprintf(path, sizeof(path), "%s/vpn.state", port_data_dir());
    g_ts_ceil = ts_read_slot(path);
}

static int ts_save(void)
{
    char path[320];
    char buf[64];
    int n;
    if (!g_ts_ceil) return 0;
    g_ts_slot ^= 1;
    snprintf(path, sizeof(path), "%s/vpn.state.%c", port_data_dir(),
             g_ts_slot ? 'a' : 'b');
    n = snprintf(buf, sizeof(buf), "v1 %llu\n", (unsigned long long)g_ts_ceil);
    return port_fs_write_file_atomic(path, buf, (size_t)n) == PF_OK ? 0 : -1;
}

static uint32_t get32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void put32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static uint64_t get64le(const uint8_t *p)
{
    uint64_t v = 0;
    int i;
    for (i = 7; i >= 0; i--) v = (v << 8) | p[i];
    return v;
}

static void put64le(uint8_t *p, uint64_t v)
{
    int i;
    for (i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (i * 8));
}

static void put64be(uint8_t *p, uint64_t v)
{
    int i;
    for (i = 0; i < 8; i++) p[i] = (uint8_t)(v >> ((7 - i) * 8));
}

static void set_error(WgTunnel *t, const char *msg)
{
    if (!t || !msg) return;
    pf_strlcpy(t->error, msg, sizeof(t->error));
    t->last_error_ms = port_now_ms();
    pf_logf("wg: %s", msg);
}

static int elapsed(uint32_t now, uint32_t then, uint32_t ms)
{
    return (uint32_t)(now - then) >= ms;
}

static int aged(uint32_t now, uint32_t then, uint32_t ms)
{
    return then != 0 && elapsed(now, then, ms);
}

/* Signed comparison for absolute deadlines.  elapsed(now, deadline, 0) is
 * always true because a deadline in the future underflows; this is not. */
static int due(uint32_t now, uint32_t deadline)
{
    return (int32_t)(now - deadline) >= 0;
}

static void wipe_keypair(WgKeypair *k)
{
    if (!k) return;
    wg_wipe(k, sizeof(*k));
    k->valid = 0;
}

static void clear_peer_keys(WgPeer *p)
{
    wipe_keypair(&p->prev);
    wipe_keypair(&p->cur);
    wipe_keypair(&p->next);
    p->last_handshake_ms = 0;
    p->last_recv_ms = 0;
    p->last_send_ms = 0;
}

static uint32_t now_ms(void)
{
    return port_now_ms();
}

uint64_t wg_next_timestamp(uint64_t last, uint64_t wall, uint64_t probe_sec)
{
    uint64_t sec = wall >= WG_TS_VALID_MIN ? wall : 0;
    if (last && sec <= last) sec = last + 1;
    if (!sec) sec = 1;
    if (probe_sec) {
        uint64_t base = last > sec ? last : sec;
        if (base + probe_sec > sec) sec = base + probe_sec;
    }
    return sec;
}

static uint64_t make_timestamp(WgTunnel *t, uint8_t out[12],
                               uint64_t probe_sec)
{
    uint64_t wall = port_wall_seconds();
    uint64_t last, sec;
    uint32_t nsec = (port_now_us() % 1000000u) * 1000u;
    int first = t->last_timestamp == 0;
    ts_load();
    /* g_ts_ceil is a persisted reservation, not the last value sent.  On the
     * first handshake of a process start above it so the server can never see
     * a replay; within a process keep using the real last value so a tunnel
     * restart does not drift. */
    last = g_ts_last > t->last_timestamp ? g_ts_last : t->last_timestamp;
    if (!last) last = g_ts_ceil;
    sec = wg_next_timestamp(last, wall, probe_sec);
    if (first)
        pf_logf("diag: ts seed wall=%llu last=%llu ceil=%llu probe=%llu -> %llu",
                (unsigned long long)wall, (unsigned long long)last,
                (unsigned long long)g_ts_ceil, (unsigned long long)probe_sec,
                (unsigned long long)sec);
    g_ts_last = sec;
    t->last_timestamp = sec;
    /* Reserve the next block *before* sending, so a battery pull or forced
     * exit leaves a ceiling above every timestamp that may have gone out. */
    if (!g_ts_ceil || sec + 1 >= g_ts_ceil) {
        g_ts_ceil = sec + WG_TS_RESERVE_SEC;
        if (ts_save() != 0)
            pf_logf("wg: timestamp %llu was not persisted",
                    (unsigned long long)sec);
    }
    put64be(out, sec + 0x400000000000000aULL);
    out[8] = (uint8_t)(nsec >> 24);
    out[9] = (uint8_t)(nsec >> 16);
    out[10] = (uint8_t)(nsec >> 8);
    out[11] = (uint8_t)nsec;
    return sec;
}

static int index_used(WgTunnel *t, uint32_t idx)
{
    int i;
    if (!idx) return 1;
    for (i = 0; i < t->cfg.peer_count; i++) {
        WgPeer *p = &t->peers[i];
        if (p->hs_local_index == idx) return 1;
        if (p->cur.valid && p->cur.local_index == idx) return 1;
        if (p->prev.valid && p->prev.local_index == idx) return 1;
        if (p->next.valid && p->next.local_index == idx) return 1;
    }
    return 0;
}

static uint32_t new_index(WgTunnel *t)
{
    uint32_t idx = 0;
    int tries;
    for (tries = 0; tries < 32; tries++) {
        wg_random_bytes(&idx, sizeof(idx));
        idx &= 0x7FFFFFFFu;
        if (!index_used(t, idx)) return idx;
    }
    do { idx++; } while (!idx || index_used(t, idx));
    return idx;
}

static int peer_up(const WgPeer *p)
{
    uint32_t now = now_ms();
    return p->cur.valid && !aged(now, p->cur.created_ms, WG_REJECT_AFTER_MS) &&
           p->cur.send_counter < WG_REJECT_AFTER_MESSAGES;
}

static int peer_key_usable(const WgPeer *p)
{
    uint32_t now = now_ms();
    return p->cur.valid && !aged(now, p->cur.created_ms, WG_REJECT_AFTER_MS) &&
           p->cur.send_counter < WG_REJECT_AFTER_MESSAGES;
}

static int send_transport(WgTunnel *t, WgPeer *p, WgKeypair *kp,
                          const uint8_t *packet, size_t len);
static void flush_queue(WgTunnel *t, WgPeer *p);

/* -------------------------------------------------------------- replay */
static int replay_check(const WgKeypair *k, uint64_t counter)
{
    uint64_t diff;
    if (!k->recv_any) return 1;
    if (counter > k->recv_max) return 1;
    diff = k->recv_max - counter;
    if (diff >= WG_REPLAY_BITS) return 0;
    return !(k->recv_bits[diff / 32] & (1u << (diff % 32)));
}

static void replay_commit(WgKeypair *k, uint64_t counter)
{
    uint64_t diff;
    int i;
    if (!k->recv_any) {
        k->recv_any = 1;
        k->recv_max = counter;
        memset(k->recv_bits, 0, sizeof(k->recv_bits));
        k->recv_bits[0] = 1;
        return;
    }
    if (counter > k->recv_max) {
        diff = counter - k->recv_max;
        if (diff >= WG_REPLAY_BITS) {
            memset(k->recv_bits, 0, sizeof(k->recv_bits));
        } else {
            uint32_t words = (uint32_t)(diff / 32);
            uint32_t bits = (uint32_t)(diff % 32);
            if (words) {
                for (i = WG_REPLAY_WORDS - 1; i >= (int)words; i--)
                    k->recv_bits[i] = k->recv_bits[i - words];
                for (i = 0; i < (int)words; i++) k->recv_bits[i] = 0;
            }
            if (bits) {
                for (i = WG_REPLAY_WORDS - 1; i > 0; i--)
                    k->recv_bits[i] = (k->recv_bits[i] << bits) |
                                     (k->recv_bits[i - 1] >> (32 - bits));
                k->recv_bits[0] <<= bits;
            }
        }
        k->recv_max = counter;
        k->recv_bits[0] |= 1;
    } else {
        diff = k->recv_max - counter;
        if (diff < WG_REPLAY_BITS)
            k->recv_bits[diff / 32] |= (1u << (diff % 32));
    }
}

/* --------------------------------------------------------------- socket */
static int ensure_socket(WgTunnel *t)
{
    char err[120];
    if (!t) return PF_E_ARG;
    if (t->udp_fd >= 0) return PF_OK;
    err[0] = 0;
    t->udp_fd = port_udp_open(err, sizeof(err));
    if (t->udp_fd < 0) {
        set_error(t, err[0] ? err : "VPN could not open the UDP socket");
        return PF_E_NET;
    }
    return PF_OK;
}

static int resolve_peer(WgTunnel *t, WgPeer *p)
{
    char err[120];
    uint32_t addr = 0;
    if (!p || !p->cfg || !p->cfg->have_endpoint) return PF_E_ARG;
    if (p->resolved) return PF_OK;
    if (p->cfg->endpoint_host[0] == '[' ||
        strchr(p->cfg->endpoint_host, ':')) {
        set_error(t, "IPv6 WireGuard endpoints are not supported by the PSP");
        return PF_E_UNSUPPORTED;
    }
    err[0] = 0;
    if (port_udp_resolve(p->cfg->endpoint_host, &addr, err, sizeof(err)) != PF_OK) {
        set_error(t, err[0] ? err : "VPN endpoint resolution failed");
        return PF_E_NET;
    }
    p->endpoint_addr = addr;
    p->endpoint_port = p->cfg->endpoint_port;
    p->resolved = 1;
    p->resolved_ms = now_ms();
    pf_logf("wg: peer %d endpoint %s:%d", (int)(p - t->peers) + 1,
            p->cfg->endpoint_host, p->cfg->endpoint_port);
    return PF_OK;
}

static int send_packet(WgTunnel *t, WgPeer *p, const uint8_t *packet, size_t len)
{
    int r;
    if (!t || t->udp_fd < 0) return PF_E_NET;
    r = port_udp_sendto(t->udp_fd, p->endpoint_addr, p->endpoint_port,
                        packet, len, 1000);
    if (r < 0) {
        set_error(t, "VPN UDP send failed");
        return PF_E_NET;
    }
    return PF_OK;
}

/* -------------------------------------------------------------- handshake */
static int send_initiation(WgTunnel *t, WgPeer *p)
{
    uint8_t msg[WG_INIT_LEN];
    uint8_t eph_pub[32];
    uint8_t h[32], c[32], dh[32], key[32], ck[32];
    uint8_t ts[12], mac_key[32], mac[16];
    uint32_t idx;
    uint32_t now = now_ms();
    uint64_t ts_sec, probe = p ? ts_probe_sec(p->hs_ts_tries) : 0;

    if (!t || !p || !p->cfg) return PF_E_ARG;
    if (!p->hs_pending && p->hs_retry_at && due(now, p->hs_retry_at))
        p->hs_attempts = 0;
    if (ensure_socket(t) != PF_OK) {
        p->hs_retry_at = now + WG_RETRY_BACKOFF_MS;
        return PF_E_NET;
    }
    if (resolve_peer(t, p) != PF_OK) {
        p->hs_retry_at = now + WG_RETRY_BACKOFF_MS;
        return PF_E_NET;
    }
    if (!p->hs_pending && p->hs_retry_at && !due(now, p->hs_retry_at))
        return PF_E_TIMEOUT;

    wg_random_bytes(p->hs_eph_priv, 32);
    wg_x25519_public(eph_pub, p->hs_eph_priv);
    idx = new_index(t);
    p->hs_local_index = idx;

    wg_hash(h, WG_CONSTRUCTION, strlen(WG_CONSTRUCTION));
    memcpy(c, h, 32);
    wg_hash2(h, h, 32, WG_IDENTIFIER, strlen(WG_IDENTIFIER));
    wg_hash2(h, h, 32, p->cfg->public_key, 32);
    wg_hash2(h, h, 32, eph_pub, 32);
    wg_kdf1(c, c, eph_pub, 32);

    if (!wg_x25519(dh, p->hs_eph_priv, p->cfg->public_key)) {
        set_error(t, "Invalid peer public key");
        return PF_E_PARSE;
    }
    memcpy(ck, c, 32);
    wg_kdf2(c, key, ck, dh, 32);

    memset(msg, 0, sizeof(msg));
    put32le(msg, 1);
    put32le(msg + 4, idx);
    memcpy(msg + 8, eph_pub, 32);
    wg_aead_encrypt(msg + 40, msg + 72, key, 0, h, 32, t->cfg.local_public, 32);
    wg_hash2(h, h, 32, msg + 40, 48);

    if (!wg_x25519(dh, t->cfg.private_key, p->cfg->public_key)) {
        set_error(t, "Invalid peer public key");
        return PF_E_PARSE;
    }
    memcpy(ck, c, 32);
    wg_kdf2(c, key, ck, dh, 32);
    make_timestamp(t, ts, probe);
    ts_sec = t->last_timestamp;
    wg_aead_encrypt(msg + 88, msg + 100, key, 0, h, 32, ts, 12);
    wg_hash2(h, h, 32, msg + 88, 28);

    wg_hash2(mac_key, WG_MAC1_LABEL, 8, p->cfg->public_key, 32);
    wg_mac(mac, mac_key, 32, msg, 116);
    memcpy(msg + 116, mac, 16);
    memcpy(p->last_mac1, mac, 16);
    p->have_mac1 = 1;
    if (p->cookie_valid && !aged(now, p->cookie_ms, WG_COOKIE_MS)) {
        wg_mac(mac, p->cookie, 16, msg, 132);
        memcpy(msg + 132, mac, 16);
    } else {
        p->cookie_valid = 0;
    }

    memcpy(p->hs_hash, h, 32);
    memcpy(p->hs_chain, c, 32);
    p->hs_pending = 1;
    p->hs_attempts++;
    p->hs_ts_tries++;
    p->hs_want = 1;
    p->hs_last_ms = now;
    p->retries++;
    t->state[0] = 0;
    pf_logf("wg: initiation peer %d -> %s:%d (attempt %d, ts %llu%s)",
            (int)(p - t->peers) + 1, p->cfg->endpoint_host,
            p->cfg->endpoint_port, p->hs_attempts,
            (unsigned long long)ts_sec, probe ? " probe" : "");
    if (send_packet(t, p, msg, sizeof(msg)) != PF_OK) {
        p->hs_pending = 0;
        return PF_E_NET;
    }
    return PF_OK;
}

static int process_response(WgTunnel *t, WgPeer *p, const uint8_t *msg,
                            size_t len)
{
    uint8_t h[32], c[32], k[32], dh[32], key[32], zero_psk[32], ck[32];
    uint8_t eph_r[32], mac_key[32], mac[16], zero[16];
    uint8_t tau[32], next_c[32], send[32], recv[32];
    WgKeypair kp;
    uint32_t now = now_ms();

    if (len != WG_RESP_LEN || get32le(msg) != 2) return 0;
    if (!p->hs_pending || get32le(msg + 8) != p->hs_local_index) return 0;
    wg_hash2(mac_key, WG_MAC1_LABEL, 8, t->cfg.local_public, 32);
    wg_mac(mac, mac_key, 32, msg, 60);
    if (!wg_verify16(mac, msg + 60)) {
        set_error(t, "VPN handshake MAC mismatch");
        return -1;
    }
    memcpy(eph_r, msg + 12, 32);
    wg_hash2(h, p->hs_hash, 32, eph_r, 32);
    memcpy(c, p->hs_chain, 32);
    wg_kdf1(c, c, eph_r, 32);

    if (!wg_x25519(dh, p->hs_eph_priv, eph_r)) return 0;
    memcpy(ck, c, 32);
    wg_kdf2(c, key, ck, dh, 32);
    if (!wg_x25519(dh, t->cfg.private_key, eph_r)) return 0;
    memcpy(ck, c, 32);
    wg_kdf2(c, key, ck, dh, 32);

    memset(zero_psk, 0, sizeof(zero_psk));
    wg_kdf3(next_c, tau, k, c,
            p->cfg->has_psk ? p->cfg->psk : zero_psk, 32);
    wg_hash2(h, h, 32, tau, 32);
    memset(zero, 0, sizeof(zero));
    if (!wg_aead_decrypt(zero, msg + 44, k, 0, h, 32, zero, 0)) {
        set_error(t, "VPN handshake decrypt failed");
        return -1;
    }
    wg_hash2(h, h, 32, msg + 44, 16);
    wg_kdf2(send, recv, next_c, NULL, 0);

    memset(&kp, 0, sizeof(kp));
    kp.valid = 1;
    kp.initiator = 1;
    kp.local_index = p->hs_local_index;
    kp.remote_index = get32le(msg + 4);
    memcpy(kp.send_key, send, 32);
    memcpy(kp.recv_key, recv, 32);
    kp.created_ms = now;
    if (p->cur.valid) {
        wipe_keypair(&p->prev);
        p->prev = p->cur;
    }
    wipe_keypair(&p->next);
    p->cur = kp;
    p->last_handshake_ms = now;
    p->hs_pending = 0;
    p->hs_attempts = 0;
    p->hs_ts_tries = 0;
    p->hs_want = 0;
    p->hs_retry_at = 0;
    p->rekeys++;
    t->error[0] = 0;
    pf_logf("wg: handshake complete peer %d, index %08x",
            (int)(p - t->peers) + 1, kp.remote_index);
    {
        uint8_t z = 0;
        send_transport(t, p, &p->cur, &z, 0);
        flush_queue(t, p);
    }
    return 1;
}

static int process_cookie(WgTunnel *t, const uint8_t *msg, size_t len,
                          uint32_t from_addr, int from_port)
{
    uint8_t cookie[16], key[32], nonce[24];
    int i;
    WgPeer *p = NULL;
    uint32_t idx;
    if (len != WG_COOKIE_LEN || get32le(msg) != 3) return 0;
    idx = get32le(msg + 4);
    for (i = 0; i < t->cfg.peer_count; i++) {
        WgPeer *q = &t->peers[i];
        if (q->hs_local_index == idx ||
            (q->cur.valid && q->cur.local_index == idx) ||
            (q->prev.valid && q->prev.local_index == idx) ||
            (q->next.valid && q->next.local_index == idx)) {
            p = q;
            break;
        }
    }
    if (!p || !p->have_mac1) return 0;
    wg_hash2(key, WG_COOKIE_LABEL, 8, p->cfg->public_key, 32);
    memcpy(nonce, msg + 8, 24);
    if (!wg_xaead_decrypt(cookie, msg + 48, key, nonce, p->last_mac1, 16,
                          msg + 32, 16)) {
        t->drops_decrypt++;
        return 0;
    }
    memcpy(p->cookie, cookie, 16);
    p->cookie_ms = now_ms();
    p->cookie_valid = 1;
    p->cookies++;
    (void)from_addr; (void)from_port;
    pf_logf("wg: cookie reply peer %d", (int)(p - t->peers) + 1);
    if (p->hs_pending) {
        p->hs_pending = 0;
        p->hs_attempts = 0;
        send_initiation(t, p);
    }
    return 0;
}

/* --------------------------------------------------------------- transport */
static int send_transport(WgTunnel *t, WgPeer *p, WgKeypair *kp,
                          const uint8_t *packet, size_t len)
{
    uint8_t pkt[WG_MAX_PACKET];
    uint8_t plain[WG_MAX_PACKET];
    uint8_t tag[16];
    size_t plen = len;
    size_t pad;
    if (!t || !p || !kp || !kp->valid) return PF_E_NET;
    if (len > WG_MAX_PACKET - WG_DATA_HDR - WG_TAG_LEN) return PF_E_ARG;
    if (len) memcpy(plain, packet, len);
    pad = (WG_PAD - (plen % WG_PAD)) % WG_PAD;
    if (len || pad) memset(plain + plen, 0, pad);
    plen += pad;
    put32le(pkt, 4);
    put32le(pkt + 4, kp->remote_index);
    put64le(pkt + 8, kp->send_counter);
    wg_aead_encrypt(pkt + WG_DATA_HDR, tag, kp->send_key, kp->send_counter,
                    NULL, 0, plain, plen);
    memcpy(pkt + WG_DATA_HDR + plen, tag, 16);
    kp->send_counter++;
    p->last_send_ms = now_ms();
    p->last_keepalive_ms = p->last_send_ms;
    if (send_packet(t, p, pkt, WG_DATA_HDR + plen + 16) != PF_OK)
        return PF_E_NET;
    p->tx_bytes += len;
    p->tx_packets++;
    if (kp->initiator && elapsed(now_ms(), kp->created_ms, WG_REKEY_AFTER_MS) &&
        !p->hs_pending) {
        send_initiation(t, p);
    }
    return PF_OK;
}

static WgPeer *peer_for_dest(WgTunnel *t, const uint8_t *packet, size_t len)
{
    int i;
    if (!t || !packet || len < 20) return NULL;
    if ((packet[0] >> 4) == 4) {
        i = wg_config_route_peer(&t->cfg, packet + 16, 4);
    } else if ((packet[0] >> 4) == 6 && len >= 40) {
        i = wg_config_route_peer(&t->cfg, packet + 24, 6);
    } else {
        return NULL;
    }
    return i >= 0 ? &t->peers[i] : NULL;
}

static int ingress_allowed(const WgPeer *p, const uint8_t *packet, size_t len)
{
    const WgIp *a;
    int i;
    if (!p || !packet || len < 20) return 0;
    if ((packet[0] >> 4) == 4) {
        if (len < 20) return 0;
        for (i = 0; i < p->cfg->allowed_count; i++) {
            a = &p->cfg->allowed[i];
            if (a->family == 4 && wg_ip_contains(a, packet + 12, 4)) return 1;
        }
    } else if ((packet[0] >> 4) == 6) {
        if (len < 40) return 0;
        for (i = 0; i < p->cfg->allowed_count; i++) {
            a = &p->cfg->allowed[i];
            if (a->family == 6 && wg_ip_contains(a, packet + 8, 6)) return 1;
        }
    }
    return 0;
}

static int stage_packet(WgPeer *p, const uint8_t *packet, size_t len)
{
    WgQueued *q;
    int idx;
    if (!p || !packet || len > WG_MAX_PACKET) return PF_E_ARG;
    if (p->queue_count >= WG_QUEUE_DEPTH) {
        p->queue_head = (p->queue_head + 1) % WG_QUEUE_DEPTH;
        p->queue_count--;
        p->drops++;
    }
    idx = (p->queue_head + p->queue_count) % WG_QUEUE_DEPTH;
    q = &p->queue[idx];
    q->len = (uint16_t)len;
    memcpy(q->data, packet, len);
    p->queue_count++;
    return PF_OK;
}

static void flush_queue(WgTunnel *t, WgPeer *p)
{
    while (p->queue_count > 0 && peer_key_usable(p)) {
        WgQueued *q = &p->queue[p->queue_head];
        if (send_transport(t, p, &p->cur, q->data, q->len) != PF_OK)
            break;
        p->queue_head = (p->queue_head + 1) % WG_QUEUE_DEPTH;
        p->queue_count--;
    }
}

int wg_send_ip(WgTunnel *t, const void *packet, size_t len)
{
    WgPeer *p;
    uint32_t now;
    if (!t) return PF_E_ARG;
    if (!len) {
        int i;
        for (i = 0; i < t->cfg.peer_count; i++) {
            if (peer_key_usable(&t->peers[i])) {
                uint8_t z = 0;
                return send_transport(t, &t->peers[i], &t->peers[i].cur, &z, 0);
            }
        }
        return PF_E_NET;
    }
    p = peer_for_dest(t, (const uint8_t *)packet, len);
    if (!p) {
        t->drops_allowed++;
        return PF_E_ARG;
    }
    now = now_ms();
    if (!peer_key_usable(p)) {
        if (p->cur.valid && aged(now, p->cur.created_ms, WG_REJECT_AFTER_MS))
            clear_peer_keys(p);
        stage_packet(p, (const uint8_t *)packet, len);
        p->hs_want = 1;
        if (!p->hs_pending &&
            (!p->hs_retry_at || due(now, p->hs_retry_at)))
            send_initiation(t, p);
        return PF_OK;
    }
    if (stage_packet(p, (const uint8_t *)packet, len) != PF_OK)
        t->drops_queue++;
    /* Send queued packets in order; this also handles a key that just came up. */
    flush_queue(t, p);
    return PF_OK;
}

/* --------------------------------------------------------------- receive */
static int process_data(WgTunnel *t, const uint8_t *msg, size_t len,
                        uint32_t from_addr, int from_port,
                        uint8_t *ip_out, size_t cap, size_t *ip_len)
{
    WgPeer *p = NULL;
    WgKeypair *kp = NULL;
    uint32_t idx = get32le(msg + 4);
    uint64_t counter;
    uint8_t plain[WG_MAX_PACKET];
    size_t plen, inner;
    int i;
    if (len < WG_DATA_HDR + WG_TAG_LEN) {
        t->drops_malformed++;
        return 0;
    }
    for (i = 0; i < t->cfg.peer_count && !p; i++) {
        WgPeer *q = &t->peers[i];
        if (q->cur.valid && q->cur.local_index == idx) { p = q; kp = &q->cur; }
        else if (q->prev.valid && q->prev.local_index == idx) { p = q; kp = &q->prev; }
        else if (q->next.valid && q->next.local_index == idx) { p = q; kp = &q->next; }
    }
    if (!p || !kp) return 0;
    counter = get64le(msg + 8);
    if (counter >= WG_REJECT_AFTER_MESSAGES ||
        aged(now_ms(), kp->created_ms, WG_REJECT_AFTER_MS)) {
        p->drops++;
        return 0;
    }
    if (!replay_check(kp, counter)) {
        t->drops_replay++;
        return 0;
    }
    plen = len - WG_DATA_HDR - WG_TAG_LEN;
    if (plen > sizeof(plain)) {
        t->drops_malformed++;
        return 0;
    }
    if (!wg_aead_decrypt(plain, msg + WG_DATA_HDR + plen, kp->recv_key,
                         counter, NULL, 0, msg + WG_DATA_HDR, plen)) {
        t->drops_decrypt++;
        return 0;
    }
    replay_commit(kp, counter);
    p->last_recv_ms = now_ms();
    p->endpoint_addr = from_addr;
    p->endpoint_port = from_port;
    if (plen == 0) {
        /* keepalive */
        if (kp == &p->next) {
            p->prev = p->cur;
            p->cur = p->next;
            memset(&p->next, 0, sizeof(p->next));
        }
        return 0;
    }
    if (plen < 20) {
        t->drops_malformed++;
        return 0;
    }
    if ((plain[0] >> 4) == 4) {
        inner = ((size_t)plain[2] << 8) | plain[3];
        if (inner < 20 || inner > plen) {
            t->drops_malformed++;
            return 0;
        }
    } else if ((plain[0] >> 4) == 6) {
        if (plen < 40) {
            t->drops_malformed++;
            return 0;
        }
        inner = 40 + (((size_t)plain[4] << 8) | plain[5]);
        if (inner > plen) {
            t->drops_malformed++;
            return 0;
        }
    } else {
        t->drops_malformed++;
        return 0;
    }
    if (!ingress_allowed(p, plain, inner)) {
        t->drops_allowed++;
        return 0;
    }
    if (inner > cap) return 0;
    memcpy(ip_out, plain, inner);
    if (ip_len) *ip_len = inner;
    p->rx_bytes += inner;
    p->rx_packets++;
    if (kp == &p->next) {
        p->prev = p->cur;
        p->cur = p->next;
        memset(&p->next, 0, sizeof(p->next));
    }
    return 1;
}

static int handle_packet(WgTunnel *t, const uint8_t *msg, size_t len,
                         uint32_t from_addr, int from_port,
                         uint8_t *ip_out, size_t cap, size_t *ip_len)
{
    uint32_t type;
    if (len < 4) return 0;
    type = get32le(msg);
    if (type == 1 || type == 2 || type == 3)
        pf_logf("diag: rx type=%u len=%u from=%08x:%d",
                (unsigned)type, (unsigned)len, from_addr, from_port);
    if (type == 1) {
        /* Responder role is intentionally not exposed by the PSP client:
         * unsolicited initiations would require a listening port and a
         * persistent received-timestamp store. */
        return 0;
    }
    if (type == 2) {
        int i;
        for (i = 0; i < t->cfg.peer_count; i++) {
            WgPeer *p = &t->peers[i];
            if (p->hs_pending && get32le(msg + 8) == p->hs_local_index)
                return process_response(t, p, msg, len);
        }
        pf_logf("diag: rx response index=%08x has no pending match",
                get32le(msg + 8));
        return 0;
    }
    if (type == 3) return process_cookie(t, msg, len, from_addr, from_port);
    if (type == 4) return process_data(t, msg, len, from_addr, from_port,
                                       ip_out, cap, ip_len);
    return 0;
}

int wg_poll(WgTunnel *t, uint8_t *ip_out, size_t cap, size_t *ip_len,
            int timeout_ms)
{
    uint8_t pkt[WG_MAX_PACKET];
    uint32_t from = 0;
    int from_port = 0;
    int first = 1;
    uint32_t start;
    if (ip_len) *ip_len = 0;
    if (!t || t->udp_fd < 0) return 0;
    start = now_ms();
    for (;;) {
        int r;
        int remain = first ? timeout_ms : 0;
        r = port_udp_recvfrom(t->udp_fd, pkt, sizeof(pkt), remain, &from,
                              &from_port);
        if (r == PF_E_TIMEOUT) return 0;
        if (r < 0) {
            set_error(t, "VPN UDP receive failed");
            return r;
        }
        first = 0;
        {
            int h = handle_packet(t, pkt, (size_t)r, from, from_port,
                                  ip_out, cap, ip_len);
            if (h < 0) return h;
            if (h == 1) return 1;
        }
        if (timeout_ms > 0 &&
            (uint32_t)(now_ms() - start) >= (uint32_t)timeout_ms)
            return 0;
    }
}

/* ---------------------------------------------------------------- timers */
void wg_tick(WgTunnel *t)
{
    uint32_t now;
    int i;
    if (!t) return;
    now = now_ms();
    t->last_tick_ms = now;
    for (i = 0; i < t->cfg.peer_count; i++) {
        WgPeer *p = &t->peers[i];
        if (p->hs_pending) {
            if (elapsed(now, p->hs_last_ms,
                        WG_REKEY_TIMEOUT_MS +
                        (p->retries % (WG_REKEY_JITTER_MS + 1)))) {
                if (p->hs_attempts >=
                    (int)(WG_REKEY_ATTEMPT_MS / WG_REKEY_TIMEOUT_MS)) {
                    p->hs_pending = 0;
                    p->hs_want = 1;
                    p->hs_retry_at = now + WG_RETRY_BACKOFF_MS;
                    p->resolved = 0;
                    set_error(t, "VPN handshake timed out");
                } else {
                    p->hs_pending = 0;
                    send_initiation(t, p);
                }
            }
            continue;
        }
        if (p->cur.valid) {
            uint32_t age = now - p->cur.created_ms;
            if (age >= WG_REJECT_AFTER_MS) {
                clear_peer_keys(p);
                p->hs_want = 1;
            } else {
                if (p->cfg->keepalive > 0 &&
                    elapsed(now, p->last_send_ms,
                            (uint32_t)p->cfg->keepalive * 1000u)) {
                    uint8_t z = 0;
                    send_transport(t, p, &p->cur, &z, 0);
                } else if (p->last_recv_ms &&
                           elapsed(now, p->last_send_ms, WG_KEEPALIVE_MS)) {
                    uint8_t z = 0;
                    send_transport(t, p, &p->cur, &z, 0);
                }
                if (p->cur.initiator && age >= WG_REKEY_AFTER_MS &&
                    !p->hs_pending) {
                    send_initiation(t, p);
                }
            }
        } else if (p->hs_want && !p->hs_pending &&
                   (!p->hs_retry_at || due(now, p->hs_retry_at))) {
            if (p->resolved && elapsed(now, p->resolved_ms, 300000u))
                p->resolved = 0;
            send_initiation(t, p);
        }
        if (p->last_handshake_ms &&
            elapsed(now, p->last_handshake_ms, WG_SESSION_ZERO_MS)) {
            clear_peer_keys(p);
            p->hs_want = 1;
        }
    }
    /* State is derived from the peers. */
    {
        int up = 0, hs = 0;
        for (i = 0; i < t->cfg.peer_count; i++) {
            if (peer_up(&t->peers[i])) up = 1;
            if (t->peers[i].hs_pending) hs = 1;
        }
        pf_strlcpy(t->state, up ? "up" : hs ? "handshaking" :
                   (t->error[0] ? "error" : "idle"), sizeof(t->state));
    }
}

int wg_handshake(WgTunnel *t, int timeout_ms)
{
    uint32_t start;
    uint32_t last_tick;
    int i;
    uint8_t ip[WG_MAX_PACKET];
    size_t ip_len = 0;
    if (!t) return PF_E_ARG;
    t->cancelled = 0;
    if (ensure_socket(t) != PF_OK) return PF_E_NET;
    start = now_ms();
    last_tick = start;
    for (i = 0; i < t->cfg.peer_count; i++) {
        WgPeer *p = &t->peers[i];
        if (!p->cfg->enabled || !p->cfg->have_endpoint) continue;
        if (peer_key_usable(p)) continue;
        if (resolve_peer(t, p) != PF_OK) {
            if (i == 0) return PF_E_NET;
            continue;
        }
        p->hs_want = 1;
        if (!p->hs_pending) send_initiation(t, p);
    }
    while ((uint32_t)(now_ms() - start) < (uint32_t)timeout_ms) {
        int r;
        if (t->cancelled) return PF_E_TIMEOUT;
        wg_tick(t);
        r = wg_poll(t, ip, sizeof(ip), &ip_len, 25);
        if (r < 0) return r;
        if (wg_is_up(t)) {
            t->error[0] = 0;
            return PF_OK;
        }
        if ((uint32_t)(now_ms() - last_tick) >= 100u) last_tick = now_ms();
        port_sleep_ms(2);
    }
    set_error(t, "VPN handshake timed out");
    return PF_E_TIMEOUT;
}

/* --------------------------------------------------------------- lifecycle */
WgTunnel *wg_open(const WgConfig *cfg, char *err, size_t errcap)
{
    WgTunnel *t;
    int i;
    if (!cfg) return NULL;
    if (err && errcap) err[0] = 0;
    t = (WgTunnel *)pf_mem_calloc(1, sizeof(*t));
    if (!t) {
        if (err) pf_strlcpy(err, "Out of memory", errcap);
        return NULL;
    }
    t->cfg = *cfg;
    t->udp_fd = -1;
    for (i = 0; i < t->cfg.peer_count; i++) {
        WgPeer *p = &t->peers[i];
        p->cfg = &t->cfg.peers[i];
        p->resolved = 0;
        p->hs_want = p->cfg->have_endpoint ? 1 : 0;
        if (!wg_x25519(p->ss, t->cfg.private_key, p->cfg->public_key)) {
            pf_mem_free(t);
            if (err) pf_strlcpy(err, "Invalid peer public key", errcap);
            return NULL;
        }
    }
    pf_strlcpy(t->state, "idle", sizeof(t->state));
    {
        char pub[64];
        if (wg_base64_encode(t->cfg.local_public, 32, pub, sizeof(pub)) > 0)
            pf_logf("wg: %d peer(s), local public key %s",
                    t->cfg.peer_count, pub);
    }
    return t;
}

void wg_close(WgTunnel *t)
{
    if (!t) return;
    if (t->udp_fd >= 0) port_udp_close(t->udp_fd);
    (void)ts_save();
    wg_wipe(t, sizeof(*t));
    pf_mem_free(t);
}

void wg_reopen(WgTunnel *t)
{
    int i;
    if (!t) return;
    pf_logf("diag: wg reopen fd=%d peer_count=%d", t->udp_fd,
            t->cfg.peer_count);
    if (t->udp_fd >= 0) {
        port_udp_close(t->udp_fd);
        t->udp_fd = -1;
    }
    t->socket_reopens++;
    for (i = 0; i < t->cfg.peer_count; i++) {
        clear_peer_keys(&t->peers[i]);
        t->peers[i].resolved = 0;
        t->peers[i].hs_pending = 0;
        t->peers[i].hs_attempts = 0;
        t->peers[i].hs_retry_at = 0;
        t->peers[i].hs_want = 1;
    }
    pf_strlcpy(t->state, "idle", sizeof(t->state));
}

void wg_cancel(WgTunnel *t)
{
    if (t) t->cancelled = 1;
}

int wg_is_up(const WgTunnel *t)
{
    int i;
    if (!t) return 0;
    for (i = 0; i < t->cfg.peer_count; i++)
        if (peer_up(&t->peers[i])) return 1;
    return 0;
}

const char *wg_state(const WgTunnel *t)
{
    return t ? t->state : "off";
}

const char *wg_error(const WgTunnel *t)
{
    return t ? t->error : "";
}

static void format_allowed(const WgPeer *p, char *buf, size_t cap)
{
    int i;
    size_t used = 0;
    buf[0] = 0;
    for (i = 0; i < p->cfg->allowed_count && i < 2; i++) {
        char one[48];
        int n = wg_ip_format(&p->cfg->allowed[i], one, sizeof(one));
        if (n <= 0) continue;
        if (used + (size_t)n + 8 >= cap) break;
        used += (size_t)snprintf(buf + used, cap - used, "%s%s/%d",
                                 used ? ", " : "", one,
                                 p->cfg->allowed[i].prefix);
    }
    if (p->cfg->allowed_count > 2 && used + 6 < cap)
        pf_strlcpy(buf + used, ", ...", cap - used);
}

void wg_get_stats(const WgTunnel *t, WgStats *out)
{
    int i;
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!t) return;
    out->peer_count = t->cfg.peer_count;
    pf_strlcpy(out->address, t->cfg.address, sizeof(out->address));
    pf_strlcpy(out->dns, t->cfg.dns_first, sizeof(out->dns));
    out->mtu = t->cfg.mtu;
    out->rekeys = 0;
    out->cookies = 0;
    out->attempts = 0;
    out->drops_queue = t->drops_queue;
    out->drops_replay = t->drops_replay;
    out->drops_decrypt = t->drops_decrypt;
    out->drops_allowed = t->drops_allowed;
    out->drops_malformed = t->drops_malformed;
    out->socket_reopens = t->socket_reopens;
    for (i = 0; i < t->cfg.peer_count; i++) {
        const WgPeer *p = &t->peers[i];
        WgPeerStats *s = &out->peers[i];
        s->up = peer_up(p);
        s->handshaking = p->hs_pending;
        s->handshake_ms = p->last_handshake_ms;
        s->last_recv_ms = p->last_recv_ms;
        s->endpoint_port = p->endpoint_port ? p->endpoint_port :
                           p->cfg->endpoint_port;
        pf_strlcpy(s->endpoint_host, p->cfg->endpoint_host,
                   sizeof(s->endpoint_host));
        wg_base64_encode(p->cfg->public_key, 32, s->public_key,
                         sizeof(s->public_key));
        s->rekeys = p->rekeys;
        s->cookies = p->cookies;
        s->retries = p->retries;
        s->drops = p->drops;
        s->rx_bytes = p->rx_bytes;
        s->tx_bytes = p->tx_bytes;
        s->rx_packets = p->rx_packets;
        s->tx_packets = p->tx_packets;
        format_allowed(p, s->allowed, sizeof(s->allowed));
        out->rx_bytes += p->rx_bytes;
        out->tx_bytes += p->tx_bytes;
        out->rx_packets += p->rx_packets;
        out->tx_packets += p->tx_packets;
        out->rekeys += p->rekeys;
        out->cookies += p->cookies;
        out->attempts += p->retries;
        if (p->last_handshake_ms > out->handshake_ms)
            out->handshake_ms = p->last_handshake_ms;
        if (p->last_recv_ms > out->last_recv_ms)
            out->last_recv_ms = p->last_recv_ms;
        if (i == 0) {
            out->tx_counter = (uint32_t)p->cur.send_counter;
            out->rx_counter = (uint32_t)(p->cur.recv_any ? p->cur.recv_max + 1 : 0);
            out->endpoint_port = p->endpoint_port ? p->endpoint_port :
                                 p->cfg->endpoint_port;
            pf_strlcpy(out->endpoint_host, p->cfg->endpoint_host,
                       sizeof(out->endpoint_host));
        }
    }
    if (out->peer_count > 0) {
        pf_strlcpy(out->endpoint_host, t->peers[0].cfg->endpoint_host,
                   sizeof(out->endpoint_host));
        out->endpoint_port = t->peers[0].endpoint_port ?
                             t->peers[0].endpoint_port :
                             t->peers[0].cfg->endpoint_port;
    }
    out->up = wg_is_up(t);
}
