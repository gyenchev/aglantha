/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "model/diag.h"

#include "base/str.h"

void pf_diag_settings(DiagSettings *out, const Settings *s)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!s) return;
    out->theme = s->theme;
    out->ui_size = s->ui_size;
    out->cpu_mhz = s->cpu_mhz;
    out->logging = s->logging ? 1 : 0;
    out->cache_mb = s->cache_mb;
    out->bitrate_kbps = s->bitrate_kbps;
    out->video_buffer = s->video_buffer;
    out->video_cache_mb = s->video_cache_mb;
    out->seek_repeat_ms = s->seek_repeat_ms;
    out->sub_render = s->sub_render;
    out->sub_size = s->sub_size;
    out->sub_position = s->sub_position;
    out->sub_outline = s->sub_outline ? 1 : 0;
    out->sub_background = s->sub_background ? 1 : 0;
    out->sub_delay_ms = s->sub_delay_ms;
    out->audio_boost_db = s->audio_boost_db;
    out->vpn_enabled = s->vpn_enabled ? 1 : 0;
    out->network_profile = s->network_profile;
    out->sort_mode = s->sort_mode;
    out->filter_mode = s->filter_mode;
    out->library_view = s->library_view;
    out->library_titles = s->library_titles ? 1 : 0;
    out->home_libraries = s->home_libraries ? 1 : 0;
    out->home_resume = s->home_resume ? 1 : 0;
    out->home_nextup = s->home_nextup ? 1 : 0;
    out->home_latest = s->home_latest ? 1 : 0;
}

static void diag_log_line(PfStr *b, const char *log_tail)
{
    const char *cursor = log_tail;
    char line[240];
    int n = 0;
    pf_str_put(b, "\nlog tail (logging was on)\n");
    while (pf_line_next(&cursor, line, sizeof(line)) && n < 80) {
        pf_str_printf(b, "  %s\n", line);
        n++;
    }
    if (n == 0) pf_str_put(b, "  (empty)\n");
}

size_t pf_diag_build(char *out, size_t cap, const DiagInfo *info)
{
    PfStr b;
    char size1[32], size2[32], size3[32], size4[32];
    unsigned long long total;

    if (!out || cap == 0) return 0;
    out[0] = 0;
    if (!info) return 0;
    pf_str_init(&b, out, cap);

    pf_format_size(size1, sizeof(size1), info->mem_free);
    pf_format_size(size2, sizeof(size2), info->mem_largest);
    pf_format_size(size3, sizeof(size3), info->cache.poster_bytes);
    pf_format_size(size4, sizeof(size4), info->cache.poster_max);

    pf_str_put(&b, "Aglantha support bundle\n");
    pf_str_printf(&b, "generated (unix): %llu\n",
                  (unsigned long long)info->generated_unix);
    pf_str_printf(&b, "app: Aglantha %s\n",
                  info->app_version ? info->app_version : "?");
    pf_str_printf(&b, "build: %s\n",
                  info->build_info ? info->build_info : "?");
    pf_str_printf(&b, "platform: %s\n",
                  info->platform ? info->platform : "?");
    pf_str_printf(&b, "device id: %s\n",
                  info->device_id && info->device_id[0] ? info->device_id : "(none)");
    pf_str_printf(&b, "threads: %d\n", info->threads);
    pf_str_printf(&b, "uptime: %lu s\n", (unsigned long)info->uptime_s);
    pf_str_printf(&b, "frame: %d ms (max %d) at %d FPS\n", info->frame_ms,
                  info->frame_ms_max, info->fps);
    pf_str_printf(&b, "memory: free %s, largest %s, heap %llu KB, heap peak %llu KB\n",
                  size1, size2, info->heap_now / 1024ull,
                  info->heap_peak / 1024ull);
    pf_str_printf(&b, "server: %s %s\n",
                  info->server_name && info->server_name[0] ? info->server_name
                                                            : "Jellyfin",
                  info->server_version ? info->server_version : "");
    pf_str_printf(&b,
                  "network: wi-fi %s, vpn %s, peers %d, rx %llu B, tx %llu B\n",
                  info->net.wifi ? info->net.wifi : "unknown",
                  info->net.vpn_enabled
                      ? (info->net.vpn_up
                             ? "up"
                             : (info->net.vpn_state && info->net.vpn_state[0]
                                    ? info->net.vpn_state
                                    : "enabled"))
                      : "off",
                  info->net.peers,
                  (unsigned long long)info->net.rx_bytes,
                  (unsigned long long)info->net.tx_bytes);
    total = (unsigned long long)info->cache.playback_bytes;
    pf_str_printf(&b,
                  "cache: posters %d entries, %s of %s, %d hits, %d misses; "
                  "playback %llu B of %lu B\n",
                  info->cache.poster_entries, size3, size4,
                  info->cache.poster_hits, info->cache.poster_misses, total,
                  (unsigned long)info->cache.playback_max);
    pf_str_printf(&b,
                  "settings: theme %d, ui_size %d, cpu %d MHz, logging %d, "
                  "poster_cache %d MB\n",
                  info->cfg.theme, info->cfg.ui_size, info->cfg.cpu_mhz,
                  info->cfg.logging, info->cfg.cache_mb);
    pf_str_printf(&b,
                  "playback: bitrate %d kbps, buffer %d, cache %d MB, "
                  "seek_repeat %d ms, audio_boost %d dB\n",
                  info->cfg.bitrate_kbps, info->cfg.video_buffer,
                  info->cfg.video_cache_mb, info->cfg.seek_repeat_ms,
                  info->cfg.audio_boost_db);
    pf_str_printf(&b,
                  "subtitles: render %d, size %d, position %d, outline %d, "
                  "background %d, delay %d ms\n",
                  info->cfg.sub_render, info->cfg.sub_size,
                  info->cfg.sub_position, info->cfg.sub_outline,
                  info->cfg.sub_background, info->cfg.sub_delay_ms);
    pf_str_printf(&b,
                  "library: sort %d, filter %d, view %d, titles %d; "
                  "home %d/%d/%d/%d\n",
                  info->cfg.sort_mode, info->cfg.filter_mode,
                  info->cfg.library_view, info->cfg.library_titles,
                  info->cfg.home_libraries, info->cfg.home_resume,
                  info->cfg.home_nextup, info->cfg.home_latest);
    pf_str_printf(&b, "vpn: enabled %d, network_profile %d\n",
                  info->cfg.vpn_enabled, info->cfg.network_profile);
    pf_str_put(&b,
               "redaction: no password, no session token, no WLAN MAC, "
               "no authenticated URLs\n");

    if (info->log_tail) diag_log_line(&b, info->log_tail);

    if (b.overflow) {
        /* Make a truncated report obvious instead of ending mid-line. */
        static const char marker[] = "\n[bundle truncated]\n";
        size_t mlen = sizeof(marker) - 1;
        if (b.len + mlen < cap) {
            memcpy(out + b.len, marker, mlen + 1);
            b.len += mlen;
        } else if (b.len >= mlen) {
            memcpy(out + b.len - mlen, marker, mlen);
            out[b.len] = 0;
        }
    }
    return b.len;
}
