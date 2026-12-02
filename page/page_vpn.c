/* SPDX-License-Identifier: GPL-3.0-or-later */
/* WireGuard connection, peer and traffic display. */
#include "page/page.h"
#include "view/metrics.h"
#include "view/widget.h"
#include "view/buttons.h"
#include "view/font.h"
#include "base/log.h"
#include "port/port.h"

#include <stdio.h>
#include <string.h>

enum {
    VPN_TAB_STATUS = 0,
    VPN_TAB_PEERS,
    VPN_TAB_TRAFFIC,
    VPN_TAB_CONFIG,
    VPN_TAB_COUNT
};

enum {
    VPN_MODAL_NONE = 0,
    VPN_MODAL_PUBLIC_KEY,
    VPN_MODAL_TEST,
    VPN_MODAL_PEER
};

static const char *vpn_tab_names[VPN_TAB_COUNT] = {
    "Status", "Peers", "Traffic", "Config"
};

static int vpn_line_h(const App *a)
{
    if (a->cfg.ui_size >= 2) return 12;
    return a->cfg.ui_size == 1 ? 14 : 18;
}

static int vpn_card_h(const App *a)
{
    if (a->cfg.ui_size >= 2) return 54;
    return a->cfg.ui_size == 1 ? 66 : 84;
}

static int vpn_tile_h(const App *a)
{
    if (a->cfg.ui_size >= 2) return 27;
    return a->cfg.ui_size == 1 ? 31 : 38;
}

static int vpn_peer_row_h(const App *a)
{
    if (a->cfg.ui_size >= 2) return 31;
    return a->cfg.ui_size == 1 ? 37 : 46;
}

static int vpn_content_y(void)
{
    return UI_HEADER_H + 2 + ui_metrics()->tab_h + 4;
}

static int vpn_bottom(void)
{
    return PORT_SCREEN_H - ui_metrics()->footer_h - 2;
}

static void load_stats(App *a, NwStats *st)
{
    memset(st, 0, sizeof(*st));
    if (a->worker) nw_get_stats(a->worker, st);
}

static const char *vpn_state_text(App *a, const NwStats *st, char *buf, size_t cap,
                                  uint16_t *color)
{
    const Theme *t = app_theme(a);
    *color = t->text_dim;
    if (!st->vpn_enabled) {
        *color = t->text_faint;
        return "Off";
    }
    if (st->vpn_up) {
        *color = t->good;
        return "Connected";
    }
    if (st->vpn_error[0]) {
        *color = t->bad;
        return "VPN error";
    }
    if (!strcmp(st->vpn_state, "handshaking")) {
        *color = t->warn;
        return "Handshaking";
    }
    if (port_net_state() != PORT_NET_CONNECTED) {
        *color = t->warn;
        return "Waiting for Wi-Fi";
    }
    *color = t->warn;
    snprintf(buf, cap, "%s", st->vpn_state[0] ? st->vpn_state : "Ready");
    return buf;
}

static uint32_t current_rate(const uint32_t *ring, const NwStats *st)
{
    int idx;
    if (st->vpn_rate_count <= 0) return 0;
    idx = (st->vpn_rate_head - 1 + NW_VPN_RATE_SAMPLES) % NW_VPN_RATE_SAMPLES;
    return ring[idx];
}

static void draw_status(App *a, const NwStats *st)
{
    const Theme *t = app_theme(a);
    int x = UI_MARGIN;
    int w = PORT_SCREEN_W - UI_MARGIN * 2;
    int y = vpn_content_y();
    int lh = vpn_line_h(a);
    int card = vpn_card_h(a);
    int tile = vpn_tile_h(a);
    int gap = 6;
    uint16_t sc;
    char sbuf[48], line[240], a1[32], a2[32], r1[32], r2[32];
    const char *state = vpn_state_text(a, st, sbuf, sizeof(sbuf), &sc);
    uint32_t now = port_now_ms();
    int hs_age = st->vpn.handshake_ms ? (int)((now - st->vpn.handshake_ms) / 1000u) : -1;
    int rx_age = st->vpn.last_recv_ms ? (int)((now - st->vpn.last_recv_ms) / 1000u) : -1;
    int rekey_in = 0;

    ui_panel(t, x, y, w, card, t->panel, t->panel_hi);
    port_rect(x + 8, y + 10, 5, 5, sc);
    text_draw_max(x + 19, y + 4, state, 1, sc, w - 140);
    if (st->vpn_enabled) {
        ui_button(t, x + w - 104, y + 3, 96, 20,
                  st->vpn_up ? "Disconnect" : "Connect", 0, 1);
    } else {
        ui_button(t, x + w - 104, y + 3, 96, 20, "Connect", 0, 1);
    }

    if (st->vpn.address[0]) {
        snprintf(line, sizeof(line), "%s · MTU %d%s%s", st->vpn.address,
                 st->vpn.mtu ? st->vpn.mtu : 1420,
                 st->vpn.dns[0] ? " · DNS " : "",
                 st->vpn.dns[0] ? st->vpn.dns : "");
    } else {
        pf_strlcpy(line, "No interface address", sizeof(line));
    }
    text_draw_max(x + 10, y + 4 + lh, line, 1, t->text_dim, w - 20);

    if (st->vpn.endpoint_host[0])
        snprintf(line, sizeof(line), "%s:%d", st->vpn.endpoint_host,
                 st->vpn.endpoint_port);
    else
        pf_strlcpy(line, "No endpoint configured", sizeof(line));
    text_draw_max(x + 10, y + 4 + lh * 2, line, 1, t->text_dim, w - 20);

    if (st->vpn_error[0] && !st->vpn_up) {
        text_draw_max(x + 10, y + 4 + lh * 3, st->vpn_error, 1, t->bad, w - 20);
    } else if (st->vpn_up) {
        if (hs_age >= 0) {
            char hs[32], rx[32];
            pf_format_age(hs, sizeof(hs), (unsigned long long)hs_age);
            if (hs_age < 120) rekey_in = 120 - hs_age;
            if (rx_age >= 0) {
                pf_format_age(rx, sizeof(rx), (unsigned long long)rx_age);
                if (rekey_in > 0)
                    snprintf(line, sizeof(line),
                             "Handshake %s ago · last RX %s ago · rekey %ds",
                             hs, rx, rekey_in);
                else
                    snprintf(line, sizeof(line),
                             "Handshake %s ago · last RX %s ago", hs, rx);
            } else {
                snprintf(line, sizeof(line), "Handshake %s ago · no data yet", hs);
            }
        } else {
            pf_strlcpy(line, "No handshake yet", sizeof(line));
        }
        text_draw_max(x + 10, y + 4 + lh * 3, line, 1, t->text_dim, w - 20);
        if (rekey_in > 0 && a->cfg.ui_size < 2)
            ui_progress(t, x + 10, y + card - 7, w - 20, 3,
                        rekey_in * 100 / 120);
    } else if (st->vpn_enabled) {
        text_draw_max(x + 10, y + 4 + lh * 3,
                      "The tunnel starts when Wi-Fi is available.",
                      1, t->text_faint, w - 20);
    }

    /* Totals and current rates. */
    pf_format_size(a1, sizeof(a1), st->vpn.rx_bytes);
    pf_format_size(a2, sizeof(a2), st->vpn.tx_bytes);
    pf_format_rate(r1, sizeof(r1),
                   (unsigned long long)current_rate(st->vpn_rx_rate_kbps, st) * 1000ULL);
    pf_format_rate(r2, sizeof(r2),
                   (unsigned long long)current_rate(st->vpn_tx_rate_kbps, st) * 1000ULL);
    {
        int tw = (w - gap) / 2;
        int ty = y + card + gap;
        ui_stat_tile(t, x, ty, tw, tile, "RX total", a1, NULL, t->good);
        ui_stat_tile(t, x + tw + gap, ty, tw, tile, "TX total", a2, NULL,
                     t->accent);
        ui_stat_tile(t, x, ty + tile + gap, tw, tile, "RX rate", r1, NULL,
                     t->text);
        ui_stat_tile(t, x + tw + gap, ty + tile + gap, tw, tile, "TX rate", r2,
                     NULL, t->text);
    }

    {
        int py = y + card + gap * 3 + tile * 2;
        if (st->vpn.peer_count == 1 && st->vpn.peers[0].public_key[0]) {
            snprintf(line, sizeof(line), "Peer 1 · %s · %s",
                     st->vpn.peers[0].up ? "up" :
                     (st->vpn.peers[0].handshaking ? "connecting" : "down"),
                     st->vpn.peers[0].allowed[0] ? st->vpn.peers[0].allowed : "");
        } else if (st->vpn.peer_count > 1) {
            int up = 0, i;
            for (i = 0; i < st->vpn.peer_count; i++) up += st->vpn.peers[i].up;
            snprintf(line, sizeof(line), "%d peers · %d up · open Peers for details",
                     st->vpn.peer_count, up);
        } else {
            pf_strlcpy(line, "No peers configured", sizeof(line));
        }
        text_draw_max(x, py, line, 1, t->text_dim, w);

    }
}

static void draw_peers(App *a, const NwStats *st)
{
    const Theme *t = app_theme(a);
    Page *p = app_page(a);
    int x = UI_MARGIN;
    int w = PORT_SCREEN_W - UI_MARGIN * 2;
    int y = vpn_content_y();
    int rh = vpn_peer_row_h(a);
    int lh = vpn_line_h(a);
    int visible = (vpn_bottom() - y) / rh;
    int i, first;
    char line[240];
    if (visible < 1) visible = 1;
    if (p->vpn_peer_focus >= st->vpn.peer_count)
        p->vpn_peer_focus = st->vpn.peer_count ? st->vpn.peer_count - 1 : 0;
    if (p->vpn_peer_focus < 0) p->vpn_peer_focus = 0;
    first = p->vpn_peer_focus - visible + 1;
    if (first < 0) first = 0;
    if (first > st->vpn.peer_count - visible) first = st->vpn.peer_count - visible;
    if (first < 0) first = 0;
    p->vpn_scroll = first;

    for (i = 0; i < visible && first + i < st->vpn.peer_count; i++) {
        const WgPeerStats *peer = &st->vpn.peers[first + i];
        int py = y + i * rh;
        int focused = first + i == p->vpn_peer_focus;
        uint16_t sc = peer->up ? t->good : (peer->handshaking ? t->warn : t->bad);
        if (focused)
            ui_gradient_round(x, py, w, rh - 2, 3,
                              ui_mix(t->panel_hi, t->accent, 1, 12), t->panel_hi);
        else
            ui_panel(t, x, py, w, rh - 2, t->panel, t->panel_hi);
        port_rect(x + 8, py + 9, 5, 5, sc);
        snprintf(line, sizeof(line), "Peer %d  %s", first + i + 1,
                 peer->up ? "up" : (peer->handshaking ? "connecting" : "down"));
        text_draw_max(x + 18, py + 3, line, 1, t->text, w - 130);
        if (peer->endpoint_host[0])
            snprintf(line, sizeof(line), "%s:%d", peer->endpoint_host, peer->endpoint_port);
        else
            pf_strlcpy(line, "no endpoint", sizeof(line));
        text_draw_max(x + 10, py + 3 + lh, line, 1, t->text_dim, w - 20);
        if (peer->public_key[0]) {
            char key[16], rx[24], tx[24], hs[24];
            pf_strlcpy(key, peer->public_key, sizeof(key));
            pf_format_size(rx, sizeof(rx), peer->rx_bytes);
            pf_format_size(tx, sizeof(tx), peer->tx_bytes);
            if (peer->handshake_ms)
                pf_format_age(hs, sizeof(hs),
                              (port_now_ms() - peer->handshake_ms) / 1000u);
            else
                pf_strlcpy(hs, "none", sizeof(hs));
            snprintf(line, sizeof(line), "%s…  HS %s  RX %s  TX %s",
                     key, hs, rx, tx);
            text_draw_max(x + 10, py + 3 + lh * 2, line, 1, t->text_faint,
                          w - 20);
        }
    }
    if (st->vpn.peer_count == 0) {
        ui_empty(t, x, y, w, 80, "No peers", "Add a [Peer] to the WireGuard config");
    }
    ui_scrollbar(t, PORT_SCREEN_W - 4, y, visible * rh,
                 first, st->vpn.peer_count, visible);
}

static void draw_traffic(App *a, const NwStats *st)
{
    const Theme *t = app_theme(a);
    int x = UI_MARGIN;
    int w = PORT_SCREEN_W - UI_MARGIN * 2;
    int y = vpn_content_y();
    int lh = vpn_line_h(a);
    int gh = lh * 3 / 2;
    char a1[32], a2[32], line[240];
    int rx = (int)current_rate(st->vpn_rx_rate_kbps, st);
    int tx = (int)current_rate(st->vpn_tx_rate_kbps, st);
    pf_format_size(a1, sizeof(a1), st->vpn.rx_bytes);
    pf_format_size(a2, sizeof(a2), st->vpn.tx_bytes);
    snprintf(line, sizeof(line), "RX %s · %lu pkt     TX %s · %lu pkt",
             a1, (unsigned long)st->vpn.rx_packets, a2,
             (unsigned long)st->vpn.tx_packets);
    text_draw_max(x, y, line, 1, t->text, w);
    y += lh + 2;

    if (a->cfg.ui_size < 2) {
        text_draw(x, y, "RX last 60 s", 1, t->text_dim);
        ui_sparkline(t, x, y + lh, w, gh, st->vpn_rx_rate_kbps,
                     st->vpn_rate_count, st->vpn_rate_head, 0, t->good);
        y += lh + gh + 4;
        text_draw(x, y, "TX last 60 s", 1, t->text_dim);
        ui_sparkline(t, x, y + lh, w, gh, st->vpn_tx_rate_kbps,
                     st->vpn_rate_count, st->vpn_rate_head, 0, t->accent);
        y += lh + gh + 6;
    } else {
        snprintf(line, sizeof(line), "RX %d kbit/s · TX %d kbit/s", rx, tx);
        text_draw_max(x, y, line, 1, t->text_dim, w);
        y += lh + 4;
    }

    snprintf(line, sizeof(line), "Handshakes %lu · retries %lu · rekeys %lu · cookies %lu",
             (unsigned long)st->vpn.attempts, (unsigned long)st->vpn.attempts,
             (unsigned long)st->vpn.rekeys, (unsigned long)st->vpn.cookies);
    text_draw_max(x, y, line, 1, t->text_dim, w); y += lh;
    snprintf(line, sizeof(line), "Drops q%lu replay%lu decrypt%lu allowed%lu",
             (unsigned long)st->vpn.drops_queue,
             (unsigned long)st->vpn.drops_replay,
             (unsigned long)st->vpn.drops_decrypt,
             (unsigned long)st->vpn.drops_allowed);
    text_draw_max(x, y, line, 1, t->text_dim, w); y += lh;
    snprintf(line, sizeof(line), "Malformed %lu · UDP reopens %d",
             (unsigned long)st->vpn.drops_malformed, st->vpn.socket_reopens);
    text_draw_max(x, y, line, 1, t->text_dim, w); y += lh;
    if (st->vpn_up && st->vpn.last_recv_ms) {
        char age[32];
        pf_format_age(age, sizeof(age),
                      (port_now_ms() - st->vpn.last_recv_ms) / 1000u);
        snprintf(line, sizeof(line), "Last authenticated RX %s ago", age);
        text_draw_max(x, y, line, 1, t->good, w);
    }
}

static void draw_config(App *a, const NwStats *st)
{
    const Theme *t = app_theme(a);
    Page *p = app_page(a);
    int x = UI_MARGIN;
    int w = PORT_SCREEN_W - UI_MARGIN * 2;
    int y = vpn_content_y();
    int lh = vpn_line_h(a);
    int label_w = a->cfg.ui_size >= 2 ? 76 : 92;
    int i;
    const char *labels[] = {
        "Profile", "Address", "DNS", "MTU", "Peers", "Endpoint",
        "Allowed", "Keys", "Public key", "Config"
    };
    const char *values[10];
    char allowed[120] = "";
    char peerline[96];
    char addr[96];
    char mtu[12];
    char endpoint[120];
    char public_key[48];
    int count = 0;

    values[count++] = st->vpn_profile[0] ? st->vpn_profile : "(none)";
    snprintf(addr, sizeof(addr), "%s%s", st->vpn.address[0] ? st->vpn.address : "-",
             st->vpn.mtu ? "" : "");
    values[count++] = addr;
    values[count++] = st->vpn.dns[0] ? st->vpn.dns : "(none)";
    snprintf(mtu, sizeof(mtu), "%d", st->vpn.mtu ? st->vpn.mtu : 1420);
    values[count++] = mtu;
    snprintf(peerline, sizeof(peerline), "%d", st->vpn.peer_count);
    values[count++] = peerline;
    if (st->vpn.endpoint_host[0]) {
        snprintf(endpoint, sizeof(endpoint), "%s:%d", st->vpn.endpoint_host,
                 st->vpn.endpoint_port);
        values[count++] = endpoint;
    } else values[count++] = "(none)";
    for (i = 0; i < st->vpn.peer_count && i < WG_MAX_PEERS; i++) {
        if (st->vpn.peers[i].allowed[0]) {
            if (allowed[0]) pf_strlcat(allowed, ", ", sizeof(allowed));
            pf_strlcat(allowed, st->vpn.peers[i].allowed, sizeof(allowed));
        }
    }
    values[count++] = allowed[0] ? allowed : "(none)";
    values[count++] = st->vpn.peer_count ? "Private key set · PSK as configured" : "-";
    public_key[0] = 0;
    if (st->vpn.peer_count && st->vpn.peers[0].public_key[0]) {
        pf_strlcpy(public_key, st->vpn.peers[0].public_key, sizeof(public_key));
        if (strlen(public_key) > 18) {
            public_key[15] = 0;
            pf_strlcat(public_key, "…", sizeof(public_key));
        }
    }
    values[count++] = public_key[0] ? public_key : "(none)";
    values[count++] = "X Show public key   [] Reload   /\\ Test";

    for (i = 0; i < count; i++) {
        int row = i - p->vpn_scroll;
        if (row < 0) continue;
        if (y + row * lh + lh > vpn_bottom()) break;
        text_draw(x, y + row * lh, labels[i], 1, t->text_dim);
        text_draw_max(x + label_w, y + row * lh + (lh > 14 ? 1 : 0),
                      values[i], 1, i == 8 ? t->accent : t->text, w - label_w);
    }
    if (st->vpn_error[0]) {
        char err[220];
        snprintf(err, sizeof(err), "Last error: %s", st->vpn_error);
        text_draw_max(x, vpn_bottom() - lh, err, 1, t->bad, w);
    }
}

static void draw_modal(App *a, const NwStats *st)
{
    const Theme *t = app_theme(a);
    Page *p = app_page(a);
    int w = PORT_SCREEN_W - 40;
    int h = 170;
    int x = 20;
    int y = (PORT_SCREEN_H - h) / 2;
    int lh = vpn_line_h(a);
    char line[240];
    int i;
    if (p->vpn_modal == VPN_MODAL_NONE) return;
    ui_dim(t);
    ui_panel(t, x, y, w, h, t->bg_alt, t->accent_dim);
    if (p->vpn_modal == VPN_MODAL_PUBLIC_KEY) {
        text_draw_center(x, y + 8, w, "WireGuard public key", 1, t->accent);
        if (st->vpn.peer_count && st->vpn.peers[0].public_key[0]) {
            text_draw_wrapped(x + 14, y + 34, w - 28, 1, t->text,
                              st->vpn.peers[0].public_key, 3);
            text_draw_center(x, y + h - 26, w,
                             "Register this key on the server as a peer.",
                             1, t->text_dim);
        } else {
            text_draw_center(x, y + 60, w, "No peer public key", 1, t->bad);
        }
    } else if (p->vpn_modal == VPN_MODAL_TEST) {
        static const char *tests[6] = {
            "Config parsed", "Wi-Fi connected", "Endpoint configured",
            "Handshake complete", "DNS configured", "Jellyfin reachable"
        };
        int ok[6];
        int running = a->vpn_test_state == 1;
        ok[0] = st->vpn_enabled && st->vpn_profile[0];
        ok[1] = port_net_state() == PORT_NET_CONNECTED;
        ok[2] = st->vpn.endpoint_host[0] != 0;
        ok[3] = st->vpn_up;
        ok[4] = st->vpn.dns[0] != 0;
        ok[5] = a->vpn_test_state == 2;
        text_draw_center(x, y + 8, w, "Connection test", 1, t->accent);
        for (i = 0; i < 6; i++) {
            const char *mark = running && i >= 3 ? "..." :
                               (ok[i] ? "OK" : (i == 5 ? "FAIL" : "WAIT"));
            uint16_t col = ok[i] ? t->good :
                           (i == 5 && a->vpn_test_state == 3 ? t->bad :
                            t->text_faint);
            snprintf(line, sizeof(line), "%s  %s", mark, tests[i]);
            text_draw_max(x + 16, y + 32 + i * lh, line, 1, col, w - 32);
        }
        if (running)
            ui_spinner(t, x + w - 24, y + 16, (int)a->frame_no);
        if (a->vpn_test_msg[0])
            text_draw_max(x + 16, y + h - 22, a->vpn_test_msg, 1,
                          a->vpn_test_state == 3 ? t->bad : t->good, w - 32);
        else
            text_draw_center(x, y + h - 22, w,
                             "Runs a real request through the tunnel.",
                             1, t->text_dim);
    } else if (p->vpn_modal == VPN_MODAL_PEER &&
               st->vpn.peer_count > 0) {
        int idx = p->vpn_peer_focus;
        const WgPeerStats *peer;
        if (idx >= st->vpn.peer_count) idx = 0;
        peer = &st->vpn.peers[idx];
        text_draw_center(x, y + 8, w, "Peer", 1, t->accent);
        snprintf(line, sizeof(line), "State: %s",
                 peer->up ? "up" : (peer->handshaking ? "connecting" : "down"));
        text_draw(x + 16, y + 32, line, 1, peer->up ? t->good : t->text_dim);
        if (peer->endpoint_host[0]) {
            snprintf(line, sizeof(line), "Endpoint: %s:%d", peer->endpoint_host,
                     peer->endpoint_port);
            text_draw_max(x + 16, y + 32 + lh, line, 1, t->text_dim, w - 32);
        }
        text_draw_wrapped(x + 16, y + 32 + lh * 2, w - 32, 1, t->text,
                          peer->public_key, 2);
        snprintf(line, sizeof(line), "Allowed: %s",
                 peer->allowed[0] ? peer->allowed : "-");
        text_draw_max(x + 16, y + 32 + lh * 4, line, 1, t->text_dim, w - 32);
    }
}

void page_vpn_enter(App *a)
{
    Page *p = app_page(a);
    if (!p) return;
    p->vpn_tab = VPN_TAB_STATUS;
    p->vpn_peer_focus = 0;
    p->vpn_scroll = 0;
    p->vpn_modal = VPN_MODAL_NONE;
}

void page_vpn_draw(App *a)
{
    const Theme *t = app_theme(a);
    Page *p = app_page(a);
    NwStats st;
    char right[80];
    int tab_h;
    if (!p) return;
    load_stats(a, &st);
    snprintf(right, sizeof(right), "%s", st.vpn_profile[0] ? st.vpn_profile : "WireGuard");
    ui_header(t, "VPN", right);
    tab_h = ui_metrics()->tab_h;
    ui_tabs(t, UI_MARGIN, UI_HEADER_H + 2, PORT_SCREEN_W - UI_MARGIN * 2,
            tab_h, vpn_tab_names, VPN_TAB_COUNT, p->vpn_tab);

    switch (p->vpn_tab) {
    case VPN_TAB_STATUS: draw_status(a, &st); break;
    case VPN_TAB_PEERS: draw_peers(a, &st); break;
    case VPN_TAB_TRAFFIC: draw_traffic(a, &st); break;
    case VPN_TAB_CONFIG: draw_config(a, &st); break;
    default: break;
    }

    draw_modal(a, &st);

    if (p->vpn_modal != VPN_MODAL_NONE)
        ui_footer2(t, UI_BTN_CROSS " Close", UI_BTN_CIRCLE " Back");
    else if (p->vpn_tab == VPN_TAB_PEERS)
        ui_footer2(t, UI_BTN_UP UI_BTN_DOWN " Select  " UI_BTN_CROSS " Details",
                   UI_BTN_CIRCLE " Back");
    else if (p->vpn_tab == VPN_TAB_CONFIG)
        ui_footer2(t, UI_BTN_CROSS " Show key  " UI_BTN_SQUARE " Retry",
                   UI_BTN_TRIANGLE " Test  " UI_BTN_CIRCLE " Back");
    else
        ui_footer2(t, UI_BTN_CROSS " Connect  " UI_BTN_SQUARE " Retry",
                   UI_BTN_TRIANGLE " Test  " UI_BTN_CIRCLE " Back");
}

static void vpn_toggle(App *a)
{
    a->cfg.vpn_enabled = !a->cfg.vpn_enabled;
    a->cfg.dirty = 1;
    app_save_settings(a);
    if (a->worker) {
        nw_set_config(a->worker, &a->cfg, 0);
        nw_request_vpn(a->worker);
    }
    app_toast(a, a->cfg.vpn_enabled ? "VPN enabled" : "VPN disabled", 0);
}

void page_vpn_input(App *a, PfKey key)
{
    Page *p = app_page(a);
    NwStats st;
    if (!p) return;
    load_stats(a, &st);

    if (p->vpn_modal != VPN_MODAL_NONE) {
        if (key == PFK_CROSS || key == PFK_CIRCLE || key == PFK_SELECT)
            p->vpn_modal = VPN_MODAL_NONE;
        return;
    }

    if (key == PFK_L || key == PFK_R) {
        p->vpn_tab = key == PFK_R ? (p->vpn_tab + 1) % VPN_TAB_COUNT
                                  : (p->vpn_tab + VPN_TAB_COUNT - 1) % VPN_TAB_COUNT;
        p->vpn_scroll = 0;
        p->vpn_peer_focus = 0;
        return;
    }
    if (key == PFK_UP) {
        if (p->vpn_tab == VPN_TAB_PEERS && p->vpn_peer_focus > 0)
            p->vpn_peer_focus--;
        else if (p->vpn_tab == VPN_TAB_CONFIG && p->vpn_scroll > 0)
            p->vpn_scroll--;
        return;
    }
    if (key == PFK_DOWN) {
        if (p->vpn_tab == VPN_TAB_PEERS &&
            p->vpn_peer_focus + 1 < st.vpn.peer_count)
            p->vpn_peer_focus++;
        else if (p->vpn_tab == VPN_TAB_CONFIG && p->vpn_scroll < 8)
            p->vpn_scroll++;
        return;
    }
    if (key == PFK_TRIANGLE) {
        p->vpn_modal = VPN_MODAL_TEST;
        if (a->worker) {
            a->vpn_test_state = 1;
            a->vpn_test_status = 0;
            a->vpn_test_msg[0] = 0;
            a->vpn_test_req = app_next_req(a);
            nw_request_vpn_test(a->worker, a->vpn_test_req);
            app_toast(a, "Testing the tunnel...", 0);
        } else {
            a->vpn_test_state = 3;
            pf_strlcpy(a->vpn_test_msg, "Worker is not running",
                       sizeof(a->vpn_test_msg));
        }
        return;
    }
    if (key == PFK_SQUARE) {
        if (a->worker) {
            nw_request_vpn_retry(a->worker);
            app_toast(a, "Retrying VPN handshake", 0);
        }
        return;
    }
    if (key == PFK_CROSS) {
        switch (p->vpn_tab) {
        case VPN_TAB_STATUS:
            vpn_toggle(a);
            break;
        case VPN_TAB_PEERS:
            if (st.vpn.peer_count) p->vpn_modal = VPN_MODAL_PEER;
            break;
        case VPN_TAB_TRAFFIC:
            p->vpn_modal = VPN_MODAL_TEST;
            break;
        case VPN_TAB_CONFIG:
            p->vpn_modal = VPN_MODAL_PUBLIC_KEY;
            break;
        default: break;
        }
    }
}
