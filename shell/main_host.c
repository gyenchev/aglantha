/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <strings.h>
/* Host simulator: runs the same portable app and UI as the PSP build, with
 * scripted input and PPM screenshots.  Used for UI work and end-to-end tests.
 * It is not part of the EBOOT. */
#include "app/app.h"
#include "jelly/trickplay.h"
#include "port/host_api.h"
#include "port/port.h"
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
    char path[256];
    char text[128];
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
        char a[64] = "", b[64] = "", d[256] = "";
        memset(c, 0, sizeof(*c));
        if (line[0] == '#' || line[0] == '\n') continue;
        if (sscanf(line, "%15s", c->op) != 1) continue;
        if (!strcmp(c->op, "wait") || !strcmp(c->op, "frames")) {
            if (sscanf(line, "%*s %d", &c->n) != 1) c->n = 1;
        } else if (!strcmp(c->op, "sleep")) {
            if (sscanf(line, "%*s %d", &c->n) != 1) c->n = 100;
        } else if (!strcmp(c->op, "tap")) {
            if (sscanf(line, "%*s %15s", c->key) != 1) continue;
        } else if (!strcmp(c->op, "hold")) {
            if (sscanf(line, "%*s %15s %d", c->key, &c->n) != 2) c->n = 1;
        } else if (!strcmp(c->op, "shot")) {
            if (sscanf(line, "%*s %255s", c->path) != 1) continue;
        } else if (!strcmp(c->op, "osk")) {
            /* The host OSK is the AGLANTHA_OSK_TEXT seam; this feeds it. */
            if (sscanf(line, " %*s %127[^\n]", c->text) != 1) c->text[0] = 0;
        } else if (!strcmp(c->op, "analog")) {
            if (sscanf(line, "%*s %d %d %d", &c->mx, &c->my, &c->n) != 3) continue;
        } else if (!strcmp(c->op, "vol")) {
            if (sscanf(line, "%*s %15s", c->key) != 1) continue;
            c->n = !strcmp(c->key, "down") ? -1 : 1;
        } else if (!strcmp(c->op, "mute")) {
            if (sscanf(line, "%*s %15s", c->key) != 1) continue;
            c->n = !strcmp(c->key, "on") ? 1 : 0;
        } else if (!strcmp(c->op, "net")) {
            if (sscanf(line, "%*s %15s", c->key) != 1) continue;
            c->n = !strcmp(c->key, "up") ? PORT_NET_CONNECTED : PORT_NET_DOWN;
        } else if (!strcmp(c->op, "quit")) {
            /* handled in the runner */
        } else {
            continue;
        }
        (void)a; (void)b; (void)d;
        g_ncmds++;
    }
    fclose(f);
    return g_ncmds;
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
            if (host_gfx_capture_ppm(c->path) != PF_OK)
                fprintf(stderr, "could not write %s\n", c->path);
            else
                printf("shot: %s\n", c->path);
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
    return 0;
}

int main(int argc, char **argv)
{
    const char *data = "run";
    const char *script = NULL;
    const char *shot = NULL;
    const char *page = NULL;
    const char *mock_net = NULL;
    int frames = 30;
    int i;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--data") && i + 1 < argc) data = argv[++i];
        else if (!strcmp(argv[i], "--script") && i + 1 < argc) script = argv[++i];
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--page") && i + 1 < argc) page = argv[++i];
        else if (!strcmp(argv[i], "--mock-player") && i + 1 < argc)
            g_mock_player = argv[++i];
        else if (!strcmp(argv[i], "--mock-volume") && i + 1 < argc)
            host_volume_enable(atoi(argv[++i]));
        else if (!strcmp(argv[i], "--mock-net") && i + 1 < argc)
            mock_net = argv[++i];
        else if (!strcmp(argv[i], "--help")) {
            printf("usage: %s [--data DIR] [--script FILE] [--shot FILE.ppm] [--frames N]\n", argv[0]);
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
    if (page && !strcmp(page, "vpn")) {
        g_force_vpn_page = 1;
        g_app.depth = 0;
        app_enter_page(&g_app, app_push(&g_app, PAGE_VPN, "VPN"));
    }
    if (g_mock_player) mock_player(&g_app, g_mock_player);
    if (script) load_script(script);
    run_script(shot, frames);
    app_shutdown(&g_app);
    port_gfx_shutdown();
    port_shutdown();
    return 0;
}
