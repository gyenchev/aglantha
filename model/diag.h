/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Support-bundle text builder.  It only formats a curated set of values, so
 * passwords, the session token, the WLAN MAC and authenticated URLs cannot
 * reach the file by accident.  The worker writes the result to the card. */
#ifndef MODEL_DIAG_H
#define MODEL_DIAG_H

#include "base/base.h"
#include "model/settings.h"

#define DIAG_BUNDLE_MAX 12288

/* The settings worth attaching to a report.  Deliberately no conn fields:
 * server host/port, user and anything credential-shaped stay out. */
typedef struct DiagSettings {
    int theme;
    int ui_size;
    int cpu_mhz;
    int logging;
    int cache_mb;
    int bitrate_kbps;
    int video_buffer;
    int video_cache_mb;
    int seek_repeat_ms;
    int sub_render;
    int sub_size;
    int sub_position;
    int sub_outline;
    int sub_background;
    int sub_delay_ms;
    int audio_boost_db;
    int vpn_enabled;
    int network_profile;
    int sort_mode;
    int filter_mode;
    int library_view;
    int library_titles;
    int home_libraries;
    int home_resume;
    int home_nextup;
    int home_latest;
} DiagSettings;

typedef struct DiagNet {
    const char *wifi;          /* "connected", "down", "connecting", "failed" */
    const char *vpn_state;
    int vpn_enabled;
    int vpn_up;
    int peers;
    unsigned long long rx_bytes;
    unsigned long long tx_bytes;
    unsigned long vpn_handshake_age_s;
} DiagNet;

typedef struct DiagCache {
    int      poster_entries;
    uint32_t poster_bytes;
    uint32_t poster_max;
    int      poster_hits;
    int      poster_misses;
    uint32_t playback_bytes;
    uint32_t playback_max;
} DiagCache;

typedef struct DiagInfo {
    const char *app_version;
    const char *build_info;
    const char *platform;
    const char *device_id;
    uint64_t    generated_unix;

    uint32_t mem_free;
    uint32_t mem_largest;
    unsigned long long heap_now;
    unsigned long long heap_peak;
    int      threads;
    uint32_t uptime_s;

    int frame_ms;
    int frame_ms_max;
    int fps;

    const char *server_name;
    const char *server_version;   /* Jellyfin server version, not ours */

    DiagSettings cfg;
    DiagNet      net;
    DiagCache    cache;

    /* NULL when logging is disabled: the log tail is only attached when the
     * user turned logging on. */
    const char *log_tail;
} DiagInfo;

/* Copies only the non-secret preference fields. */
void pf_diag_settings(DiagSettings *out, const Settings *s);

/* Formats the bundle into `out` (always NUL-terminated when cap > 0) and
 * returns the number of bytes written, excluding the NUL. */
size_t pf_diag_build(char *out, size_t cap, const DiagInfo *info);

#endif
