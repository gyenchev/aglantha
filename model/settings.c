/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "model/settings.h"
#include "base/secret.h"
#include "base/log.h"
#include "port/port.h"

void settings_defaults(Settings *s)
{
    memset(s, 0, sizeof(*s));
    pf_conn_defaults(&s->conn);
    s->theme = PF_THEME_NIGHT;
    s->logging = 0;
    s->cpu_mhz = 222;
    s->boost_mhz = 333;
    s->remember_password = 1;
    s->home_libraries = 1;
    s->home_resume = 1;
    s->home_nextup = 1;
    s->home_latest = 1;
    s->sort_mode = PF_SORT_NAME;
    s->filter_mode = PF_FILTER_ALL;
    s->library_titles = 1;
    s->library_view = 0;
    s->cache_mb = 32;
    s->bitrate_kbps = 2800;
    s->video_buffer = PF_BUFFER_RAM;
    s->video_cache_mb = 512;
    s->seek_repeat_ms = 200;
    s->sub_render = PF_SUB_RENDER_SERVER;
    s->sub_size = PF_SUB_SIZE_MEDIUM;
    s->sub_position = PF_SUB_POS_BOTTOM;
    s->sub_outline = 1;
    s->sub_background = 0;
    s->sub_delay_ms = 0;
    s->audio_boost_db = 0;
    s->autoplay_next = 0;
    s->ui_size = 0;
    s->ui_font[0] = 0;
    s->vpn_enabled = 0;
    s->network_profile = 0;
    pf_strlcpy(s->audio_lang, "", sizeof(s->audio_lang));
    pf_strlcpy(s->sub_lang, "off", sizeof(s->sub_lang));
}

void settings_ensure_device_id(Settings *s)
{
    if (s->device_id[0]) return;
    snprintf(s->device_id, sizeof(s->device_id), "aglantha-%08x%08x",
             (unsigned)port_random(), (unsigned)port_random());
    s->dirty = 1;
}

void settings_set_conn(Settings *s, const PfConnConfig *c)
{
    s->conn = *c;
    s->dirty = 1;
}

PfResult settings_load(Settings *s, const char *path)
{
    PfPrefs p;
    const char *v;
    settings_defaults(s);
    pf_prefs_clear(&p);
    if (pf_prefs_load(&p, path) != PF_OK) {
        settings_ensure_device_id(s);
        return PF_E_NOTFOUND;
    }
    pf_conn_from_prefs(&s->conn, &p);
    s->conn.server_name[0] = 0;
    pf_strlcpy(s->conn.server_name, pf_prefs_get(&p, "server_name", ""), sizeof(s->conn.server_name));
    pf_strlcpy(s->token, pf_prefs_get(&p, "token", ""), sizeof(s->token));
    pf_strlcpy(s->user_id, pf_prefs_get(&p, "user_id", ""), sizeof(s->user_id));
    pf_strlcpy(s->server_version, pf_prefs_get(&p, "server_version", ""), sizeof(s->server_version));
    pf_strlcpy(s->device_id, pf_prefs_get(&p, "device_id", ""), sizeof(s->device_id));
    pf_strlcpy(s->conn.device_name, pf_prefs_get(&p, "device_name", "PSP"), sizeof(s->conn.device_name));

    s->theme = pf_prefs_get_int(&p, "theme", s->theme);
    s->logging = pf_prefs_get_int(&p, "logging", s->logging);
    s->cpu_mhz = pf_prefs_get_int(&p, "cpu_mhz", s->cpu_mhz);
    s->boost_mhz = pf_prefs_get_int(&p, "boost_mhz", s->boost_mhz);
    s->remember_password = pf_prefs_get_int(&p, "remember_password", s->remember_password);
    s->home_libraries = pf_prefs_get_int(&p, "home_libraries", s->home_libraries);
    s->home_resume = pf_prefs_get_int(&p, "home_resume", s->home_resume);
    s->home_nextup = pf_prefs_get_int(&p, "home_nextup", s->home_nextup);
    s->home_latest = pf_prefs_get_int(&p, "home_latest", s->home_latest);
    s->sort_mode = pf_prefs_get_int(&p, "sort_mode", s->sort_mode);
    s->filter_mode = pf_prefs_get_int(&p, "filter_mode", s->filter_mode);
    s->library_titles = pf_prefs_get_int(&p, "library_titles", s->library_titles);
    s->library_view = pf_prefs_get_int(&p, "library_view", s->library_view);
    s->cache_mb = pf_prefs_get_int(&p, "cache_mb", s->cache_mb);
    s->bitrate_kbps = pf_prefs_get_int(&p, "bitrate_kbps", s->bitrate_kbps);
    s->video_buffer = pf_prefs_get_int(&p, "video_buffer", s->video_buffer);
    s->video_cache_mb = pf_prefs_get_int(&p, "video_cache_mb", s->video_cache_mb);
    s->seek_repeat_ms = pf_prefs_get_int(&p, "seek_repeat_ms", s->seek_repeat_ms);
    s->sub_render = pf_prefs_get_int(&p, "sub_render", s->sub_render);
    s->sub_size = pf_prefs_get_int(&p, "sub_size", s->sub_size);
    s->sub_position = pf_prefs_get_int(&p, "sub_position", s->sub_position);
    s->sub_outline = pf_prefs_get_int(&p, "sub_outline", s->sub_outline);
    s->sub_background = pf_prefs_get_int(&p, "sub_background", s->sub_background);
    s->sub_delay_ms = pf_prefs_get_int(&p, "sub_delay_ms", s->sub_delay_ms);
    s->audio_boost_db = pf_prefs_get_int(&p, "audio_boost_db",
                                         s->audio_boost_db);
    /* Keep a hand-edited file on one of the offered steps. */
    if (s->audio_boost_db < 0) s->audio_boost_db = 0;
    if (s->audio_boost_db > 18) s->audio_boost_db = 18;
    s->audio_boost_db -= s->audio_boost_db % 3;
    s->autoplay_next = pf_prefs_get_int(&p, "autoplay_next", s->autoplay_next);
    s->ui_size = pf_prefs_get_int(&p, "ui_size", s->ui_size);
    pf_strlcpy(s->ui_font, pf_prefs_get(&p, "ui_font", ""), sizeof(s->ui_font));
    s->vpn_enabled = pf_prefs_get_int(&p, "vpn_enabled", s->vpn_enabled);
    s->network_profile = pf_prefs_get_int(&p, "network_profile", s->network_profile);
    if (s->network_profile < 0 || s->network_profile > 8) s->network_profile = 0;
    pf_strlcpy(s->audio_lang, pf_prefs_get(&p, "audio_lang", ""), sizeof(s->audio_lang));
    pf_strlcpy(s->sub_lang, pf_prefs_get(&p, "sub_lang", "off"), sizeof(s->sub_lang));
    s->setup_done = pf_prefs_get_int(&p, "setup_done", 0);
    if (s->conn.port <= 0) s->conn.port = 8096;
    if (!s->remember_password) s->conn.password[0] = 0;
    if (!s->conn.device_name[0]) pf_strlcpy(s->conn.device_name, "PSP", sizeof(s->conn.device_name));
    if (!s->device_id[0]) settings_ensure_device_id(s);
    {
        /* Credentials live in settings.txt.secrets, sealed with this console's
         * identity.  A settings.txt from an older build still holds them in
         * plain text; move them over and rewrite the file without them. */
        char secpath[400];
        PfSecrets sec;
        int had_plain = s->conn.password[0] || s->token[0];
        memset(&sec, 0, sizeof(sec));
        pf_secret_path(path, secpath, sizeof(secpath));
        switch (pf_secret_load(secpath, &sec)) {
        case PF_OK:
            pf_strlcpy(s->conn.password, sec.password, sizeof(s->conn.password));
            pf_strlcpy(s->token, sec.token, sizeof(s->token));
            if (!s->remember_password) s->conn.password[0] = 0;
            memset(&sec, 0, sizeof(sec));
            break;
        case PF_E_NOTFOUND:
            if (had_plain) {
                pf_strlcpy(sec.password, s->conn.password, sizeof(sec.password));
                pf_strlcpy(sec.token, s->token, sizeof(sec.token));
                if (pf_secret_save(secpath, &sec) == PF_OK) {
                    pf_prefs_erase(&p, "password");
                    pf_prefs_erase(&p, "token");
                    if (pf_prefs_save(&p, path) == PF_OK)
                        pf_logf("secrets: moved credentials out of settings.txt");
                }
                memset(&sec, 0, sizeof(sec));
            }
            break;
        case PF_E_UNSUPPORTED:
            pf_logf("secrets: no hardware id; credentials not persisted");
            s->conn.password[0] = 0;
            s->token[0] = 0;
            s->secrets_locked = 1;
            break;
        default:
            pf_logf("secrets: cannot open %s; credentials cleared", secpath);
            s->conn.password[0] = 0;
            s->token[0] = 0;
            s->secrets_locked = 1;
            break;
        }
    }
    s->dirty = 0;
    (void)v;
    return PF_OK;
}

PfResult settings_save(Settings *s, const char *path)
{
    PfPrefs p;
    if (!s || !path) return PF_E_ARG;
    settings_ensure_device_id(s);
    pf_prefs_clear(&p);
    pf_conn_to_prefs(&s->conn, &p, 0);
    pf_prefs_erase(&p, "password");
    pf_prefs_set(&p, "server_name", s->conn.server_name);
    pf_prefs_set(&p, "user_id", s->user_id);
    pf_prefs_set(&p, "server_version", s->server_version);
    pf_prefs_set(&p, "device_id", s->device_id);
    pf_prefs_set_int(&p, "theme", s->theme);
    pf_prefs_set_int(&p, "logging", s->logging);
    pf_prefs_set_int(&p, "cpu_mhz", s->cpu_mhz);
    pf_prefs_set_int(&p, "boost_mhz", s->boost_mhz);
    pf_prefs_set_int(&p, "remember_password", s->remember_password);
    pf_prefs_set_int(&p, "home_libraries", s->home_libraries);
    pf_prefs_set_int(&p, "home_resume", s->home_resume);
    pf_prefs_set_int(&p, "home_nextup", s->home_nextup);
    pf_prefs_set_int(&p, "home_latest", s->home_latest);
    pf_prefs_set_int(&p, "sort_mode", s->sort_mode);
    pf_prefs_set_int(&p, "filter_mode", s->filter_mode);
    pf_prefs_set_int(&p, "library_titles", s->library_titles);
    pf_prefs_set_int(&p, "library_view", s->library_view);
    pf_prefs_set_int(&p, "cache_mb", s->cache_mb);
    pf_prefs_set_int(&p, "bitrate_kbps", s->bitrate_kbps);
    pf_prefs_set_int(&p, "video_buffer", s->video_buffer);
    pf_prefs_set_int(&p, "video_cache_mb", s->video_cache_mb);
    pf_prefs_set_int(&p, "seek_repeat_ms", s->seek_repeat_ms);
    pf_prefs_set_int(&p, "sub_render", s->sub_render);
    pf_prefs_set_int(&p, "sub_size", s->sub_size);
    pf_prefs_set_int(&p, "sub_position", s->sub_position);
    pf_prefs_set_int(&p, "sub_outline", s->sub_outline);
    pf_prefs_set_int(&p, "sub_background", s->sub_background);
    pf_prefs_set_int(&p, "sub_delay_ms", s->sub_delay_ms);
    pf_prefs_set_int(&p, "audio_boost_db", s->audio_boost_db);
    pf_prefs_set_int(&p, "autoplay_next", s->autoplay_next);
    pf_prefs_set_int(&p, "ui_size", s->ui_size);
    pf_prefs_set(&p, "ui_font", s->ui_font);
    pf_prefs_set_int(&p, "vpn_enabled", s->vpn_enabled);
    pf_prefs_set_int(&p, "network_profile", s->network_profile);
    pf_prefs_set(&p, "audio_lang", s->audio_lang);
    pf_prefs_set(&p, "sub_lang", s->sub_lang);
    pf_prefs_set_int(&p, "setup_done", s->setup_done);
    if (pf_prefs_save(&p, path) != PF_OK) return PF_E_IO;
    {
        char secpath[400];
        PfSecrets sec;
        memset(&sec, 0, sizeof(sec));
        if (s->remember_password)
            pf_strlcpy(sec.password, s->conn.password, sizeof(sec.password));
        pf_strlcpy(sec.token, s->token, sizeof(sec.token));
        pf_secret_path(path, secpath, sizeof(secpath));
        if (s->secrets_locked && !sec.password[0] && !sec.token[0]) {
            /* Nothing new to store and the old file may still be readable on
             * the console that owns it: leave it alone. */
        } else if (pf_secret_save(secpath, &sec) == PF_OK) {
            s->secrets_locked = 0;
        } else {
            pf_logf("secrets: cannot write %s", secpath);
        }
        memset(&sec, 0, sizeof(sec));
    }
    s->dirty = 0;
    return PF_OK;
}

const char *settings_sort_name(int mode)
{
    switch (mode) {
    case PF_SORT_DATE:   return "Date added";
    case PF_SORT_RATING: return "Rating";
    default:             return "Name";
    }
}

const char *settings_filter_name(int mode)
{
    switch (mode) {
    case PF_FILTER_UNWATCHED: return "Unwatched";
    case PF_FILTER_FAVORITES: return "Favourites";
    default:                  return "All";
    }
}

const char *settings_theme_name(int theme)
{
    switch (theme) {
    case PF_THEME_MIDNIGHT: return "Midnight";
    case PF_THEME_CONTRAST: return "High contrast";
    default:                return "Night";
    }
}

const char *settings_buffer_name(int mode)
{
    return mode == PF_BUFFER_SD ? "SD card" : "RAM";
}

const char *settings_sub_render_name(int mode)
{
    return mode == PF_SUB_RENDER_LOCAL ? "Local render" : "Server burn-in";
}

const char *settings_sub_size_name(int size)
{
    switch (size) {
    case PF_SUB_SIZE_SMALL: return "Small";
    case PF_SUB_SIZE_LARGE: return "Large";
    case PF_SUB_SIZE_HUGE:  return "Huge";
    default:                return "Medium";
    }
}

const char *settings_sub_pos_name(int pos)
{
    switch (pos) {
    case PF_SUB_POS_MIDDLE: return "Middle";
    case PF_SUB_POS_TOP:    return "Top";
    default:                return "Bottom";
    }
}

int settings_sub_style_shown(const Settings *s)
{
    return s && s->sub_render == PF_SUB_RENDER_LOCAL;
}

const int pf_audio_boost_steps[PF_AUDIO_BOOST_COUNT] = { 0, 3, 6, 9, 12, 15, 18 };

const char *settings_boost_name(int db)
{
    switch (db) {
    case 3:  return "+3 dB";
    case 6:  return "+6 dB";
    case 9:  return "+9 dB";
    case 12: return "+12 dB";
    case 15: return "+15 dB";
    case 18: return "+18 dB";
    default: return "Off";
    }
}
