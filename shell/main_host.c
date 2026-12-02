/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <strings.h>
/* Host simulator: runs the same portable app and UI as the PSP build, with
 * scripted input and PPM screenshots.  Used for UI work and end-to-end tests.
 * It is not part of the EBOOT. */
#include "app/app.h"
#include "port/host_api.h"
#include "port/port.h"
#include "view/text.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static App g_app;
static int g_force_vpn_page;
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

static void pump_frames(int n)
{
    PortInput in;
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
    int frames = 30;
    int i;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--data") && i + 1 < argc) data = argv[++i];
        else if (!strcmp(argv[i], "--script") && i + 1 < argc) script = argv[++i];
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--page") && i + 1 < argc) page = argv[++i];
        else if (!strcmp(argv[i], "--help")) {
            printf("usage: %s [--data DIR] [--script FILE] [--shot FILE.ppm] [--frames N]\n", argv[0]);
            return 0;
        }
    }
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
    if (script) load_script(script);
    run_script(shot, frames);
    app_shutdown(&g_app);
    port_gfx_shutdown();
    port_shutdown();
    return 0;
}
