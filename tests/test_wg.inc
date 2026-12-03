/* SPDX-License-Identifier: GPL-3.0-or-later */
/* WireGuard crypto/config tests plus an opt-in real tunnel probe. */
#include "vpn/vpn.h"
#include "vpn/wg.h"
#include "vpn/wg_config.h"
#include "vpn/wg_crypto.h"
#include "vpn/blake2s.h"
#include "io/net.h"
#include "io/http.h"

static void test_wg(void)
{
    {
        const uint64_t last = 1796001941ULL;
        const uint64_t wall = 1795949977ULL;
        CHECK_INT(wg_next_timestamp(0, wall, 0), wall);
        CHECK_INT(wg_next_timestamp(last, wall, 0), last + 1);
        CHECK_INT(wg_next_timestamp(last, last, 0), last + 1);
        CHECK_INT(wg_next_timestamp(last, last + 10, 0), last + 10);
        CHECK_INT(wg_next_timestamp(last + 30, last + 10, 0), last + 31);
        CHECK_INT(wg_next_timestamp(last, wall, 3600), last + 3601);
        CHECK_INT(wg_next_timestamp(0, wall, 7200), wall + 7200);
        CHECK_INT(wg_next_timestamp(0, 0, 0), 1);
        CHECK_INT(wg_next_timestamp(0, 0, 7200), 7201);
    }
    {
        /* The persisted ceiling must stay above every timestamp sent, so a
         * crash that loses the in-memory "last" cannot replay a value. */
        const uint64_t wall = 1795951810ULL;
        uint64_t ceil = 1796059848ULL;
        uint64_t last = ceil;
        uint64_t sent = 0;
        int i;
        for (i = 0; i < 8; i++) {
            uint64_t sec = wg_next_timestamp(last, wall + (uint64_t)i * 120, 0);
            if (sec + 1 >= ceil) ceil = sec + 300;
            CHECK(sec < ceil);
            CHECK(sec > sent);
            sent = sec;
            last = sec;
        }
        CHECK(wg_next_timestamp(ceil, wall, 0) > sent);
    }
    {
        uint8_t hash[32];
        uint8_t key[32];
        uint8_t out[16];
        uint8_t got[32];
        const char *b64 = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=";
        wg_blake2s(hash, 32, "abc", 3);
        CHECK_INT(hash[0], 0x50);
        CHECK_INT(hash[1], 0x8c);
        CHECK_INT(hash[31], 0x82);
        memset(key, 0, sizeof(key));
        wg_blake2s_keyed(out, 16, key, 32, "abc", 3);
        CHECK_INT(out[0], 0x25);
        CHECK_INT(out[15], 0x6b);
        CHECK_INT(wg_base64_decode(b64, got, sizeof(got)), 32);
        CHECK_INT(got[0] | got[31], 0);
        {
            char enc[64];
            CHECK_INT(wg_base64_encode(got, 32, enc, sizeof(enc)), 44);
            CHECK_STR(enc, b64);
        }
        {
            static const uint8_t expect_ct[3] = { 0xfe, 0x65, 0x84 };
            static const uint8_t expect_tag[16] = {
                0x1f, 0xbc, 0x04, 0xe4, 0x8c, 0x01, 0xa3, 0x3e,
                0xb1, 0xec, 0xd9, 0x12, 0x62, 0x03, 0x66, 0x88
            };
            uint8_t ct[32], tag[16];
            uint8_t k0[32];
            memset(k0, 0, sizeof(k0));
            wg_aead_encrypt(ct, tag, k0, 0, NULL, 0, "abc", 3);
            CHECK_INT(memcmp(ct, expect_ct, 3), 0);
            CHECK_INT(memcmp(tag, expect_tag, 16), 0);
        }
    }
    {
        WgConfig c;
        char err[160];
        const char *text =
            "[Interface]\n"
            "PrivateKey = AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=\n"
            "Address = 10.8.0.2/24\n"
            "DNS = 192.168.1.1\n"
            "MTU = 1420\n"
            "[Peer]\n"
            "PublicKey = AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=\n"
            "PresharedKey = AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=\n"
            "Endpoint = 127.0.0.1:51820\n"
            "AllowedIPs = 0.0.0.0/0\n"
            "PersistentKeepalive = 25\n";
        CHECK_INT(wg_config_parse(&c, text, strlen(text), err, sizeof(err)), PF_OK);
        if (err[0]) fprintf(stderr, "wg config: %s\n", err);
        CHECK_STR(c.address, "10.8.0.2");
        CHECK_INT(c.prefix, 24);
        CHECK_INT(c.endpoint_port, 51820);
        CHECK_STR(c.endpoint_host, "127.0.0.1");
        CHECK_STR(c.dns_first, "192.168.1.1");
        CHECK_INT(c.keepalive, 25);
        CHECK_INT(c.has_psk, 1);
    }

    {
        /* Reopening must leave the engine idle and ready for a new handshake;
         * the stale-socket recovery path depends on it. */
        WgConfig c;
        char err[160];
        WgTunnel *t;
        WgStats s;
        const char *text =
            "[Interface]\n"
            "PrivateKey = dwdtCnMYpX08FsFyUbJmRd9ML4frwJkqsXf7pR25LCo=\n"
            "Address = 10.8.0.2/24\n"
            "[Peer]\n"
            "PublicKey = 3p7bfXt9wbTTW2HC7OQ1Nz+DQ8hbeGdNrfx+FG+IK08=\n"
            "Endpoint = 127.0.0.1:51820\n"
            "AllowedIPs = 0.0.0.0/0\n";
        CHECK_INT(wg_config_parse(&c, text, strlen(text), err, sizeof(err)),
                  PF_OK);
        t = wg_open(&c, err, sizeof(err));
        CHECK(t != NULL);
        if (t) {
            wg_get_stats(t, &s);
            CHECK_INT(s.socket_reopens, 0);
            wg_reopen(t);
            wg_get_stats(t, &s);
            CHECK_INT(s.socket_reopens, 1);
            CHECK_INT(s.up, 0);
            CHECK_STR(wg_state(t), "idle");
            wg_close(t);
        }
    }

    {
        WgConfig c;
        char err[160];
        const char *text =
            "[Interface]\n"
            "PrivateKey = AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=\n"
            "Address = 10.8.0.2/24, 192.168.50.2/24\n"
            "DNS = 192.168.1.1, 1.1.1.1\n"
            "[Peer]\n"
            "PublicKey = AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=\n"
            "Endpoint = 127.0.0.1:51820\n"
            "AllowedIPs = 10.8.0.0/24, 192.168.1.0/24\n"
            "PersistentKeepalive = off\n"
            "[Peer]\n"
            "PublicKey = AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=\n"
            "PresharedKey = AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=\n"
            "Endpoint = vpn.example:51821\n"
            "AllowedIPs = 172.16.0.0/16\n";
        CHECK_INT(wg_config_parse(&c, text, strlen(text), err, sizeof(err)), PF_OK);
        CHECK_INT(c.address_count, 2);
        CHECK_INT(c.dns_count, 2);
        CHECK_INT(c.peer_count, 2);
        CHECK_INT(c.peers[0].allowed_count, 2);
        CHECK_INT(c.peers[1].has_psk, 1);
        CHECK_INT(c.peers[0].keepalive, 0);
        {
            WgIp target;
            CHECK_INT(wg_ip_parse("10.8.0.7", &target), 1);
            CHECK_INT(wg_config_route_peer(&c, target.addr, 4), 0);
            CHECK_INT(wg_ip_parse("172.16.5.4", &target), 1);
            CHECK_INT(wg_config_route_peer(&c, target.addr, 4), 1);
            CHECK_INT(wg_ip_parse("192.168.90.1", &target), 1);
            CHECK_INT(wg_config_route_peer(&c, target.addr, 4), -1);
        }
        {
            WgIp v6;
            CHECK_INT(wg_ip_parse("fd00::1/64", &v6), 1);
            CHECK_INT(v6.family, 6);
            CHECK_INT(v6.prefix, 64);
        }
    }
    {
        uint8_t key[32], nonce[24], ct[16], tag[16], out[16];
        memset(key, 7, sizeof(key));
        memset(nonce, 9, sizeof(nonce));
        memset(ct, 0, sizeof(ct));
        wg_xaead_encrypt(ct, tag, key, nonce, "a", 1, "cookie", 6);
        CHECK_INT(wg_xaead_decrypt(out, tag, key, nonce, "a", 1, ct, 6), 1);
        CHECK_INT(memcmp(out, "cookie", 6), 0);
        tag[0] ^= 1;
        CHECK_INT(wg_xaead_decrypt(out, tag, key, nonce, "a", 1, ct, 6), 0);
    }

    {
        const char *probe = getenv("WG_PROBE_CONFIG");
        if (probe && *probe) {
            WgConfig cfg;
            WgTunnel *t;
            char err[200];
            PfResult r;
            WgStats before, after;
            if (wg_config_load(&cfg, probe, err, sizeof(err)) != PF_OK) {
                fprintf(stderr, "probe config: %s\n", err);
                return;
            }
            t = wg_open(&cfg, err, sizeof(err));
            if (!t) { fprintf(stderr, "probe open: %s\n", err); return; }
            r = wg_handshake(t, 8000);
            wg_get_stats(t, &before);
            {
                const char *idle = getenv("WG_PROBE_IDLE_MS");
                if (r == PF_OK && idle && *idle) {
                    uint8_t ip[1600];
                    size_t ip_len = 0;
                    uint32_t start = port_now_ms();
                    uint32_t wait = (uint32_t)pf_parse_int(idle, 0);
                    while ((uint32_t)(port_now_ms() - start) < wait) {
                        wg_tick(t);
                        wg_poll(t, ip, sizeof(ip), &ip_len, 0);
                        port_sleep_ms(10);
                    }
                }
            }
            if (getenv("WG_PROBE_EXPECT_REKEY")) {
                wg_get_stats(t, &after);
                CHECK_INT(wg_is_up(t), 1);
                CHECK_STR(wg_state(t), "up");
                CHECK(after.handshake_ms != before.handshake_ms);
            }
            fprintf(stderr, "probe %s:%d -> %d state=%s err=%s\n", cfg.endpoint_host,
                    cfg.endpoint_port, r, wg_state(t), wg_error(t));
            wg_close(t);
            return;
        }
    }
    {
        const char *local = getenv("WG_LOCAL_CONFIG");
        if (local && *local) {
            char err[200];
            PfConnConfig target;
            PfHttpResult hr;
            static uint8_t body[8192];
            CHECK_INT(vpn_start(local, err, sizeof(err)), PF_OK);
            pf_net_use_vpn(1);
            {
                WgStats vs;
                vpn_get_stats(&vs);
                CHECK_INT(vs.up, 0);
                CHECK_STR(vs.endpoint_host, "127.0.0.1");
                CHECK_INT(vs.endpoint_port, 51899);
            }
            pf_conn_defaults(&target);
            pf_strlcpy(target.host, "10.8.0.1", sizeof(target.host));
            target.port = 80;
            memset(body, 0, sizeof(body));
            {
                PfResult r = pf_http_request(&target, "GET", "/", NULL, NULL, 0,
                                             body, sizeof(body), &hr, err,
                                             sizeof(err));
                fprintf(stderr, "vpn local http=%d status=%d err=%s state=%s\n",
                        r, hr.status, err, vpn_state());
                CHECK_INT(r, PF_OK);
            }
            CHECK_INT(hr.status, 200);
            CHECK(strstr((char *)body, "VPN Peer") != NULL);
            CHECK_INT(vpn_up(), 1);
            {
                WgStats vs;
                vpn_get_stats(&vs);
                CHECK_INT(vs.up, 1);
                CHECK(vs.rx_bytes > 0);
                CHECK(vs.tx_bytes > 0);
                CHECK(vs.rx_packets > 0);
                CHECK_INT(vs.endpoint_port, 51899);
            }
            pf_net_use_vpn(0);
            vpn_stop();
        }
    }
    {
        const char *path = getenv("WIREGUARD_CONFIG");
        const char *enabled = getenv("AGLANTHA_RUN_INTEGRATION");
        PfConnConfig jf;
        int found = 0;
        if (!enabled || strcmp(enabled, "1") != 0) {
            printf("wireguard: skipped real tunnel (set AGLANTHA_RUN_INTEGRATION=1)\n");
            return;
        }
        if (!path || !*path) {
            printf("wireguard: skipped real tunnel (WIREGUARD_CONFIG not set)\n");
            return;
        }
        if (pf_conn_load_file(&jf, ".jellyfin", &found) != PF_OK || !found) {
            printf("wireguard: skipped real tunnel (no .jellyfin target)\n");
            return;
        }
        {
            char err[200];
            char ring[2048];
            PfHttpResult hr;
            static uint8_t body[8192];
            pf_log_init(test_path("wg.log"), 1);
            if (vpn_start(path, err, sizeof(err)) != PF_OK) {
                fprintf(stderr, "vpn_start: %s\n", err);
                CHECK(0);
                vpn_stop();
                pf_net_use_vpn(0);
                return;
            }
            pf_net_use_vpn(1);
            memset(body, 0, sizeof(body));
            {
                PfResult pr = pf_http_request(&jf, "GET", "/System/Info/Public", NULL, NULL,
                                              0, body, sizeof(body), &hr, err, sizeof(err));
                fprintf(stderr, "wg http result=%d status=%d err=%s vpn_state=%s vpn_err=%s\n",
                        pr, hr.status, err, vpn_state(), vpn_error());
                CHECK_INT(pr, PF_OK);
            }
            CHECK_INT(hr.status, 200);
            CHECK(strstr((char *)body, "Jellyfin") != NULL);
            printf("wireguard: tunnel OK, VPN state=%s\n", vpn_state());
            pf_net_use_vpn(0);
            pf_log_ring(ring, sizeof(ring));
            fprintf(stderr, "wg ring:\n%s\n", ring);
            pf_log_close();
            vpn_stop();
        }
    }
}
