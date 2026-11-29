/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PSP entry point: runs the portable app with the PSP port. */
#include "app/app.h"
#include "port/port.h"
#include "base/log.h"
#include "base/mem.h"

#include <pspkernel.h>
#include <pspmoduleinfo.h>
#include <string.h>
#include <strings.h>

PSP_MODULE_INFO("aglantha", 0, 1, 1);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);
PSP_HEAP_SIZE_KB(6144);

static App g_app;

/* Development-only scripted input, enabled by a file on the Memory Stick.
 * See docs/DEVELOPMENT.md. It is never needed for normal use. */
static char g_demo[4096];
static size_t g_demo_pos;
static int g_demo_wait;
static uint32_t g_demo_until;
static uint8_t *g_demo_pmf;
static int g_demo_video;
static int g_demo_active;
static uint32_t g_demo_pressed;

static PfKey demo_key(const char *name)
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

static void demo_tick(PortInput *in)
{
    if (!g_demo_active) return;
    memset(in, 0, sizeof(*in));
    if (g_demo_pressed) {
        in->pressed = g_demo_pressed;
        g_demo_pressed = 0;
        return;
    }
    if (g_demo_wait > 0) {
        g_demo_wait--;
        return;
    }
    if (g_demo_until) {
        if ((int32_t)(port_now_ms() - g_demo_until) < 0) return;
        g_demo_until = 0;
    }
    while (g_demo_pos < sizeof(g_demo) && g_demo[g_demo_pos]) {
        char line[160];
        size_t n = 0;
        while (g_demo[g_demo_pos] && g_demo[g_demo_pos] != '\n' &&
               n + 1 < sizeof(line))
            line[n++] = g_demo[g_demo_pos++];
        while (g_demo[g_demo_pos] == '\r') g_demo_pos++;
        if (g_demo[g_demo_pos] == '\n') g_demo_pos++;
        line[n] = 0;
        if (!line[0] || line[0] == '#') continue;
        if (!strncmp(line, "wait ", 5)) {
            g_demo_wait = pf_parse_int(line + 5, 1);
            return;
        }
        if (!strncmp(line, "waitms ", 7)) {
            g_demo_until = port_now_ms() + (uint32_t)pf_parse_int(line + 7, 0);
            return;
        }
        if (!strncmp(line, "tap ", 4)) {
            PfKey k = demo_key(line + 4);
            if (k != PFK_COUNT) g_demo_pressed = PFK_BIT(k);
            return;
        }
        if (!strncmp(line, "play ", 5)) {
            size_t n = 0;
            if (!g_demo_pmf)
                g_demo_pmf = (uint8_t *)pf_mem_alloc_aligned(12u * 1024u * 1024u, 64);
            if (!g_demo_pmf && !(g_demo_pmf = (uint8_t *)pf_mem_alloc_aligned(
                    12u * 1024u * 1024u, 64)))
                pf_logf("demo: no memory for the video file");
            if (g_demo_pmf && port_fs_read_file(line + 5, g_demo_pmf,
                                                12u * 1024u * 1024u, &n) == PF_OK) {
                pf_logf("demo: play %s (%u bytes)", line + 5, (unsigned)n);
                pf_log_flush();
                if (port_video_open(g_demo_pmf, NULL, n, 0) == PF_OK)
                    g_demo_video = 1;
            } else {
                PfResult rr = port_fs_read_file(line + 5, g_demo_pmf,
                                                12u * 1024u * 1024u, &n);
                pf_logf("demo: could not read %s (rc %d)", line + 5, (int)rr);
            }
            return;
        }
        if (!strncmp(line, "shot ", 5)) {
            port_debug_capture(line + 5);
            continue;
        }
        if (!strcmp(line, "quit")) {
            g_app.run = 0;
            return;
        }
    }
}

/* Finds the first "play <path>" line in the demo script. */
static int demo_find_play(char *path, size_t cap)
{
    size_t i = 0;
    while (i < sizeof(g_demo) && g_demo[i]) {
        char line[192];
        size_t n = 0;
        while (g_demo[i] && g_demo[i] != '\n' && n + 1 < sizeof(line))
            line[n++] = g_demo[i++];
        while (g_demo[i] == '\r') i++;
        if (g_demo[i] == '\n') i++;
        line[n] = 0;
        if (!strncmp(line, "play ", 5)) {
            pf_strlcpy(path, line + 5, cap);
            return 1;
        }
    }
    return 0;
}

/* Local decoder test: no app, no Wi-Fi, just a PSMF file from the card. */
static void demo_play_file(const char *path)
{
    uint8_t *buf;
    uint32_t size = 0;
    size_t len = 0;
    uint32_t deadline;

    pf_logf("demo: local video %s", path);
    pf_log_flush();
    if (port_fs_stat(path, &size, NULL) != PF_OK || size == 0 ||
        size > 16u * 1024u * 1024u) {
        pf_logf("demo: cannot stat %s", path);
        pf_log_flush();
        return;
    }
    buf = (uint8_t *)pf_mem_alloc_aligned(size, 64);
    if (!buf) {
        pf_logf("demo: no memory for %u bytes", (unsigned)size);
        pf_log_flush();
        return;
    }
    if (port_fs_read_file(path, buf, size, &len) != PF_OK || len == 0) {
        pf_logf("demo: cannot read %s", path);
        pf_log_flush();
        pf_mem_free_aligned(buf);
        return;
    }
    pf_logf("demo: %u bytes read", (unsigned)len);
    pf_log_flush();
    if (port_video_open(buf, NULL, len, 0) == PF_OK) {
        deadline = port_now_ms() + 20000;
        while (!port_video_finished() && !port_video_failed() &&
               port_video_frames() < 100000 &&
               (int32_t)(port_now_ms() - deadline) < 0) {
            int vw = 0, vh = 0;
            port_gfx_begin();
            port_rect(0, 0, 480, 272, 0);
            if (port_video_frame(&vw, &vh)) {
                int dh = vw > 0 ? (int)(480L * vh / vw) : 272;
                port_video_draw(0, (272 - dh) / 2, 480, dh);
            }
            port_gfx_end();
            pf_log_flush();
        }
        pf_logf("demo: video end, %d frames, %s", port_video_frames(),
                port_video_failed() ? port_video_error() : "ok");
        port_video_close();
    } else {
        pf_logf("demo: open failed: %s", port_video_error());
    }
    pf_log_flush();
    pf_mem_free_aligned(buf);
}

int main(void)
{
    PortInput in;
    if (port_init() != PF_OK) {
        sceKernelExitGame();
        return 0;
    }
    if (port_gfx_init() != PF_OK) {
        port_shutdown();
        sceKernelExitGame();
        return 0;
    }
    /* app_init normally opens the log; the local decoder test runs before it. */
    pf_log_init("ms0:/PSP/GAME/AGLANTHA/aglantha.log", 1);
    /* The log is appended across runs; wall time plus uptime makes the start
     * of each run obvious even after a reboot resets port_now_ms(). */
    pf_logf("==== aglantha start %llu (uptime %u ms) ====",
            (unsigned long long)port_wall_seconds(), port_now_ms());
    pf_log_flush();
    {
        size_t demo_len = 0;
        char path[192];
        PfResult sr = port_fs_read_file("ms0:/PSP/GAME/AGLANTHA/script.txt",
                                        g_demo, sizeof(g_demo) - 1, &demo_len);
        pf_logf("demo: early script rc %d, %u bytes", (int)sr, (unsigned)demo_len);
        pf_log_flush();
        if (sr == PF_OK) {
            g_demo[demo_len] = 0;
            if (demo_find_play(path, sizeof(path))) {
                demo_play_file(path);
                port_gfx_shutdown();
                port_shutdown();
                sceKernelExitGame();
                return 0;
            }
        }
    }
    if (app_init(&g_app, port_data_dir()) != PF_OK) {
        port_gfx_shutdown();
        port_shutdown();
        sceKernelExitGame();
        return 0;
    }
    {
        int capture = port_fs_exists("ms0:/PSP/GAME/AGLANTHA/capture.flag");
        int frames = 0;
        size_t demo_len = 0;
        g_demo_active = port_fs_read_file("ms0:/PSP/GAME/AGLANTHA/script.txt", g_demo,
                                          sizeof(g_demo) - 1, &demo_len) == PF_OK;
        if (g_demo_active) {
            g_demo[demo_len] = 0;
            pf_logf("demo: script loaded (%u bytes)", (unsigned)demo_len);
        }
        while (g_app.run) {
            if (g_demo_active) demo_tick(&in);
            else port_input_poll(&in);
            if (g_demo_video) {
                int vw = 0, vh = 0;
                port_gfx_begin();
                port_rect(0, 0, 480, 272, 0);
                if (port_video_frame(&vw, &vh)) {
                    int dh = vw > 0 ? (int)(480L * vh / vw) : 272;
                    port_video_draw(0, (272 - dh) / 2, 480, dh);
                }
                port_gfx_end();
                if (port_video_finished() || port_video_failed()) {
                    pf_logf("demo: video %s (%d frames)", port_video_failed()
                            ? port_video_error() : "finished", port_video_frames());
                    g_demo_video = 0;
                }
                continue;
            }
            app_frame(&g_app, &in);
            if ((g_app.frame_no & 31) == 0) pf_log_flush();
            if (capture && ++frames == 900) {
                port_debug_capture("ms0:/PSP/GAME/AGLANTHA/capture.ppm");
                port_fs_remove("ms0:/PSP/GAME/AGLANTHA/capture.flag");
                capture = 0;
            }
        }
    }
    app_shutdown(&g_app);
    pf_logf("exit: graphics");
    pf_log_flush();
    port_gfx_shutdown();
    pf_logf("exit: port");
    pf_log_flush();
    port_shutdown();
    pf_logf("exit: kernel");
    pf_log_flush();
    sceKernelExitGame();
    return 0;
}
