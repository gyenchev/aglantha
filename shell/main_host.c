/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <strings.h>
/* Host simulator: runs the same portable app and UI as the PSP build, with
 * scripted input and PPM screenshots.  Used for UI work and end-to-end tests.
 * It is not part of the EBOOT. */
#include "app/app.h"
#include "base/log.h"
#include "base/mem.h"
#include "jelly/trickplay.h"
#include "page/page.h"
#include "port/host_api.h"
#include "port/port.h"
#include "view/font.h"
#include "view/text.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static App g_app;
static int g_force_vpn_page;
static const char *g_mock_player;
#define MAX_CMDS 512

typedef struct Cmd {
    char op[16];
    char key[16];
    char key2[16];
    char path[256];
    char text[128];
    char pred[160];
    int  n;
    int  mx, my;
} Cmd;

static Cmd g_cmds[MAX_CMDS];
static int g_ncmds;

static PfKey key_from_name(const char *name)
{
    if (!strcasecmp(name, "up")) return PFK_UP;
    if (!strcasecmp(name, "down")) return PFK_DOWN;
    if (!strcasecmp(name, "left")) return PFK_LEFT;
    if (!strcasecmp(name, "right")) return PFK_RIGHT;
    if (!strcasecmp(name, "cross") || !strcasecmp(name, "x")) return PFK_CROSS;
    if (!strcasecmp(name, "circle") || !strcasecmp(name, "o")) return PFK_CIRCLE;
    if (!strcasecmp(name, "square")) return PFK_SQUARE;
    if (!strcasecmp(name, "triangle")) return PFK_TRIANGLE;
    if (!strcasecmp(name, "l")) return PFK_L;
    if (!strcasecmp(name, "r")) return PFK_R;
    if (!strcasecmp(name, "start")) return PFK_START;
    if (!strcasecmp(name, "select")) return PFK_SELECT;
    return PFK_COUNT;
}

static int load_script(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[512];
    if (!f) return 0;
    while (fgets(line, sizeof(line), f) && g_ncmds < MAX_CMDS) {
        Cmd *c = &g_cmds[g_ncmds];
        char *p = line;
        memset(c, 0, sizeof(*c));
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p || *p == '#') continue;
        if (sscanf(p, "%15s", c->op) != 1) continue;
        if (!strcmp(c->op, "wait") || !strcmp(c->op, "frames")) {
            if (sscanf(p, "%*s %d", &c->n) != 1) c->n = 1;
        } else if (!strcmp(c->op, "sleep")) {
            if (sscanf(p, "%*s %d", &c->n) != 1) c->n = 100;
        } else if (!strcmp(c->op, "tap")) {
            if (sscanf(p, "%*s %15s", c->key) != 1) continue;
        } else if (!strcmp(c->op, "hold")) {
            if (sscanf(p, "%*s %15s %d", c->key, &c->n) != 2) c->n = 1;
        } else if (!strcmp(c->op, "chord")) {
            if (sscanf(p, "%*s %15s %15s", c->key, c->key2) != 2) continue;
        } else if (!strcmp(c->op, "suspend") || !strcmp(c->op, "resume")) {
            /* handled in the runner */
        } else if (!strcmp(c->op, "shot")) {
            if (sscanf(p, "%*s %255s", c->path) != 1) continue;
        } else if (!strcmp(c->op, "state")) {
            if (sscanf(p, "%*s %255s", c->path) != 1) continue;
        } else if (!strcmp(c->op, "waitfor")) {
            c->n = 15000;
            if (sscanf(p, "%*s %159s %d", c->pred, &c->n) < 1) continue;
            if (c->n < 0) c->n = 0;
        } else if (!strcmp(c->op, "assert")) {
            if (sscanf(p, "%*s %159s", c->pred) != 1) continue;
        } else if (!strcmp(c->op, "osk")) {
            /* The host OSK is the AGLANTHA_OSK_TEXT seam; this feeds it. */
            if (sscanf(p, " %*s %127[^\n]", c->text) != 1) c->text[0] = 0;
        } else if (!strcmp(c->op, "analog")) {
            if (sscanf(p, "%*s %d %d %d", &c->mx, &c->my, &c->n) != 3) continue;
        } else if (!strcmp(c->op, "vol")) {
            if (sscanf(p, "%*s %15s", c->key) != 1) continue;
            c->n = !strcmp(c->key, "down") ? -1 : 1;
        } else if (!strcmp(c->op, "mute")) {
            if (sscanf(p, "%*s %15s", c->key) != 1) continue;
            c->n = !strcmp(c->key, "on") ? 1 : 0;
        } else if (!strcmp(c->op, "net")) {
            if (sscanf(p, "%*s %15s", c->key) != 1) continue;
            c->n = !strcmp(c->key, "up") ? PORT_NET_CONNECTED : PORT_NET_DOWN;
        } else if (!strcmp(c->op, "quit")) {
            /* handled in the runner */
        } else {
            continue;
        }
        g_ncmds++;
    }
    fclose(f);
    return g_ncmds;
}

/* ------------------------------------------------------------ state query */
static const char *load_name(LoadState s)
{
    switch (s) {
    case LOAD_IDLE: return "idle";
    case LOADING: return "loading";
    case LOADED: return "loaded";
    case ERROR: return "error";
    default: return "unknown";
    }
}

static const char *video_name(int s)
{
    switch (s) {
    case 0: return "idle";
    case 1: return "buffering";
    case 2: return "playing";
    case 3: return "finished";
    case 4: return "failed";
    default: return "unknown";
    }
}

static const char *osd_sel_name(int s)
{
    switch (s) {
    case PF_OSD_REW30: return "rew30";
    case PF_OSD_REW10: return "rew10";
    case PF_OSD_PLAY: return "play";
    case PF_OSD_FWD10: return "fwd10";
    case PF_OSD_FWD30: return "fwd30";
    case PF_OSD_SUBS: return "subs";
    case PF_OSD_VIDEO: return "video";
    default: return "unknown";
    }
}

static const char *osd_panel_name(int p)
{
    switch (p) {
    case PF_OSD_PANEL_NONE: return "none";
    case PF_OSD_PANEL_SUBS: return "subs";
    case PF_OSD_PANEL_VIDEO: return "video";
    case PF_OSD_PANEL_INFO: return "info";
    case PF_OSD_PANEL_CHAPTERS: return "chapters";
    default: return "unknown";
    }
}

static const char *net_name(PortNetState s)
{
    switch (s) {
    case PORT_NET_DOWN: return "down";
    case PORT_NET_CONNECTED: return "connected";
    case PORT_NET_CONNECTING: return "connecting";
    case PORT_NET_FAILED: return "failed";
    default: return "unknown";
    }
}

static uint32_t large_kind_bytes(PortMemKind kind, int *count_out)
{
    PortMemUse uses[PORT_MEM_KIND_COUNT];
    uint32_t bytes = 0;
    int n = port_mem_blocks(uses, PORT_MEM_KIND_COUNT);
    int i;
    if (count_out) *count_out = n;
    if (n > PORT_MEM_KIND_COUNT) n = PORT_MEM_KIND_COUNT;
    for (i = 0; i < n; i++)
        if (uses[i].kind == kind) bytes += uses[i].bytes;
    return bytes;
}

/* Formats one named value for predicates and state dumps.  Returns 0 when the
 * key is unknown. */
static int state_value(App *a, const char *key, char *out, size_t cap)
{
    Page *p = a ? app_page(a) : NULL;
    ItemDetail *d = a ? &a->detail : NULL;
    uint32_t freemem = 0, maxblock = 0;
    int count = 0;

    if (!a || !key || !out || cap == 0) return 0;
    out[0] = 0;
#define S(...) do { snprintf(out, cap, __VA_ARGS__); return 1; } while (0)
    if (!strcmp(key, "page")) S("%s", p ? app_page_name(p->id) : "none");
    if (!strcmp(key, "page.title")) S("%s", p ? p->title : "");
    if (!strcmp(key, "page.load")) S("%s", p ? load_name(p->load) : "idle");
    if (!strcmp(key, "page.error")) S("%s", p ? p->err : "");
    if (!strcmp(key, "page.depth")) S("%d", a->depth);
    if (!strcmp(key, "home")) S("%s", load_name(a->home_state));
    if (!strcmp(key, "home.loaded")) S("%d", a->home_state == LOADED);
    if (!strcmp(key, "home.error")) S("%d", a->home_state == ERROR);
    if (!strcmp(key, "home.libraries")) S("%d", a->home.library_count);
    if (!strcmp(key, "home.resume")) S("%d", a->home.resume_count);
    if (!strcmp(key, "home.nextup")) S("%d", a->home.nextup_count);
    if (!strcmp(key, "home.latest")) S("%d", a->home.latest_count);
    if (!strcmp(key, "home.sections"))
        S("%d", a->home.library_count > 0 ? page_home_section_count(a) : 0);
    if (!strcmp(key, "library")) S("%s", load_name(a->list_state));
    if (!strcmp(key, "library.loaded"))
        S("%d", p && p->id == PAGE_LIBRARY && p->load == LOADED &&
                a->list_state == LOADED);
    if (!strcmp(key, "library.items")) S("%d", a->list.count);
    if (!strcmp(key, "library.total")) S("%d", a->list.total);
    if (!strcmp(key, "detail")) S("%s", load_name(a->detail_state));
    if (!strcmp(key, "detail.loaded"))
        S("%d", p && p->id == PAGE_DETAIL && p->load == LOADED &&
                d->item.id[0] != 0);
    if (!strcmp(key, "detail.id")) S("%s", d->item.id);
    if (!strcmp(key, "detail.name")) S("%s", d->item.name);
    if (!strcmp(key, "detail.tracks")) S("%d", d->track_count);
    if (!strcmp(key, "detail.actions"))
        S("%d", p && p->id == PAGE_DETAIL && p->load == LOADED
                     ? page_detail_action_count(a) : 0);
    if (!strcmp(key, "search")) S("%s", load_name(a->search_state));
    if (!strcmp(key, "search.loaded"))
        S("%d", p && p->id == PAGE_SEARCH && p->load == LOADED);
    if (!strcmp(key, "search.items")) S("%d", a->search.count);
    if (!strcmp(key, "search.total")) S("%d", a->search.total);
    if (!strcmp(key, "auth")) S("%s", load_name(a->auth_state));
    if (!strcmp(key, "auth.error")) S("%s", a->auth_err);
    if (!strcmp(key, "auth.loaded")) S("%d", a->auth_state == LOADED);
    if (!strcmp(key, "playback")) S("%s", video_name(a->video_state));
    if (!strcmp(key, "video")) S("%s", video_name(a->video_state));
    if (!strcmp(key, "playback.load")) S("%s", load_name(a->playback_state));
    if (!strcmp(key, "playback.error")) S("%s", a->video_err);
    if (!strcmp(key, "playback.status")) S("%s", a->status);
    if (!strcmp(key, "player.page")) S("%d", p && p->id == PAGE_PLAYER);
    if (!strcmp(key, "player.item")) S("%s", a->player_item.id);
    if (!strcmp(key, "player.name")) S("%s", a->player_item.name);
    if (!strcmp(key, "player.session")) S("%s", a->playback.play_session_id);
    if (!strcmp(key, "player.media_source")) S("%s", a->playback.media_source_id);
    if (!strcmp(key, "player.width")) S("%d", a->playback.width);
    if (!strcmp(key, "player.height")) S("%d", a->playback.height);
    if (!strcmp(key, "player.direct")) S("%d", a->playback.direct);
    if (!strcmp(key, "player.video_codec")) S("%s", a->playback.video_codec);
    if (!strcmp(key, "player.audio_codec")) S("%s", a->playback.audio_codec);
    if (!strcmp(key, "player.frames")) S("%d", a->video_frames);
    if (!strcmp(key, "player.position_ms")) S("%d", a->video_pos_ms);
    if (!strcmp(key, "player.position_ticks")) S("%lld", app_video_position_ticks(a));
    if (!strcmp(key, "player.start_ticks")) S("%lld", a->playback.start_ticks);
    if (!strcmp(key, "player.paused")) S("%d", a->video_paused);
    if (!strcmp(key, "player.osd")) S("%d", a->video_osd);
    if (!strcmp(key, "player.osd_sel")) S("%s", osd_sel_name(a->video_osd_sel));
    if (!strcmp(key, "player.osd_panel"))
        S("%s", osd_panel_name(a->video_osd_panel));
    if (!strcmp(key, "player.sub_local")) S("%d", a->sub_local_active);
    if (!strcmp(key, "player.sub_index")) S("%d", app_player_active_sub(a));
    if (!strcmp(key, "player.sub_loaded")) S("%d", a->subtitle_loaded);
    if (!strcmp(key, "player.sub_loaded_index")) S("%d", a->subtitle_index);
    if (!strcmp(key, "player.sub_cues")) S("%d", a->subtitle.count);
    if (!strcmp(key, "player.sub_pending")) S("%d", a->subtitle_pending);
    if (!strcmp(key, "player.seeking")) S("%d", a->video_seeking);
    if (!strcmp(key, "player.seek_pending")) S("%d", a->video_seek_pending);
    if (!strcmp(key, "player.buffer_valid")) S("%d", a->buffer_valid);
    if (!strcmp(key, "player.buffer_start")) S("%lld", a->buffer_start_ticks);
    if (!strcmp(key, "player.buffer_end")) S("%lld", a->buffer_end_ticks);
    if (!strcmp(key, "cache.used")) S("%u", a->cache_used_bytes);
    if (!strcmp(key, "cache.cap")) S("%u", a->cache_cap_bytes);
    if (!strcmp(key, "detail.resume_prompt"))
        S("%d", p && p->id == PAGE_DETAIL ? p->resume_prompt : 0);
    if (!strcmp(key, "detail.resume_focus"))
        S("%d", p && p->id == PAGE_DETAIL ? p->resume_focus : 0);
    if (!strcmp(key, "detail.position_ticks"))
        S("%lld", d->item.position_ticks);
    if (!strcmp(key, "volume.level")) S("%d", port_volume_get());
    if (!strcmp(key, "volume.boost")) S("%d", a->cfg.audio_boost_db);
    if (!strcmp(key, "volume.muted")) S("%d", a->vol_muted);
    if (!strcmp(key, "volume.ratchet")) S("%d", a->vol_ratchet.ok);
    if (!strcmp(key, "diag.follow")) S("%d", a->diag_follow);
    if (!strcmp(key, "diag.scroll")) S("%d", a->diag_scroll);
    if (!strcmp(key, "diag.max_scroll")) S("%d", a->diag_max_scroll);
    if (!strcmp(key, "player.buffered_ms")) S("%d", a->video_ms);
    if (!strcmp(key, "player.buffer_target")) S("%d", a->video_target);
    if (!strcmp(key, "player.report_active")) S("%d", a->report_active);
    if (!strcmp(key, "player.report_started")) S("%d", a->report_started);
    if (!strcmp(key, "player.report_item")) S("%s", a->report.item_id);
    if (!strcmp(key, "player.error")) S("%s", a->video_err);
    if (!strcmp(key, "decoder.reserved")) S("%d", host_video_reserved());
    if (!strcmp(key, "decoder.active")) S("%d", host_video_active());
    if (!strcmp(key, "large.decoder")) S("%u", large_kind_bytes(PORT_MEM_DECODER, NULL));
    if (!strcmp(key, "large.video")) S("%u", large_kind_bytes(PORT_MEM_VIDEO_WINDOW, NULL));
    if (!strcmp(key, "large.feed")) S("%u", large_kind_bytes(PORT_MEM_SD_FEED, NULL));
    if (!strcmp(key, "large.subtitle")) S("%u", large_kind_bytes(PORT_MEM_SUBTITLE, NULL));
    if (!strcmp(key, "large.music")) S("%u", large_kind_bytes(PORT_MEM_MUSIC, NULL));
    if (!strcmp(key, "large.blocks")) {
        large_kind_bytes(PORT_MEM_DECODER, &count);
        S("%d", count);
    }
    if (!strcmp(key, "large.total")) {
        unsigned long long total = 0;
        int i;
        for (i = 0; i < PORT_MEM_KIND_COUNT; i++)
            total += large_kind_bytes((PortMemKind)i, NULL);
        S("%llu", total);
    }
    if (!strcmp(key, "large.summary")) {
        port_mem_summary(out, cap);
        return 1;
    }
    if (!strcmp(key, "limit.decoder"))
        S("%u", (unsigned)port_mem_kind_limit(PORT_MEM_DECODER));
    if (!strcmp(key, "limit.video"))
        S("%u", (unsigned)port_mem_kind_limit(PORT_MEM_VIDEO_WINDOW));
    if (!strcmp(key, "limit.feed"))
        S("%u", (unsigned)port_mem_kind_limit(PORT_MEM_SD_FEED));
    if (!strcmp(key, "limit.subtitle"))
        S("%u", (unsigned)port_mem_kind_limit(PORT_MEM_SUBTITLE));
    if (!strcmp(key, "limit.music"))
        S("%u", (unsigned)port_mem_kind_limit(PORT_MEM_MUSIC));
    if (!strcmp(key, "memory.free") || !strcmp(key, "memory.largest")) {
        port_memory_info(&freemem, &maxblock);
        S("%u", !strcmp(key, "memory.free") ? freemem : maxblock);
    }
    if (!strcmp(key, "memory.static")) S("%u", port_mem_static_bytes());
    if (!strcmp(key, "memory.heap.current"))
        S("%llu", pf_mem_stats().current_bytes);
    if (!strcmp(key, "memory.heap.peak"))
        S("%llu", pf_mem_stats().peak_bytes);
    if (!strcmp(key, "memory.heap.total"))
        S("%llu", pf_mem_stats().total_bytes);
    if (!strcmp(key, "memory.heap.allocs"))
        S("%llu", pf_mem_stats().allocs);
    if (!strcmp(key, "memory.heap.frees"))
        S("%llu", pf_mem_stats().frees);
    if (!strcmp(key, "threads")) S("%u", port_thread_count());
    if (!strcmp(key, "decode.calls")) S("%u", port_decode_calls());
    if (!strcmp(key, "audio.calls")) S("%u", port_audio_calls());
    if (!strcmp(key, "net")) S("%s", net_name(port_net_state()));
    if (!strcmp(key, "net.down")) S("%d", a->net_down);
    if (!strcmp(key, "net.waiting")) S("%d", a->net_waiting);
    if (!strcmp(key, "connection.host")) S("%s", a->cfg.conn.host);
    if (!strcmp(key, "connection.port")) S("%d", a->cfg.conn.port);
    if (!strcmp(key, "connection.user")) S("%s", a->cfg.conn.user);
    if (!strcmp(key, "connection.server")) S("%s", a->cfg.conn.server_name);
    if (!strcmp(key, "connection.version")) S("%s", a->cfg.server_version);
    if (!strcmp(key, "connection.device")) S("%s", a->cfg.conn.device_name);
    if (!strcmp(key, "connection.device_id")) S("%s", a->cfg.device_id);
    if (!strcmp(key, "connection.token")) S("%d", a->cfg.token[0] != 0);
    if (!strcmp(key, "settings.hidden_count")) {
        int i, n = 0;
        for (i = 0; i < PF_LIBRARY_LIST_MAX; i++)
            if (a->cfg.hidden_libraries[i][0]) n++;
        S("%d", n);
    }
    if (!strcmp(key, "settings.hidden_recent_count")) {
        int i, n = 0;
        for (i = 0; i < PF_LIBRARY_LIST_MAX; i++)
            if (a->cfg.hidden_recent_libraries[i][0]) n++;
        S("%d", n);
    }
    if (!strncmp(key, "settings.hidden.", 16) ||
        !strncmp(key, "settings.hidden_recent.", 23)) {
        int idx = -1;
        if (!strncmp(key, "settings.hidden.", 16)) {
            if (sscanf(key + 16, "%d", &idx) == 1 && idx >= 0 &&
                idx < PF_LIBRARY_LIST_MAX)
                S("%s", a->cfg.hidden_libraries[idx]);
        } else if (sscanf(key + 23, "%d", &idx) == 1 && idx >= 0 &&
                   idx < PF_LIBRARY_LIST_MAX) {
            S("%s", a->cfg.hidden_recent_libraries[idx]);
        }
    }
    if (!strncmp(key, "home.section.", 13)) {
        int idx = -1;
        char kind[16];
        if (sscanf(key + 13, "%d.%15s", &idx, kind) == 2) {
            const Item *items = NULL;
            const char *label = NULL;
            int count = page_home_section_items(a, idx, &items, &label);
            if (!strcmp(kind, "label")) S("%s", count > 0 && label ? label : "");
            if (!strcmp(kind, "count")) S("%d", count);
        }
    }
    if (!strcmp(key, "settings.logging")) S("%d", a->cfg.logging);
    if (!strcmp(key, "settings.ui_font")) S("%s", a->cfg.ui_font);
    if (!strcmp(key, "font.selected")) S("%s", font_selected());
    if (!strcmp(key, "font.default")) S("%s", font_default_name());
    if (!strcmp(key, "font.ascii")) S("%d", font_has_glyph('A'));
    if (!strcmp(key, "font.cyrillic")) S("%d", font_has_glyph(0x0416));
    if (!strcmp(key, "font.choices"))
        S("%d", page_settings_font_choice_count());
    if (!strncmp(key, "font.choice.", 12)) {
        int idx = -1;
        const char *choice;
        if (sscanf(key + 12, "%d", &idx) == 1 && idx >= 0 &&
            idx < page_settings_font_choice_count()) {
            choice = page_settings_font_choice(idx);
            S("%s", choice ? choice : "");
        }
    }
    if (!strcmp(key, "settings.bitrate")) S("%d", a->cfg.bitrate_kbps);
    if (!strcmp(key, "settings.video_buffer"))
        S("%s", a->cfg.video_buffer == PF_BUFFER_SD ? "sd" : "ram");
    if (!strcmp(key, "settings.video_cache")) S("%d", a->cfg.video_cache_mb);
    if (!strcmp(key, "settings.sub_render"))
        S("%s", a->cfg.sub_render == PF_SUB_RENDER_LOCAL ? "local" : "server");
    if (!strcmp(key, "settings.autoplay"))
        S("%s", a->cfg.autoplay_next ? "on" : "off");
    if (!strcmp(key, "settings.theme")) S("%d", a->cfg.theme);
    if (!strcmp(key, "settings.ui_size")) S("%d", a->cfg.ui_size);
    if (!strcmp(key, "settings.cpu")) S("%d", port_cpu_mhz());
    if (!strcmp(key, "settings.debug_overlay")) S("%d", a->cfg.debug_overlay);
    if (!strcmp(key, "settings.tab")) S("%d", a->settings_tab);
    if (!strcmp(key, "settings.tab_focus")) S("%d", a->settings_tab_focus);
    if (!strcmp(key, "settings.focus"))
        S("%d", p && p->id == PAGE_SETTINGS ? p->detail_focus : -1);
    if (!strcmp(key, "log.enabled")) S("%d", pf_log_enabled());
    if (!strcmp(key, "log.dropped")) S("%d", pf_log_dropped());
#undef S
    return 0;
}

static int value_int(const char *s, long long *out)
{
    char *end = NULL;
    long long v;
    if (!s || !*s) return 0;
    v = strtoll(s, &end, 10);
    if (!end || *end != 0) return 0;
    if (out) *out = v;
    return 1;
}

static int eval_predicate(App *a, const char *expr, char *why, size_t whycap)
{
    char key[96], op[4], right[128], actual[256];
    const char *p;
    size_t klen, olen;
    if (!expr || !*expr) {
        snprintf(why, whycap, "empty predicate");
        return -1;
    }
    p = expr;
    while (*p && *p != '=' && *p != '!' && *p != '<' && *p != '>' && *p != '~')
        p++;
    if (!*p) {
        snprintf(why, whycap, "predicate has no operator: %s", expr);
        return -1;
    }
    klen = (size_t)(p - expr);
    if (klen == 0 || klen >= sizeof(key)) {
        snprintf(why, whycap, "bad predicate key: %s", expr);
        return -1;
    }
    memcpy(key, expr, klen);
    key[klen] = 0;
    olen = 1;
    if ((p[0] == '!' || p[0] == '<' || p[0] == '>') && p[1] == '=') olen = 2;
    if (p[0] == '!' && olen == 1) {
        snprintf(why, whycap, "bad predicate operator: %s", expr);
        return -1;
    }
    if (olen >= sizeof(op)) return -1;
    memcpy(op, p, olen);
    op[olen] = 0;
    p += olen;
    if (!*p || strlen(p) >= sizeof(right)) {
        snprintf(why, whycap, "predicate has no right side: %s", expr);
        return -1;
    }
    pf_strlcpy(right, p, sizeof(right));
    if (!state_value(a, key, actual, sizeof(actual))) {
        snprintf(why, whycap, "unknown state key: %s", key);
        return -1;
    }
    if (!strcmp(op, "~"))
        return strstr(actual, right) != NULL;
    if (!strcmp(op, "=") || !strcmp(op, "!=")) {
        long long av, rv;
        int eq;
        if (value_int(actual, &av) && value_int(right, &rv)) eq = av == rv;
        else eq = strcmp(actual, right) == 0;
        return !strcmp(op, "=") ? eq : !eq;
    }
    {
        long long av, rv;
        char rbuf[256];
        const char *rtext = right;
        if (!value_int(actual, &av)) {
            snprintf(why, whycap, "state key %s is not numeric: %s", key, actual);
            return -1;
        }
        if (!value_int(right, &rv)) {
            if (state_value(a, right, rbuf, sizeof(rbuf))) {
                rtext = rbuf;
            } else {
                snprintf(why, whycap, "right side is not numeric: %s", right);
                return -1;
            }
        }
        if (!value_int(rtext, &rv)) {
            snprintf(why, whycap, "right side is not numeric: %s", rtext);
            return -1;
        }
        if (!strcmp(op, ">")) return av > rv;
        if (!strcmp(op, ">=")) return av >= rv;
        if (!strcmp(op, "<")) return av < rv;
        if (!strcmp(op, "<=")) return av <= rv;
    }
    snprintf(why, whycap, "unknown operator: %s", op);
    return -1;
}

static void format_key(App *a, const char *key, char *out, size_t cap)
{
    if (!state_value(a, key, out, cap)) pf_strlcpy(out, "?", cap);
}

static void predicate_failure(App *a, const char *what, const char *expr,
                              const char *why, uint32_t waited_ms)
{
    char key[96], actual[256], ltotal[32], ldec[32], lvid[32];
    const char *p;
    size_t klen;
    char page[32], home[32], library[32], detail[32], auth[32];
    char playback[32], perr[256], lsum[200];
    format_key(a, "page", page, sizeof(page));
    format_key(a, "home", home, sizeof(home));
    format_key(a, "library.loaded", library, sizeof(library));
    format_key(a, "detail.loaded", detail, sizeof(detail));
    format_key(a, "auth", auth, sizeof(auth));
    format_key(a, "playback", playback, sizeof(playback));
    format_key(a, "playback.error", perr, sizeof(perr));
    format_key(a, "large.summary", lsum, sizeof(lsum));
    format_key(a, "large.total", ltotal, sizeof(ltotal));
    format_key(a, "large.decoder", ldec, sizeof(ldec));
    format_key(a, "large.video", lvid, sizeof(lvid));
    fprintf(stderr, "sim: FAIL %s %s", what, expr);
    if (!strcmp(what, "waitfor"))
        fprintf(stderr, " after %u ms", (unsigned)waited_ms);
    fprintf(stderr, "%s%s\n", why && why[0] ? ": " : "", why ? why : "");
    p = strpbrk(expr, "=!<>~");
    klen = p ? (size_t)(p - expr) : strlen(expr);
    if (klen > 0 && klen < sizeof(key)) {
        memcpy(key, expr, klen);
        key[klen] = 0;
        if (state_value(a, key, actual, sizeof(actual))) {
            fprintf(stderr, "sim: actual %s=%s\n", key, actual);
        } else {
            fprintf(stderr, "sim: unknown key %s\n", key);
        }
    }
    fprintf(stderr,
            "sim: state page=%s home=%s library.loaded=%s detail.loaded=%s "
            "auth=%s playback=%s paused=%d frames=%d position_ms=%d "
            "decoder.reserved=%d decoder.active=%d large.total=%s "
            "large.decoder=%s large.video=%s error=%s summary=%s\n",
            page, home, library, detail, auth, playback,
            a->video_paused, a->video_frames, a->video_pos_ms,
            host_video_reserved(), host_video_active(),
            ltotal, ldec, lvid, perr, lsum[0] ? lsum : "?");
}

static int write_state_file(App *a, const char *path)
{
    static const char *keys[] = {
        "page", "page.title", "page.load", "page.error", "page.depth",
        "home", "home.loaded", "home.error", "home.libraries", "home.resume",
        "home.nextup", "home.latest", "home.sections",
        "library", "library.loaded", "library.items", "library.total",
        "detail", "detail.loaded", "detail.id", "detail.name",
        "detail.tracks", "detail.actions",
        "search", "search.loaded", "search.items", "search.total",
        "auth", "auth.error", "auth.loaded",
        "playback", "playback.load", "playback.error", "playback.status",
        "player.page", "player.item", "player.name", "player.session",
        "player.media_source", "player.width", "player.height",
        "player.direct", "player.video_codec", "player.audio_codec",
        "player.frames", "player.position_ms", "player.position_ticks",
        "player.start_ticks", "player.paused", "player.osd", "player.osd_sel",
        "player.osd_panel", "player.sub_local", "player.sub_index",
        "player.sub_loaded", "player.sub_loaded_index", "player.sub_cues",
        "player.sub_pending", "player.seeking", "player.seek_pending",
        "player.buffer_valid", "player.buffer_start", "player.buffer_end",
        "cache.used", "cache.cap", "detail.resume_prompt",
        "detail.resume_focus", "detail.position_ticks", "volume.level",
        "volume.boost", "volume.muted", "volume.ratchet", "diag.follow",
        "diag.scroll", "diag.max_scroll",
        "player.buffered_ms", "player.buffer_target", "player.report_active",
        "player.report_started", "player.report_item", "player.error",
        "decoder.reserved", "decoder.active",
        "large.total", "large.blocks", "large.decoder", "large.video",
        "large.feed", "large.subtitle", "large.music", "large.summary",
        "limit.decoder", "limit.video", "limit.feed", "limit.subtitle",
        "limit.music", "memory.free", "memory.largest", "memory.static",
        "memory.heap.current", "memory.heap.peak", "memory.heap.total",
        "memory.heap.allocs", "memory.heap.frees", "threads",
        "decode.calls", "audio.calls", "net", "net.down", "net.waiting",
        "connection.host", "connection.port", "connection.user",
        "connection.server", "connection.version", "connection.device",
        "connection.device_id", "connection.token",
        "settings.hidden_count", "settings.hidden_recent_count",
        "settings.logging", "settings.ui_font", "font.selected",
        "font.default", "font.ascii", "font.cyrillic", "font.choices",
        "settings.bitrate", "settings.video_buffer", "settings.video_cache",
        "settings.sub_render",
        "settings.autoplay", "settings.theme", "settings.ui_size",
        "settings.cpu", "settings.debug_overlay", "settings.tab",
        "settings.tab_focus", "settings.focus", "log.enabled", "log.dropped"
    };
    PortMemUse uses[PORT_MEM_KIND_COUNT];
    char buf[256], logbuf[4096];
    FILE *f = fopen(path, "w");
    int i, n;
    if (!f) return 0;
    for (i = 0; i < (int)PF_ARRAY_LEN(keys); i++) {
        if (!state_value(a, keys[i], buf, sizeof(buf))) continue;
        fprintf(f, "%s=%s\n", keys[i], buf);
    }
    for (i = 0; i < 12; i++) {
        const Item *items = NULL;
        const char *label = NULL;
        int count = page_home_section_items(a, i, &items, &label);
        if (count <= 0) break;
        fprintf(f, "home.section.%d.label=%s\n", i, label ? label : "");
        fprintf(f, "home.section.%d.count=%d\n", i, count);
    }
    for (i = 0; i < PF_LIBRARY_LIST_MAX; i++) {
        fprintf(f, "settings.hidden.%d=%s\n", i, a->cfg.hidden_libraries[i]);
        fprintf(f, "settings.hidden_recent.%d=%s\n", i,
                a->cfg.hidden_recent_libraries[i]);
    }
    {
        int fc = page_settings_font_choice_count();
        for (i = 0; i < fc; i++)
            fprintf(f, "font.choice.%d=%s\n", i,
                    page_settings_font_choice(i));
    }
    n = port_mem_blocks(uses, PORT_MEM_KIND_COUNT);
    for (i = 0; i < n && i < PORT_MEM_KIND_COUNT; i++)
        fprintf(f, "large.block.%d=%s:%u\n", i,
                port_mem_kind_name(uses[i].kind), uses[i].bytes);
    pf_log_ring(logbuf, sizeof(logbuf));
    fprintf(f, "\n[recent log]\n%s", logbuf);
    fclose(f);
    return 1;
}

/* Host-only screenshot aid: the simulator has no Media Engine, so a script
 * cannot reach the player's running state.  This fills the fields the OSD
 * reads (chapters, segments, trickplay, source facts) and raises PAGE_PLAYER.
 * It never runs on the PSP. */
static void mock_player(App *a, const char *mode)
{
    Item *it = &a->player_item;
    Page *p;
    int i;

    memset(it, 0, sizeof(*it));
    pf_strlcpy(it->id, "m1", sizeof(it->id));
    pf_strlcpy(it->name, "The Quiet Harbour", sizeof(it->name));
    pf_strlcpy(it->overview,
               "A lighthouse keeper finds a message in a bottle that changes "
               "the course of one long winter on the coast.", sizeof(it->overview));
    it->type = PF_ITEM_MOVIE;
    it->can_play = 1;
    it->runtime_ticks = 67200000000LL;
    it->position_ticks = 700000000LL;

    a->playback_state = LOADED;
    a->video_state = 2;
    a->video_frames = 1234;
    a->video_start_bitrate = a->cfg.bitrate_kbps;
    a->video_start_buffer = a->cfg.video_buffer;
    a->video_start_cache = a->cfg.video_cache_mb;
    a->video_start_sub_render = a->cfg.sub_render;
    a->playback.direct = 0;
    a->playback.width = 480;
    a->playback.height = 272;
    a->playback.bitrate = 1500000;
    a->playback.source_bitrate = 8120000;
    pf_strlcpy(a->playback.container, "mkv", sizeof(a->playback.container));
    pf_strlcpy(a->playback.video_codec, "hevc", sizeof(a->playback.video_codec));
    pf_strlcpy(a->playback.video_profile, "Main 10",
               sizeof(a->playback.video_profile));
    a->playback.video_bitrate = 7800000;
    pf_strlcpy(a->playback.audio_codec, "aac", sizeof(a->playback.audio_codec));
    a->playback.audio_channels = 2;
    a->playback.audio_rate = 48000;
    pf_strlcpy(a->playback.reason, "VideoCodecNotSupported",
               sizeof(a->playback.reason));
    pf_strlcpy(a->playback.media_source_id, "m1",
               sizeof(a->playback.media_source_id));
    pf_strlcpy(a->playback.play_session_id, "sim-session",
               sizeof(a->playback.play_session_id));
    a->playback.tp_width = 240;
    a->playback.tp_height = 128;
    a->playback.tp_tile_w = 2;
    a->playback.tp_tile_h = 2;
    a->playback.tp_thumb_count = 48;
    a->playback.tp_interval_ms = 10000;
    a->playback.start_ticks = it->position_ticks;

    a->chapter_count = 5;
    for (i = 0; i < a->chapter_count; i++) {
        static const long long starts[5] = {
            0, 3000000000LL, 9000000000LL, 15000000000LL, 21000000000LL
        };
        static const char *names[5] = {
            "Opening", "The harbour", "The message", "The storm", "Credits"
        };
        a->chapters[i].start_ticks = starts[i];
        pf_strlcpy(a->chapters[i].name, names[i], sizeof(a->chapters[i].name));
    }
    a->segment_count = 1;
    a->segments[0].type = PF_SEG_INTRO;
    a->segments[0].start_ticks = 600000000LL;
    a->segments[0].end_ticks = 900000000LL;

    /* A recognisable gradient so the seek preview is not a black box. */
    for (i = 0; i < PF_TRICK_PREVIEW_W * PF_TRICK_PREVIEW_H; i++) {
        int x = i % PF_TRICK_PREVIEW_W;
        int y = i / PF_TRICK_PREVIEW_W;
        uint16_t r = (uint16_t)((x * 31) / PF_TRICK_PREVIEW_W);
        uint16_t g = (uint16_t)((y * 63) / PF_TRICK_PREVIEW_H);
        uint16_t b = (uint16_t)(16 + ((x + y) * 15) /
                                (PF_TRICK_PREVIEW_W + PF_TRICK_PREVIEW_H));
        a->preview_px[i] = (uint16_t)((r << 11) | (g << 5) | b);
    }
    a->trick_dirty = 1;
    a->trick_ok = 1;
    a->trick_thumb = pf_trick_thumb_index(it->position_ticks,
                                          a->playback.tp_interval_ms,
                                          a->playback.tp_thumb_count);

    if (!strcmp(mode, "seek")) {
        a->video_seeking = 1;
        a->video_osd = 1;
        it->position_ticks = 6000000000LL;
        a->playback.start_ticks = it->position_ticks;
        a->trick_thumb = pf_trick_thumb_index(it->position_ticks,
                                              a->playback.tp_interval_ms,
                                              a->playback.tp_thumb_count);
    } else if (!strcmp(mode, "autoplay")) {
        a->video_state = 3;
        a->autoplay_state = 2;
        a->autoplay_ok = 1;
        a->autoplay_at = port_now_ms() + 8000;
        pf_strlcpy(a->autoplay_item.id, "e2", sizeof(a->autoplay_item.id));
        pf_strlcpy(a->autoplay_item.name, "Sister City",
                   sizeof(a->autoplay_item.name));
        a->autoplay_item.type = PF_ITEM_EPISODE;
        a->autoplay_item.season_number = 1;
        a->autoplay_item.episode_number = 2;
    }

    p = app_push(a, PAGE_PLAYER, it->name);
    app_enter_page(a, p);
}

static void pump_frames(int n)
{    PortInput in;
    int i;
    for (i = 0; i < n; i++) {
        port_input_poll(&in);
        app_frame(&g_app, &in);
        if (g_force_vpn_page && g_app.run) {
            Page *p = app_page(&g_app);
            if (!p || p->id != PAGE_VPN) {
                int tab = p ? p->vpn_tab : 0;
                int modal = p ? p->vpn_modal : 0;
                int peer = p ? p->vpn_peer_focus : 0;
                g_app.depth = 0;
                p = app_push(&g_app, PAGE_VPN, "VPN");
                app_enter_page(&g_app, p);
                p->vpn_tab = tab;
                p->vpn_modal = modal;
                p->vpn_peer_focus = peer;
            }
        }
        if (!g_app.run) return;
        port_sleep_ms(8);
    }
}

static int run_script(const char *fallback_shot, int fallback_frames)
{
    int i;
    for (i = 0; i < g_ncmds; i++) {
        Cmd *c = &g_cmds[i];
        if (!strcmp(c->op, "wait") || !strcmp(c->op, "frames")) {
            pump_frames(c->n);
        } else if (!strcmp(c->op, "sleep")) {
            port_sleep_ms(c->n);
        } else if (!strcmp(c->op, "tap")) {
            PfKey k = key_from_name(c->key);
            if (k != PFK_COUNT) host_input_tap(k);
            pump_frames(2);
        } else if (!strcmp(c->op, "hold")) {
            PfKey k = key_from_name(c->key);
            if (k != PFK_COUNT) host_input_set_held(PFK_BIT(k));
            pump_frames(c->n);
            host_input_set_held(0);
            pump_frames(1);
        } else if (!strcmp(c->op, "chord")) {
            PfKey k1 = key_from_name(c->key);
            PfKey k2 = key_from_name(c->key2);
            uint32_t mask = 0;
            if (k1 != PFK_COUNT) mask |= PFK_BIT(k1);
            if (k2 != PFK_COUNT) mask |= PFK_BIT(k2);
            host_input_set_held(mask);
            pump_frames(2);
            host_input_set_held(0);
            pump_frames(1);
        } else if (!strcmp(c->op, "suspend")) {
            host_suspend_before();
            pump_frames(1);
        } else if (!strcmp(c->op, "resume")) {
            host_suspend_simulate();
            pump_frames(3);
        } else if (!strcmp(c->op, "analog")) {
            host_input_analog(c->mx, c->my);
            pump_frames(c->n);
            host_input_analog(0, 0);
        } else if (!strcmp(c->op, "vol")) {
            /* Behave like the console's own volume key.  The extra poll after
             * the write gives the app time to read its anchor back, so a
             * scripted key repeat matches what a person can press. */
            host_volume_press(c->n);
            pump_frames(1);
            port_sleep_ms(80);
            pump_frames(1);
            port_sleep_ms(80);
            pump_frames(2);
        } else if (!strcmp(c->op, "mute")) {
            host_volume_mute(c->n);
            pump_frames(1);
            port_sleep_ms(80);
            pump_frames(2);
        } else if (!strcmp(c->op, "net")) {
            host_net_set(c->n);
            pump_frames(2);
        } else if (!strcmp(c->op, "osk")) {
            setenv("AGLANTHA_OSK_TEXT", c->text, 1);
        } else if (!strcmp(c->op, "shot")) {
            if (host_gfx_capture_ppm(c->path) != PF_OK) {
                fprintf(stderr, "sim: could not write %s\n", c->path);
                return 0;
            }
            printf("shot: %s\n", c->path);
        } else if (!strcmp(c->op, "state")) {
            if (!write_state_file(&g_app, c->path)) {
                fprintf(stderr, "sim: could not write state %s\n", c->path);
                return 0;
            }
            printf("state: %s\n", c->path);
        } else if (!strcmp(c->op, "waitfor")) {
            char why[160] = "";
            uint32_t start = port_now_ms();
            int ok = 0;
            for (;;) {
                int r = eval_predicate(&g_app, c->pred, why, sizeof(why));
                if (r > 0) { ok = 1; break; }
                if (r < 0) break;
                if ((int32_t)(port_now_ms() - start) >= c->n) {
                    snprintf(why, sizeof(why), "timed out after %d ms", c->n);
                    break;
                }
                pump_frames(1);
                if (!g_app.run) {
                    snprintf(why, sizeof(why), "app exited while waiting");
                    break;
                }
            }
            if (!ok) {
                predicate_failure(&g_app, "waitfor", c->pred,
                                  why[0] ? why : "timed out",
                                  port_now_ms() - start);
                return 0;
            }
        } else if (!strcmp(c->op, "assert")) {
            char why[160] = "";
            int r = eval_predicate(&g_app, c->pred, why, sizeof(why));
            if (r <= 0) {
                predicate_failure(&g_app, "assert", c->pred,
                                  why[0] ? why : "condition is false", 0);
                return 0;
            }
        } else if (!strcmp(c->op, "quit")) {
            g_app.run = 0;
            break;
        }
        if (!g_app.run) break;
    }
    if (g_app.run && fallback_frames > 0) pump_frames(fallback_frames);
    if (fallback_shot) {
        if (host_gfx_capture_ppm(fallback_shot) == PF_OK)
            printf("shot: %s\n", fallback_shot);
    }
    return 1;
}

int main(int argc, char **argv)
{
    const char *data = "run";
    const char *script = NULL;
    const char *shot = NULL;
    const char *page = NULL;
    const char *mock_net = NULL;
    int frames = 30;
    int logging = 0;
    int ok;
    int i;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--data") && i + 1 < argc) data = argv[++i];
        else if (!strcmp(argv[i], "--script") && i + 1 < argc) script = argv[++i];
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--page") && i + 1 < argc) page = argv[++i];
        else if (!strcmp(argv[i], "--logging")) logging = 1;
        else if (!strcmp(argv[i], "--mock-player") && i + 1 < argc)
            g_mock_player = argv[++i];
        else if (!strcmp(argv[i], "--mock-volume") && i + 1 < argc)
            host_volume_enable(atoi(argv[++i]));
        else if (!strcmp(argv[i], "--mock-net") && i + 1 < argc)
            mock_net = argv[++i];
        else if (!strcmp(argv[i], "--help")) {
            printf("usage: %s [--data DIR] [--script FILE] [--shot FILE.ppm] "
                   "[--frames N] [--logging]\n", argv[0]);
            return 0;
        }
    }
    if (mock_net && !strcmp(mock_net, "down")) host_net_set(PORT_NET_DOWN);
    else if (mock_net && !strcmp(mock_net, "connecting"))
        host_net_set(PORT_NET_CONNECTING);
    setenv("AGLANTHA_DATA", data, 1);
    if (port_init() != PF_OK) {
        fprintf(stderr, "port init failed\n");
        return 1;
    }
    if (port_gfx_init() != PF_OK) {
        fprintf(stderr, "gfx init failed\n");
        return 1;
    }
    if (app_init(&g_app, data) != PF_OK) {
        fprintf(stderr, "app init failed\n");
        return 1;
    }
    if (logging) {
        g_app.cfg.logging = 1;
        pf_log_set_enabled(1);
        pf_logf("logging: enabled by --logging");
    }
    if (page && !strcmp(page, "vpn")) {
        g_force_vpn_page = 1;
        g_app.depth = 0;
        app_enter_page(&g_app, app_push(&g_app, PAGE_VPN, "VPN"));
    }
    if (g_mock_player) mock_player(&g_app, g_mock_player);
    if (script) load_script(script);
    ok = run_script(shot, frames);
    app_shutdown(&g_app);
    port_gfx_shutdown();
    port_shutdown();
    return ok ? 0 : 1;
}
