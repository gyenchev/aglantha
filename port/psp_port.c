/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PSP port: GU graphics, controller input, Memory Stick files, Wi-Fi sockets,
 * kernel threads, sceJpeg, sceUtility dialogs and power management. */
#include "port/port.h"
#include "base/mem.h"
#include "base/log.h"

#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspgu.h>
#include <pspgum.h>
#include <pspiofilemgr.h>
#include <psppower.h>
#include <psprtc.h>
#include <psputility.h>
#include <pspmpeg.h>
#include <pspaudio.h>
#include <pspaudiocodec.h>
#include <malloc.h>
#include "jelly/videostream.h"
#include "jelly/audiostream.h"
#include <psputility_netconf.h>
#include <psputility_netparam.h>
#include <psputility_osk.h>
#include <psputility_sysparam.h>
#include <pspjpeg.h>
#include <psputils.h>
#include <pspwlan.h>

#include <pspnet.h>
#include <pspnet_inet.h>
#include <pspnet_apctl.h>
#include <pspnet_resolver.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define PSP_DATA_DIR  "ms0:/PSP/GAME/AGLANTHA"
#define PSP_CACHE_DIR "ms0:/PSP/GAME/AGLANTHA/cache"
#define FB_WIDTH      512
#define FB_STRIDE     512
#define FB_HEIGHT     272
#define FB_SIZE       (FB_STRIDE * FB_HEIGHT * 2)

static char g_data_dir[] = PSP_DATA_DIR;
static char g_cache_dir[] = PSP_CACHE_DIR;
static int  g_inited;
static volatile int g_quit;
static volatile int g_exit_saved;
static volatile int g_exit_forced;
static int  g_resumed;
static PortWaitHook g_wait_hook;
static void *g_wait_ctx;
static SceUID g_power_cb = -1;
static int  g_orig_cpu = 222;
static int  g_cpu = 222;
static uint32_t g_last_input_ms;
static unsigned g_threads;

static PortSuspendHook g_suspend_hook;
static void *g_suspend_ctx;

void port_set_suspend_hook(PortSuspendHook fn, void *ctx)
{
    g_suspend_hook = fn;
    g_suspend_ctx = ctx;
}

static int power_callback(int unknown, int flags, void *arg)
{
    (void)unknown;
    (void)arg;
    if (flags & PSP_POWER_CB_SUSPENDING) {
        /* The WLAN is still up here and goes down with the suspend, so this is
         * the last chance to report that playback stopped. */
        if (g_suspend_hook) g_suspend_hook(g_suspend_ctx);
    }
    if (flags & (PSP_POWER_CB_RESUME_COMPLETE | PSP_POWER_CB_RESUMING))
        g_resumed = 1;
    return 0;
}

/* --------------------------------------------------------------- graphics */
typedef struct {
    const void *pixels;
    int w, h;
    PortTexFormat fmt;
    int valid;
} PspTex;

typedef struct {
    float u, v;
    uint32_t color;
    float x, y, z;
} GuVtx;


static PspTex g_tex[PORT_MAX_TEX];
static unsigned int g_list[16384] __attribute__((aligned(16)));
static unsigned int g_capture_list[256] __attribute__((aligned(16)));
static uint16_t g_capture_buf[FB_STRIDE * FB_HEIGHT] __attribute__((aligned(16)));
static uint32_t g_draw_off;
static int g_font_smooth;
static char g_capture_path[160];
static int g_capture_request;
/* The GE reads vertex data asynchronously, so a buffer must stay untouched
 * until the draw has been submitted and flushed.  One arena per frame, reset
 * after the previous frame's sceGuSync, is enough for the whole UI. */
#define GFX_VTX_MAX 24576
static GuVtx g_vtx[GFX_VTX_MAX] __attribute__((aligned(64)));
static int g_vtx_used;

static GuVtx *vtx_alloc(int count)
{
    GuVtx *v;
    if (count > GFX_VTX_MAX) count = GFX_VTX_MAX;
    if (g_vtx_used + count > GFX_VTX_MAX) {
        /* Out of room: submit what is queued (the GE only starts a list at
         * sceGuFinish), then start a fresh list and reuse the arena.  GE state
         * such as scissor, blend and the bound texture is preserved. */
        sceGuFinish();
        sceGuSync(0, 0);
        sceGuStart(GU_DIRECT, g_list);
        g_vtx_used = 0;
    }
    v = &g_vtx[g_vtx_used];
    g_vtx_used += count;
    return v;
}

static void vtx_flush(const GuVtx *v, int count)
{
    uintptr_t addr = (uintptr_t)v & ~(uintptr_t)63;
    size_t bytes = (size_t)count * sizeof(GuVtx) + ((uintptr_t)v - addr) + 64;
    sceKernelDcacheWritebackRange((const void *)addr, (unsigned)bytes);
}

static uint32_t pack_color(uint16_t c, uint8_t a)
{
    uint32_t r = (c >> 11) & 31;
    uint32_t g = (c >> 5) & 63;
    uint32_t b = c & 31;
    r = (r << 3) | (r >> 2);
    g = (g << 2) | (g >> 4);
    b = (b << 3) | (b >> 2);
    return r | (g << 8) | (b << 16) | ((uint32_t)a << 24);
}

uint16_t port_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

/* GU_PSM_5650 stores 16-bit pixels as BBBBBGGGGGGRRRRR (red in the low bits). */
uint16_t port_image_rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((b >> 3) << 11) | ((g >> 2) << 5) | (r >> 3));
}

static int g_av_codec, g_av_ready;

/* Posters only need the JPEG half; loading MPEGBASE/AAC there initialises the
 * rest of the AV unit and was enough to wedge sceJpegDecodeMJpeg. */
static void av_codec_ensure(void)
{
    if (g_av_codec) return;
    pf_logf("av: codec %d", sceUtilityLoadAvModule(PSP_AV_MODULE_AVCODEC));
    g_av_codec = 1;
}

PfResult port_av_ensure(void)
{
    av_codec_ensure();
    if (g_av_ready) return PF_OK;
    {
        int base = sceUtilityLoadAvModule(PSP_AV_MODULE_MPEGBASE);
        int aac = sceUtilityLoadAvModule(PSP_AV_MODULE_AAC);
        pf_logf("av: base %d aac %d", base, aac);
    }
    g_av_ready = 1;
    return PF_OK;
}

PfResult port_gfx_init(void)
{
    sceGuInit();
    sceGuStart(GU_DIRECT, g_list);
    sceGuDrawBuffer(GU_PSM_5650, (void *)0, FB_STRIDE);
    sceGuDispBuffer(480, 272, (void *)FB_SIZE, FB_STRIDE);
    sceGuOffset(2048 - 240, 2048 - 136);
    sceGuViewport(2048, 2048, 480, 272);
    sceGuScissor(0, 0, 480, 272);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_CULL_FACE);
    sceGuDisable(GU_ALPHA_TEST);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuClearColor(0xFF000000);
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(1);
    memset(g_tex, 0, sizeof(g_tex));
    return PF_OK;
}

void port_gfx_shutdown(void)
{
    sceGuDisplay(0);
    sceGuTerm();
}

void port_gfx_begin(void)
{
    g_vtx_used = 0;
    sceGuStart(GU_DIRECT, g_list);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_CULL_FACE);
    sceGuDisable(GU_ALPHA_TEST);
}

static void write_ppm(const char *path, const uint16_t *fb, int stride, int w, int h)
{
    int fd;
    char hdr[40];
    int n;
    int x, y;
    fd = port_fs_open(path, PORT_OPEN_WRITE | PORT_OPEN_CREATE | PORT_OPEN_TRUNC, 0777);
    if (fd < 0) return;
    n = snprintf(hdr, sizeof(hdr), "P6\n%d %d\n255\n", w, h);
    port_fs_write(fd, hdr, n);
    for (y = 0; y < h; y++) {
        uint8_t row[480 * 3];
        for (x = 0; x < w; x++) {
            uint16_t v = fb[y * stride + x];
            /* GU_PSM_5650 stores BBBBBGGGGGGRRRRR. */
            uint8_t b = (uint8_t)((v >> 11) & 31);
            uint8_t g = (uint8_t)((v >> 5) & 63);
            uint8_t r = (uint8_t)(v & 31);
            row[x * 3 + 0] = (uint8_t)((r << 3) | (r >> 2));
            row[x * 3 + 1] = (uint8_t)((g << 2) | (g >> 4));
            row[x * 3 + 2] = (uint8_t)((b << 3) | (b >> 2));
        }
        port_fs_write(fd, row, w * 3);
    }
    port_fs_close(fd);
}

int port_debug_capture(const char *path)
{
    if (!path) return PF_E_ARG;
    pf_strlcpy(g_capture_path, path, sizeof(g_capture_path));
    g_capture_request = 1;
    return PF_OK;
}

void port_gfx_finish(void)
{
    sceGuFinish();
    sceGuSync(0, 0);
}

void port_gfx_present(void)
{
    if (g_capture_request && g_capture_path[0]) {
        sceGuStart(GU_DIRECT, g_capture_list);
        sceGuCopyImage(GU_PSM_5650, 0, 0, 480, 272, FB_STRIDE,
                       (void *)(uintptr_t)(0x04000000u + g_draw_off),
                       0, 0, FB_STRIDE, g_capture_buf);
        sceGuFinish();
        sceGuSync(0, 0);
        write_ppm(g_capture_path, g_capture_buf, FB_STRIDE, 480, 272);
        g_capture_request = 0;
    }
    sceDisplayWaitVblankStart();
    sceGuSwapBuffers();
    g_draw_off = g_draw_off == 0 ? FB_SIZE : 0;
}

void port_gfx_end(void)
{
    port_gfx_finish();
    port_gfx_present();
}

void port_clear(uint16_t color)
{
    sceGuClearColor(pack_color(color, 255));
    sceGuClear(GU_COLOR_BUFFER_BIT);
}

void port_clip(int x, int y, int w, int h)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > 480) w = 480 - x;
    if (y + h > 272) h = 272 - y;
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    sceGuScissor(x, y, w, h);
}

void port_clip_reset(void)
{
    sceGuScissor(0, 0, 480, 272);
}

static void draw_rect_color(int x, int y, int w, int h, uint32_t color)
{
    GuVtx *v;
    if (w <= 0 || h <= 0) return;
    v = vtx_alloc(6);
    v[0].u = 0; v[0].v = 0; v[0].color = color;
    v[0].x = (float)x;       v[0].y = (float)y;       v[0].z = 0;
    v[1] = v[0]; v[1].x = (float)(x + w);
    v[2] = v[0]; v[2].y = (float)(y + h);
    v[3] = v[1];
    v[4] = v[0]; v[4].x = (float)(x + w); v[4].y = (float)(y + h);
    v[5] = v[2];
    sceGuDisable(GU_TEXTURE_2D);
    vtx_flush(v, 6);
    sceGuDrawArray(GU_TRIANGLES,
                   GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF |
                   GU_TRANSFORM_2D, 6, NULL, v);
}

void port_rect(int x, int y, int w, int h, uint16_t color)
{
    draw_rect_color(x, y, w, h, pack_color(color, 255));
}

void port_rect_alpha(int x, int y, int w, int h, uint16_t color, uint8_t alpha)
{
    draw_rect_color(x, y, w, h, pack_color(color, alpha));
}

void port_set_font_smoothing(int on) { g_font_smooth = on ? 1 : 0; }

void port_tex_upload(int slot, const void *pixels, int w, int h, PortTexFormat fmt)
{
    if (slot < 0 || slot >= PORT_MAX_TEX) return;
    g_tex[slot].pixels = pixels;
    g_tex[slot].w = w;
    g_tex[slot].h = h;
    g_tex[slot].fmt = fmt;
    g_tex[slot].valid = pixels != NULL && w > 0 && h > 0;
    if (g_tex[slot].valid) {
        size_t bytes = (size_t)w * (size_t)h *
                       (fmt == PORT_FMT_RGBA8888 ? 4u : fmt == PORT_FMT_A8 ? 1u : 2u);
        sceKernelDcacheWritebackRange((const void *)((uintptr_t)pixels & ~63u),
                                      (unsigned)(bytes + 64));
    }
}

/* Alpha-only glyph atlas: palette entry i is white with alpha i.  The RGB
 * order inside the entry does not matter because all channels are 255. */
static uint32_t g_a8_clut[256] __attribute__((aligned(16)));
static int g_a8_clut_ready;

void port_tex_dirty(int slot, int x, int y, int w, int h)
{
    const uint8_t *base;
    uintptr_t addr;
    size_t bytes;
    if (slot < 0 || slot >= PORT_MAX_TEX || !g_tex[slot].valid) return;
    base = (const uint8_t *)g_tex[slot].pixels;
    addr = (uintptr_t)(base + (size_t)y * (size_t)g_tex[slot].w + (size_t)x);
    bytes = (size_t)g_tex[slot].w * (size_t)h;
    sceKernelDcacheWritebackRange((const void *)(addr & ~63u),
                                  (unsigned)(bytes + (addr & 63u) + 64));
}

void port_draw_quads(int slot, const PortQuad *quads, int count)
{
    int i;
    PspTex *t;
    if (slot < 0 || slot >= PORT_MAX_TEX || !quads) return;
    t = &g_tex[slot];
    if (!t->valid) return;

    if (t->fmt == PORT_FMT_A8 && !g_a8_clut_ready) {
        for (i = 0; i < 256; i++)
            g_a8_clut[i] = 0x00FFFFFFu | ((uint32_t)i << 24);
        g_a8_clut_ready = 1;
    }

    sceGuEnable(GU_TEXTURE_2D);
    if (t->fmt == PORT_FMT_A8) {
        sceGuClutMode(GU_PSM_8888, 0, 0xff, 0);
        sceGuClutLoad(256 / 8, g_a8_clut);
        sceGuTexMode(GU_PSM_T8, 0, 0, 0);
    } else {
        sceGuTexMode(t->fmt == PORT_FMT_RGBA8888 ? GU_PSM_8888 : GU_PSM_5650, 0, 0, 0);
    }
    sceGuTexImage(0, t->w, t->h, t->w, t->pixels);
    sceGuTexFlush();
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    if (slot == PORT_TEX_FONT || slot == PORT_TEX_FONT_LARGE)
        sceGuTexFilter(g_font_smooth ? GU_LINEAR : GU_NEAREST,
                       g_font_smooth ? GU_LINEAR : GU_NEAREST);
    else
        sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuTexScale(1.0f, 1.0f);
    sceGuTexOffset(0.0f, 0.0f);

    while (count > 0) {
        int chunk = count > 1024 ? 1024 : count;   /* 6144 vertices at most */
        GuVtx *batch = vtx_alloc(chunk * 6);
        for (i = 0; i < chunk; i++) {
            const PortQuad *q = &quads[i];
            /* GU texture coordinates are in texels, not normalized. */
            float u0 = q->u0 * ((float)t->w / 65535.0f);
            float v0 = q->v0 * ((float)t->h / 65535.0f);
            float u1 = q->u1 * ((float)t->w / 65535.0f);
            float v1 = q->v1 * ((float)t->h / 65535.0f);
            float x0 = (float)q->x, y0 = (float)q->y;
            float x1 = (float)(q->x + q->w), y1 = (float)(q->y + q->h);
            uint32_t c = pack_color(q->color, q->alpha);
            GuVtx *v = &batch[i * 6];
            v[0].u = u0; v[0].v = v0; v[0].color = c; v[0].x = x0; v[0].y = y0; v[0].z = 0;
            v[1].u = u1; v[1].v = v0; v[1].color = c; v[1].x = x1; v[1].y = y0; v[1].z = 0;
            v[2].u = u0; v[2].v = v1; v[2].color = c; v[2].x = x0; v[2].y = y1; v[2].z = 0;
            v[3].u = u1; v[3].v = v0; v[3].color = c; v[3].x = x1; v[3].y = y0; v[3].z = 0;
            v[4].u = u1; v[4].v = v1; v[4].color = c; v[4].x = x1; v[4].y = y1; v[4].z = 0;
            v[5].u = u0; v[5].v = v1; v[5].color = c; v[5].x = x0; v[5].y = y1; v[5].z = 0;
        }
        vtx_flush(batch, chunk * 6);
        sceGuDrawArray(GU_TRIANGLES,
                       GU_TEXTURE_32BITF | GU_COLOR_8888 |
                       GU_VERTEX_32BITF | GU_TRANSFORM_2D, chunk * 6, NULL, batch);
        quads += chunk;
        count -= chunk;
    }
    sceGuTexSync();
    sceGuDisable(GU_TEXTURE_2D);
}

/* ------------------------------------------------------------------ input */
static uint32_t g_prev_buttons;

void port_input_poll(PortInput *in)
{
    SceCtrlData pad;
    uint32_t buttons = 0;
    uint32_t now;
    port_keep_awake(1);
    memset(&pad, 0, sizeof(pad));
    sceCtrlReadBufferPositive(&pad, 1);
    if (pad.Buttons & PSP_CTRL_UP) buttons |= PFK_BIT(PFK_UP);
    if (pad.Buttons & PSP_CTRL_DOWN) buttons |= PFK_BIT(PFK_DOWN);
    if (pad.Buttons & PSP_CTRL_LEFT) buttons |= PFK_BIT(PFK_LEFT);
    if (pad.Buttons & PSP_CTRL_RIGHT) buttons |= PFK_BIT(PFK_RIGHT);
    if (pad.Buttons & PSP_CTRL_CROSS) buttons |= PFK_BIT(PFK_CROSS);
    if (pad.Buttons & PSP_CTRL_CIRCLE) buttons |= PFK_BIT(PFK_CIRCLE);
    if (pad.Buttons & PSP_CTRL_SQUARE) buttons |= PFK_BIT(PFK_SQUARE);
    if (pad.Buttons & PSP_CTRL_TRIANGLE) buttons |= PFK_BIT(PFK_TRIANGLE);
    if (pad.Buttons & PSP_CTRL_LTRIGGER) buttons |= PFK_BIT(PFK_L);
    if (pad.Buttons & PSP_CTRL_RTRIGGER) buttons |= PFK_BIT(PFK_R);
    if (pad.Buttons & PSP_CTRL_START) buttons |= PFK_BIT(PFK_START);
    if (pad.Buttons & PSP_CTRL_SELECT) buttons |= PFK_BIT(PFK_SELECT);
    in->held = buttons;
    in->pressed = buttons & ~g_prev_buttons;
    in->released = ~buttons & g_prev_buttons;
    in->analog_x = pad.Lx > 128 + 28 ? (pad.Lx - 128) * 100 / 127 :
                   pad.Lx < 128 - 28 ? (pad.Lx - 128) * 100 / 128 : 0;
    in->analog_y = pad.Ly > 128 + 28 ? (pad.Ly - 128) * 100 / 127 :
                   pad.Ly < 128 - 28 ? (pad.Ly - 128) * 100 / 128 : 0;
    g_prev_buttons = buttons;

    now = port_now_ms();
    if ((uint32_t)(now - g_last_input_ms) > 5000u && g_last_input_ms != 0) {
        /* A long gap usually means the PSP slept. */
        g_resumed = 1;
    }
    g_last_input_ms = now;
}

void port_set_wait_hook(PortWaitHook fn, void *ctx)
{
    g_wait_hook = fn;
    g_wait_ctx = ctx;
}

void port_wait_hook(void)
{
    if (g_wait_hook) g_wait_hook(g_wait_ctx);
}

void port_input_rumble(int strength) { (void)strength; }

/* -------------------------------------------------------------- lifecycle */
/* Leave the game for the XMB.  The home menu's "Please wait" dialog only ends
 * when the exit callback calls this; calling it from the main thread after a
 * long teardown is not enough. */
static void exit_game_now(void)
{
    if (__sync_lock_test_and_set(&g_exit_forced, 1)) return;
    sceKernelExitGame();
    /* sceKernelExitGame does not return; keep this thread parked if it does. */
    for (;;) sceKernelDelayThread(1000000);
}

/* Last line of defence for the in-app Quit row: settings are already on the
 * card, so a teardown step that stalls must not keep the user in the app. */
static int exit_watchdog(SceSize args, void *argp)
{
    (void)args; (void)argp;
    sceKernelDelayThread(3000 * 1000);
    exit_game_now();
    return 0;
}

static int exit_cb(int reason, int arg2, void *common)
{
    uint32_t start;
    (void)reason; (void)arg2; (void)common;
    g_quit = 1;
    /* Let the main thread save settings first, then leave from here, which is
     * what the home menu is waiting for.  Use no logging or locks: this path
     * must not block on a stalled main thread. */
    start = port_now_ms();
    while (!g_exit_saved && (uint32_t)(port_now_ms() - start) < 3000u)
        sceKernelDelayThread(20 * 1000);
    exit_game_now();
    return 0;
}

static int exit_thread(SceSize args, void *argp)
{
    int cbid;
    (void)args; (void)argp;
    cbid = sceKernelCreateCallback("aglantha exit", exit_cb, NULL);
    if (cbid >= 0) sceKernelRegisterExitCallback(cbid);
    /* Stay alive so the system can deliver the exit callback at any time. */
    for (;;) sceKernelSleepThreadCB();
    return 0;
}

static void mkdir_if_needed(const char *path)
{
    SceIoStat st;
    if (sceIoGetstat(path, &st) < 0) sceIoMkdir(path, 0777);
}

PfResult port_init(void)
{
    int tid;
    if (g_inited) return PF_OK;
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
    mkdir_if_needed("ms0:/PSP/GAME");
    mkdir_if_needed(PSP_DATA_DIR);
    mkdir_if_needed(PSP_CACHE_DIR);
    g_orig_cpu = scePowerGetCpuClockFrequency();
    if (g_orig_cpu <= 0) g_orig_cpu = 222;
    g_cpu = g_orig_cpu;
    g_last_input_ms = port_now_ms();
    tid = sceKernelCreateThread("aglantha_exit", exit_thread, 0x20, 0x4000, 0, NULL);
    if (tid >= 0) sceKernelStartThread(tid, 0, NULL);
    g_power_cb = sceKernelCreateCallback("aglantha_power", power_callback, NULL);
    if (g_power_cb >= 0)
        scePowerRegisterCallback(0, g_power_cb);
    g_inited = 1;
    return PF_OK;
}

void port_shutdown(void)
{
    port_cpu_restore();
    port_net_shutdown();
    port_keep_awake(0);
    g_inited = 0;
}

const char *port_data_dir(void) { return g_data_dir; }
const char *port_cache_dir(void) { return g_cache_dir; }
void port_exit_request(void) { g_quit = 1; }
int port_exit_requested(void) { return g_quit; }
int port_wants_quit(void) { return g_quit; }

/* Called once the settings are safely on the card; from then on a slow or
 * stuck teardown step may not keep the game running. */
void port_exit_saved(void)
{
    int tid;
    g_exit_saved = 1;
    if (g_exit_forced) return;
    tid = sceKernelCreateThread("aglantha_exit_watchdog", exit_watchdog,
                                0x20, 0x2000, 0, NULL);
    if (tid >= 0) sceKernelStartThread(tid, 0, NULL);
}
int port_suspend_resumed(void)
{
    int v = g_resumed;
    g_resumed = 0;
    return v;
}
int port_on_psp(void) { return 1; }

uint32_t port_now_us(void)
{
    return (uint32_t)sceKernelGetSystemTimeWide();
}

uint32_t port_now_ms(void)
{
    return (uint32_t)(sceKernelGetSystemTimeWide() / 1000ULL);
}

uint64_t port_wall_seconds(void)
{
    ScePspDateTime dt;
    time_t t = 0;
    /* WireGuard timestamps are UTC; interpreting local clock fields as UTC
     * shifts the peer's replay window by the PSP's configured time zone. */
    if (sceRtcGetCurrentClock(&dt, 0) >= 0 &&
        sceRtcGetTime_t(&dt, &t) == 0 && t > 0)
        return (uint64_t)t;
    return (uint64_t)time(NULL);
}

uint32_t port_random(void)
{
    static uint32_t s = 0x9E3779B9u;
    s ^= (uint32_t)sceKernelGetSystemTimeWide();
    s ^= (uint32_t)(uintptr_t)&s;
    s = s * 1664525u + 1013904223u;
    return s;
}

void port_random_bytes(void *buf, size_t len)
{
    /* The PSP has no user-accessible CSPRNG.  Mix the available entropy
     * sources; callers hash this again.  Documented as a platform limitation. */
    uint8_t *p = (uint8_t *)buf;
    size_t i;
    uint32_t t = (uint32_t)sceKernelGetSystemTimeWide();
    for (i = 0; i < len; i++) {
        t ^= (uint32_t)(uintptr_t)&t + (uint32_t)i;
        t = t * 1664525u + 1013904223u;
        t ^= port_random();
        p[i] = (uint8_t)(t >> 24) ^ (uint8_t)(t >> 11);
    }
}

void port_sleep_ms(int ms)
{
    if (ms > 0) sceKernelDelayThread((SceUInt)(ms * 1000));
}

int port_cpu_mhz(void) { return g_cpu; }

int port_cpu_set(int mhz)
{
    int bus;
    if (mhz < 111) mhz = 111;
    if (mhz > 333) mhz = 333;
    bus = mhz / 2;
    if (scePowerSetClockFrequency(mhz, mhz, bus) < 0) return g_cpu;
    g_cpu = mhz;
    return g_cpu;
}

void port_cpu_restore(void)
{
    if (g_orig_cpu > 0) {
        scePowerSetClockFrequency(g_orig_cpu, g_orig_cpu, g_orig_cpu / 2);
        g_cpu = g_orig_cpu;
    }
}

/* ------------------------------------------------------------------- file */
static int fs_flags(int flags)
{
    int f = 0;
    if ((flags & PORT_OPEN_READ) && (flags & PORT_OPEN_WRITE)) f = PSP_O_RDWR;
    else if (flags & PORT_OPEN_WRITE) f = PSP_O_WRONLY;
    else f = PSP_O_RDONLY;
    if (flags & PORT_OPEN_CREATE) f |= PSP_O_CREAT;
    if (flags & PORT_OPEN_TRUNC) f |= PSP_O_TRUNC;
    if (flags & PORT_OPEN_APPEND) f |= PSP_O_APPEND;
    return f;
}

int port_fs_open(const char *path, int flags, int mode)
{
    SceUID fd = sceIoOpen(path, fs_flags(flags), (SceMode)mode);
    return fd < 0 ? PF_E_IO : (int)fd;
}

int port_fs_read(int fd, void *buf, int bytes)
{
    int r;
    if (fd < 0) return PF_E_IO;
    r = sceIoRead(fd, buf, (SceSize)bytes);
    return r < 0 ? PF_E_IO : r;
}

int port_fs_write(int fd, const void *buf, int bytes)
{
    int r;
    if (fd < 0) return PF_E_IO;
    r = sceIoWrite(fd, buf, (SceSize)bytes);
    return r < 0 ? PF_E_IO : r;
}

int64_t port_fs_seek(int fd, int64_t offset, int whence)
{
    SceOff r;
    if (fd < 0) return PF_E_IO;
    r = sceIoLseek(fd, (SceOff)offset, whence);
    return r < 0 ? (int64_t)PF_E_IO : (int64_t)r;
}

int port_fs_close(int fd)
{
    return fd < 0 ? PF_E_IO : (sceIoClose(fd) < 0 ? PF_E_IO : 0);
}

int port_fs_mkdir(const char *path)
{
    SceIoStat st;
    if (sceIoGetstat(path, &st) >= 0) return 0;
    return sceIoMkdir(path, 0777) < 0 ? PF_E_IO : 0;
}

int port_fs_remove(const char *path) { return sceIoRemove(path) < 0 ? PF_E_IO : 0; }
int port_fs_rename(const char *from, const char *to)
{
    return sceIoRename(from, to) < 0 ? PF_E_IO : 0;
}

int port_fs_stat(const char *path, uint32_t *size, int *is_dir)
{
    SceIoStat st;
    if (sceIoGetstat(path, &st) < 0) return PF_E_NOTFOUND;
    if (size) *size = (uint32_t)st.st_size;
    if (is_dir) *is_dir = FIO_S_ISDIR(st.st_mode) ? 1 : 0;
    return PF_OK;
}

int port_fs_exists(const char *path)
{
    SceIoStat st;
    return sceIoGetstat(path, &st) >= 0;
}

int port_fs_list_dir(const char *path, PortDirFn fn, void *ctx)
{
    SceUID d;
    SceIoDirent ent;
    if (!path || !fn) return PF_E_ARG;
    d = sceIoDopen(path);
    if (d < 0) return PF_E_IO;
    memset(&ent, 0, sizeof(ent));
    while (sceIoDread(d, &ent) > 0) {
        if (strcmp(ent.d_name, ".") && strcmp(ent.d_name, ".."))
            fn(ent.d_name, ctx);
        memset(&ent, 0, sizeof(ent));
    }
    sceIoDclose(d);
    return PF_OK;
}

int port_fs_read_file(const char *path, void *buf, size_t cap, size_t *out_len)
{
    int fd = port_fs_open(path, PORT_OPEN_READ, 0);
    size_t total = 0;
    if (fd < 0) return PF_E_IO;
    /* The Memory Stick FAT driver stalls on multi-megabyte single reads, so
     * read in bounded chunks like the log loader always did. */
    while (total < cap) {
        size_t left = cap - total;
        int chunk = (int)(left > 256u * 1024u ? 256u * 1024u : left);
        int r = port_fs_read(fd, (uint8_t *)buf + total, chunk);
        if (r < 0) { port_fs_close(fd); return PF_E_IO; }
        if (r == 0) break;
        total += (size_t)r;
    }
    port_fs_close(fd);
    if (out_len) *out_len = total;
    return PF_OK;
}

int port_fs_write_file_atomic(const char *path, const void *buf, size_t len)
{
    char tmp[360];
    int fd;
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    fd = port_fs_open(tmp, PORT_OPEN_WRITE | PORT_OPEN_CREATE | PORT_OPEN_TRUNC, 0777);
    if (fd < 0) return PF_E_IO;
    if (port_fs_write(fd, buf, (int)len) != (int)len) {
        port_fs_close(fd);
        port_fs_remove(tmp);
        return PF_E_IO;
    }
    port_fs_close(fd);
    if (port_fs_rename(tmp, path) != 0) {
        /* The FAT driver on the Memory Stick refuses to rename over an
         * existing file, so remove the old copy first. */
        port_fs_remove(path);
        if (port_fs_rename(tmp, path) != 0) {
            port_fs_remove(tmp);
            return PF_E_IO;
        }
    }
    return 0;
}

/* ---------------------------------------------------------------- network */
static int g_net_inited;
static int g_net_state;
static int g_saved_wlan_power_save = -1;
static int g_pref_profile;

static void apctl_handler(int old_state, int new_state, int event, int error, void *arg)
{
    (void)arg;
    pf_logf("net: apctl %d -> %d (event %d, error 0x%08X)", old_state,
            new_state, event, error);
    if (new_state == PSP_NET_APCTL_STATE_GOT_IP) g_net_state = PORT_NET_CONNECTED;
    else if (new_state >= PSP_NET_APCTL_STATE_SCANNING &&
             new_state <= PSP_NET_APCTL_STATE_KEY_EXCHANGE)
        g_net_state = PORT_NET_CONNECTING;
    else g_net_state = PORT_NET_DOWN;
}

static int net_init(void)
{
    int r;
    if (g_net_inited) return 0;
    pf_logf("net: loading modules");
    pf_log_flush();
    r = sceUtilityLoadNetModule(PSP_NET_MODULE_COMMON);
    pf_logf("net: module common %d", r);
    r = sceUtilityLoadNetModule(PSP_NET_MODULE_INET);
    pf_logf("net: module inet %d", r);
    r = sceNetInit(256 * 1024, 0x20, 0x1000, 0x20, 0x1000);
    pf_logf("net: sceNetInit %d", r);
    if (r < 0) { pf_log_flush(); return -1; }
    r = sceNetInetInit();
    pf_logf("net: inet init %d", r);
    r = sceNetApctlInit(0x3000, 0x30);
    pf_logf("net: apctl init %d", r);
    r = sceNetResolverInit();
    pf_logf("net: resolver init %d", r);
    sceNetApctlAddHandler(apctl_handler, NULL);
    g_net_inited = 1;
    g_net_state = PORT_NET_DOWN;
    pf_logf("net: ready");
    pf_log_flush();
    return 0;
}

PfResult port_net_init(void) { return net_init() == 0 ? PF_OK : PF_E_NET; }

void port_keep_awake(int active)
{
    if (active) {
        scePowerTick(PSP_POWER_TICK_SUSPEND);
        if (g_saved_wlan_power_save == -1) {
            int old;
            pf_logf("net: WLAN switch %s",
                    sceWlanGetSwitchState() ? "on" : "off");
            if (sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_WLAN_POWERSAVE,
                                            &old) < 0) {
                g_saved_wlan_power_save = -2;
                pf_logf("net: cannot read WLAN power-save setting");
            } else {
                g_saved_wlan_power_save = old;
                if (old != PSP_SYSTEMPARAM_WLAN_POWERSAVE_OFF &&
                    sceUtilitySetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_WLAN_POWERSAVE,
                                                PSP_SYSTEMPARAM_WLAN_POWERSAVE_OFF) < 0) {
                    g_saved_wlan_power_save = -2;
                    pf_logf("net: cannot disable WLAN power save");
                } else if (old != PSP_SYSTEMPARAM_WLAN_POWERSAVE_OFF) {
                    pf_logf("net: WLAN power save disabled for app session");
                }
            }
        }
    } else if (g_saved_wlan_power_save >= 0) {
        int old = g_saved_wlan_power_save;
        g_saved_wlan_power_save = -1;
        if (old != PSP_SYSTEMPARAM_WLAN_POWERSAVE_OFF &&
            sceUtilitySetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_WLAN_POWERSAVE,
                                        old) < 0)
            pf_logf("net: could not restore WLAN power-save setting");
        else if (old != PSP_SYSTEMPARAM_WLAN_POWERSAVE_OFF)
            pf_logf("net: WLAN power-save setting restored");
    } else {
        g_saved_wlan_power_save = -1;
    }
}

void port_net_shutdown(void)
{
    if (!g_net_inited) return;
    /* The worker can be inside a 30 s Wi-Fi connect or HTTP timeout.  Tearing
     * the stack down under it wedges sceNetTerm/sceNetApctlTerm, so leave the
     * network alone and let the game exit clean the module up. */
    if (port_thread_count() > 0) {
        pf_logf("net: worker still running; skipping network shutdown");
        return;
    }
    sceNetApctlTerm();
    sceNetResolverTerm();
    sceNetInetTerm();
    sceNetTerm();
    g_net_inited = 0;
}

PortNetState port_net_state(void)
{
    int st = 0;
    if (!g_net_inited) return PORT_NET_DOWN;
    if (sceNetApctlGetState(&st) < 0) return g_net_state;
    switch (st) {
    case PSP_NET_APCTL_STATE_GOT_IP: return PORT_NET_CONNECTED;
    case PSP_NET_APCTL_STATE_SCANNING:
    case PSP_NET_APCTL_STATE_JOINING:
    case PSP_NET_APCTL_STATE_GETTING_IP:
    case PSP_NET_APCTL_STATE_EAP_AUTH:
    case PSP_NET_APCTL_STATE_KEY_EXCHANGE:
        return PORT_NET_CONNECTING;
    default: return PORT_NET_DOWN;
    }
}

int port_wlan_switch_on(void)
{
    return sceWlanGetSwitchState() != 0;
}


static void log_ap_info(void)
{
    SceNetApctlInfo info;
    memset(&info, 0, sizeof(info));
    if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_POWER_SAVE, &info) >= 0)
        pf_logf("net: WLAN power save %u", (unsigned)info.powerSave);
    memset(&info, 0, sizeof(info));
    if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_STRENGTH, &info) >= 0)
        pf_logf("net: WLAN signal %u%%", (unsigned)info.strength);
    memset(&info, 0, sizeof(info));
    if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_IP, &info) >= 0)
        pf_logf("net: IP %s", info.ip);
    memset(&info, 0, sizeof(info));
    if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_SUBNETMASK, &info) >= 0)
        pf_logf("net: mask %s", info.subNetMask);
    memset(&info, 0, sizeof(info));
    if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_GATEWAY, &info) >= 0)
        pf_logf("net: gateway %s", info.gateway);
    memset(&info, 0, sizeof(info));
    if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_PRIMDNS, &info) >= 0)
        pf_logf("net: DNS %s", info.primaryDns);
    memset(&info, 0, sizeof(info));
    if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_SECDNS, &info) >= 0)
        pf_logf("net: DNS2 %s", info.secondaryDns);
}

void port_net_set_preferred_profile(int id)
{
    g_pref_profile = (id > 0 && id <= 8) ? id : 0;
}

int port_net_preferred_profile(void) { return g_pref_profile; }

int port_net_current_profile(char *name, size_t cap)
{
    SceNetApctlInfo info, ssid, slen;
    netData nd;
    char prof[64];
    unsigned int len;
    int i;

    if (name && cap) name[0] = 0;
    if (port_net_state() != PORT_NET_CONNECTED) return 0;

    memset(&info, 0, sizeof(info));
    if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_PROFILE_NAME, &info) < 0)
        return 0;
    info.name[sizeof(info.name) - 1] = 0;
    pf_strlcpy(prof, info.name, sizeof(prof));
    if (name && cap) pf_strlcpy(name, prof, cap);

    for (i = 1; i <= 8; i++) {
        if (sceUtilityCheckNetParam(i) != 0) continue;
        memset(&nd, 0, sizeof(nd));
        if (sceUtilityGetNetParam(i, PSP_NETPARAM_NAME, &nd) < 0) continue;
        nd.asString[sizeof(nd.asString) - 1] = 0;
        if (prof[0] && !strcmp(nd.asString, prof))
            return i;
    }

    /* The profile name is user-editable, so fall back to the SSID. */
    memset(&ssid, 0, sizeof(ssid));
    memset(&slen, 0, sizeof(slen));
    if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_SSID, &ssid) < 0 ||
        sceNetApctlGetInfo(PSP_NET_APCTL_INFO_SSID_LENGTH, &slen) < 0)
        return 0;
    len = slen.ssidLength;
    if (len == 0 || len > sizeof(ssid.ssid)) return 0;
    for (i = 1; i <= 8; i++) {
        if (sceUtilityCheckNetParam(i) != 0) continue;
        memset(&nd, 0, sizeof(nd));
        if (sceUtilityGetNetParam(i, PSP_NETPARAM_SSID, &nd) < 0) continue;
        nd.asString[sizeof(nd.asString) - 1] = 0;
        if (strlen(nd.asString) == len &&
            !memcmp(nd.asString, ssid.ssid, len))
            return i;
    }
    return 0;
}

int port_net_disconnect(void)
{
    if (!g_net_inited) return PF_OK;
    if (sceNetApctlDisconnect() < 0) {
        pf_logf("net: disconnect failed");
        pf_log_flush();
        return PF_E_NET;
    }
    pf_logf("net: disconnect requested");
    pf_log_flush();
    return PF_OK;
}

int port_net_connect_profile(int id)
{
    if (id <= 0 || id > 8) return PF_E_ARG;
    if (net_init() != 0) return PF_E_NET;
    if (sceNetApctlConnect(id) < 0) {
        pf_logf("net: connect profile %d failed", id);
        return PF_E_NET;
    }
    pf_logf("net: connect profile %d", id);
    return PF_OK;
}

PfResult port_net_ensure(int timeout_ms)
{
    int waited = 0;
    int st = 0;
    PortNetState ns;
    if (net_init() != 0) return PF_E_NET;
    ns = port_net_state();
    if (ns == PORT_NET_CONNECTED) {
        g_net_state = ns;
        return PF_OK;
    }
    if (ns == PORT_NET_DOWN) {
        int cr = -1;
        if (g_pref_profile > 0) {
            cr = sceNetApctlConnect(g_pref_profile);
            pf_logf("net: preferred profile %d -> %d", g_pref_profile, cr);
        } else {
            /* Connection ids are 1-based and the first valid one is not always
             * 1 (profiles can be edited on the XMB).  Try the small range. */
            int id;
            for (id = 1; id <= 8; id++) {
                cr = sceNetApctlConnect(id);
                pf_logf("net: apctl connect %d -> %d", id, cr);
                if (cr >= 0) break;
            }
        }
        if (cr < 0) {
            pf_logf("net: no Wi-Fi connection configured");
            pf_log_flush();
            return PF_E_NET;
        }
    }
    while (waited < timeout_ms) {
        if (port_net_state() == PORT_NET_CONNECTED) {
            SceNetApctlInfo info;
            g_net_state = PORT_NET_CONNECTED;
            memset(&info, 0, sizeof(info));
            if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_SSID, &info) >= 0)
                pf_logf("net: connected to SSID %s", info.ssid);
            else
                pf_logf("net: connected");
            log_ap_info();
            pf_log_flush();
            return PF_OK;
        }
        port_sleep_ms(100);
        port_wait_hook();
        waited += 100;
    }
    pf_log_flush();
    sceNetApctlGetState(&st);
    pf_logf("net: connect timeout (state %d)", st);
    return PF_E_TIMEOUT;
}

int port_netconf_open(void)
{
    static pspUtilityNetconfData data;
    int lang = 0;
    memset(&data, 0, sizeof(data));
    data.base.size = sizeof(data);
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, &lang);
    data.base.language = lang;
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_BUTTON_SWAP, &data.base.buttonSwap);
    data.base.graphicsThread = 0x11;
    data.base.accessThread = 0x13;
    data.base.fontThread = 0x12;
    data.base.soundThread = 0x10;
    data.action = PSP_NETCONF_ACTION_CONNECTAP;
    data.hotspot = 0;
    data.wifisp = 0;
    if (sceUtilityNetconfInitStart(&data) < 0) return PF_E_UNSUPPORTED;
    return PF_OK;
}

int port_netconf_poll(void)
{
    int status = sceUtilityNetconfGetStatus();
    switch (status) {
    case PSP_UTILITY_DIALOG_NONE: return 1;
    case PSP_UTILITY_DIALOG_INIT:
        return 0;
    case PSP_UTILITY_DIALOG_VISIBLE:
        sceUtilityNetconfUpdate(1);
        return 0;
    case PSP_UTILITY_DIALOG_QUIT:
        sceUtilityNetconfShutdownStart();
        return 0;
    case PSP_UTILITY_DIALOG_FINISHED:
        return 0;
    default:
        return status < 0 ? -1 : 0;
    }
}

PfResult port_dns_resolve(const char *host, char *ip, size_t cap,
                          char *err, size_t errcap)
{
    unsigned long addr;
    if (!host || !ip) return PF_E_ARG;
    addr = inet_addr(host);
    if (addr != 0xFFFFFFFFu) {
        pf_strlcpy(ip, host, cap);
        return PF_OK;
    }
    if (net_init() != 0) {
        if (err) pf_strlcpy(err, "Network is not available", errcap);
        return PF_E_NET;
    }
    {
        static uint8_t resbuf[1024];
        int rid = -1;
        struct in_addr in;
        if (sceNetResolverCreate(&rid, resbuf, sizeof(resbuf)) < 0) {
            if (err) pf_strlcpy(err, "Could not start DNS resolver", errcap);
            return PF_E_NET;
        }
        if (sceNetResolverStartNtoA(rid, host, &in, 2000000, 5) < 0) {
            sceNetResolverDelete(rid);
            if (err) snprintf(err, errcap, "Cannot resolve %s", host);
            return PF_E_NET;
        }
        sceNetResolverDelete(rid);
        if (err) err[0] = 0;
        pf_strlcpy(ip, inet_ntoa(in), cap);
        return PF_OK;
    }
}

static int wait_fd(int fd, int for_write, int timeout_ms)
{
    SceNetInetPollfd pfd;
    int r;
    pfd.fd = fd;
    pfd.events = (short)(for_write ? SCE_NET_INET_POLLOUT : SCE_NET_INET_POLLIN);
    pfd.revents = 0;
    r = sceNetInetPoll(&pfd, 1, timeout_ms);
    if (r <= 0) return r;
    return 1;
}

int port_tcp_connect(const char *host, int portnum, int timeout_ms,
                     char *err, size_t errcap)
{
    struct sockaddr_in sa;
    int fd;
    unsigned long addr;
    if (!host) return PF_E_ARG;
    if (err && errcap) err[0] = 0;
    if (net_init() != 0) {
        if (err) pf_strlcpy(err, "Network is not available", errcap);
        return PF_E_NET;
    }
    if (port_net_state() != PORT_NET_CONNECTED) {
        if (err) pf_strlcpy(err, "Wi-Fi is not connected", errcap);
        return PF_E_NET;
    }
    addr = inet_addr(host);
    if (addr == 0xFFFFFFFFu) {
        static uint8_t resbuf[1024];
        int rid = -1;
        struct in_addr in;
        if (sceNetResolverCreate(&rid, resbuf, sizeof(resbuf)) < 0) {
            if (err) pf_strlcpy(err, "DNS resolver unavailable", errcap);
            return PF_E_NET;
        }
        if (sceNetResolverStartNtoA(rid, host, &in, 2000000, 5) < 0) {
            sceNetResolverDelete(rid);
            if (err) snprintf(err, errcap, "Cannot resolve %s", host);
            return PF_E_NET;
        }
        sceNetResolverDelete(rid);
        addr = in.s_addr;
    }
    fd = sceNetInetSocket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        if (err) pf_strlcpy(err, "Could not open a socket", errcap);
        return PF_E_NET;
    }
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)portnum);
    sa.sin_addr.s_addr = addr;
    {
        int cr = sceNetInetConnect(fd, (struct sockaddr *)&sa, sizeof(sa));
        int e = cr < 0 ? sceNetInetGetErrno() : 0;
        if (cr < 0) {
        if (e != EINPROGRESS && e != EWOULDBLOCK && e != EALREADY) {
            sceNetInetClose(fd);
            if (err) snprintf(err, errcap, "Cannot reach %s:%d", host, portnum);
            return PF_E_NET;
        }
        {
            int wf = wait_fd(fd, 1, timeout_ms);
            if (wf <= 0) {
                sceNetInetClose(fd);
                if (err) snprintf(err, errcap, "Timed out reaching %s:%d", host, portnum);
                return PF_E_TIMEOUT;
            }
        }
        {
            int soerr = 0;
            socklen_t sl = sizeof(soerr);
            if (sceNetInetGetsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl) < 0 ||
                soerr != 0) {
                sceNetInetClose(fd);
                if (err) snprintf(err, errcap, "Cannot reach %s:%d", host, portnum);
                return PF_E_NET;
            }
        }
        }
    }
    {
        int zero = 0;
        /* SO_RCVTIMEO/SO_SNDTIMEO on the PSP is a 4-byte microsecond value,
         * not a timeval.  A timeval's seconds field would be read as 8 us.
         * Keep the socket wait short: the callers poll with their own
         * deadline, so a dead link after sleep must not hold them for 8 s. */
        int timeout_us = 200000;
        sceNetInetSetsockopt(fd, SOL_SOCKET, SO_NONBLOCK, &zero, sizeof(zero));
        sceNetInetSetsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout_us,
                             sizeof(timeout_us));
        sceNetInetSetsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout_us,
                             sizeof(timeout_us));
    }
    return fd;
}

int port_tcp_send(int fd, const void *buf, size_t len, int timeout_ms)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t done = 0;
    uint32_t start = port_now_ms();
    while (done < len) {
        int n;
        if ((uint32_t)(port_now_ms() - start) > (uint32_t)timeout_ms)
            return PF_E_TIMEOUT;
        n = (int)sceNetInetSend(fd, p + done, len - done, 0);
        if (n > 0) { done += (size_t)n; continue; }
        {
            int e = sceNetInetGetErrno();
            if (e == EAGAIN || e == EWOULDBLOCK) {
                port_sleep_ms(5);
                port_wait_hook();
                continue;
            }
            return PF_E_NET;
        }
    }
    return (int)done;
}

int port_tcp_recv(int fd, void *buf, size_t len, int timeout_ms)
{
    uint32_t start = port_now_ms();
    for (;;) {
        int n = (int)sceNetInetRecv(fd, buf, len, 0);
        if (n >= 0) return n;
        {
            int e = sceNetInetGetErrno();
            if (e == EAGAIN || e == EWOULDBLOCK) {
                if ((uint32_t)(port_now_ms() - start) >= (uint32_t)timeout_ms)
                    return PF_E_TIMEOUT;
                port_sleep_ms(5);
                port_wait_hook();
                continue;
            }
            return PF_E_NET;
        }
    }
}

void port_tcp_close(int fd)
{
    if (fd >= 0) sceNetInetClose(fd);
}

/* -------------------------------------------------------------------- UDP */
int port_udp_open(char *err, size_t errcap)
{
    struct sockaddr_in sa;
    int fd, one = 1;
    if (net_init() != 0) {
        if (err) pf_strlcpy(err, "Network is not available", errcap);
        return PF_E_NET;
    }
    fd = sceNetInetSocket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        if (err) pf_strlcpy(err, "Could not open UDP socket", errcap);
        return PF_E_NET;
    }
    {
        int rcvbuf = 256 * 1024;
        int sndbuf = 64 * 1024;
        int got = 0;
        socklen_t gl = sizeof(got);
        sceNetInetSetsockopt(fd, SOL_SOCKET, SO_NONBLOCK, &one, sizeof(one));
        while (rcvbuf >= 64 * 1024 &&
               sceNetInetSetsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf,
                                    sizeof(rcvbuf)) < 0)
            rcvbuf /= 2;
        if (rcvbuf < 64 * 1024)
            pf_logf("net: UDP receive buffer uses the default");
        if (sceNetInetSetsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sndbuf,
                                 sizeof(sndbuf)) < 0)
            pf_logf("net: UDP SO_SNDBUF was refused");
        if (sceNetInetGetsockopt(fd, SOL_SOCKET, SO_RCVBUF, &got, &gl) == 0)
            pf_logf("net: UDP rcvbuf %d bytes", got);
    }
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    sa.sin_port = 0;
    if (sceNetInetBind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        sceNetInetClose(fd);
        if (err) pf_strlcpy(err, "Could not bind UDP socket", errcap);
        return PF_E_NET;
    }
    {
        struct sockaddr_in la;
        socklen_t ll = sizeof(la);
        if (sceNetInetGetsockname(fd, (struct sockaddr *)&la, &ll) == 0)
            pf_logf("diag: udp local port %d", (int)ntohs(la.sin_port));
    }
    return fd;
}

int port_udp_resolve(const char *host, uint32_t *addr_be, char *err, size_t errcap)
{
    unsigned long addr;
    if (!host || !addr_be) return PF_E_ARG;
    addr = inet_addr(host);
    if (addr == 0xFFFFFFFFu) {
        static uint8_t resbuf[1024];
        int rid = -1;
        struct in_addr in;
        if (net_init() != 0) {
            if (err) pf_strlcpy(err, "Network is not available", errcap);
            return PF_E_NET;
        }
        if (sceNetResolverCreate(&rid, resbuf, sizeof(resbuf)) < 0) {
            if (err) pf_strlcpy(err, "DNS resolver unavailable", errcap);
            return PF_E_NET;
        }
        if (sceNetResolverStartNtoA(rid, host, &in, 2000000, 5) < 0) {
            sceNetResolverDelete(rid);
            if (err) snprintf(err, errcap, "Cannot resolve %s", host);
            return PF_E_NET;
        }
        sceNetResolverDelete(rid);
        addr = in.s_addr;
    }
    *addr_be = (uint32_t)addr;
    return PF_OK;
}

int port_udp_sendto(int fd, uint32_t addr_be, int portnum, const void *buf,
                    size_t len, int timeout_ms)
{
    struct sockaddr_in sa;
    uint32_t start = port_now_ms();
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = addr_be;
    sa.sin_port = htons((uint16_t)portnum);
    for (;;) {
        int n = (int)sceNetInetSendto(fd, buf, len, 0,
                                      (struct sockaddr *)&sa, sizeof(sa));
        if (n == (int)len) return n;
        {
            int e = sceNetInetGetErrno();
            if (e == EAGAIN || e == EWOULDBLOCK) {
                int remain = timeout_ms - (int)(port_now_ms() - start);
                if (remain <= 0) return PF_E_TIMEOUT;
                if (wait_fd(fd, 1, remain) <= 0) return PF_E_TIMEOUT;
                continue;
            }
            return PF_E_NET;
        }
    }
}

int port_udp_recvfrom(int fd, void *buf, size_t len, int timeout_ms,
                      uint32_t *from_addr_be, int *from_port)
{
    uint32_t start = port_now_ms();
    for (;;) {
        struct sockaddr_in sa;
        socklen_t sl = sizeof(sa);
        int n = (int)sceNetInetRecvfrom(fd, buf, len, 0,
                                        (struct sockaddr *)&sa, &sl);
        if (n >= 0) {
            if (from_addr_be) *from_addr_be = sa.sin_addr.s_addr;
            if (from_port) *from_port = ntohs(sa.sin_port);
            return n;
        }
        {
            int e = sceNetInetGetErrno();
            if (e == EAGAIN || e == EWOULDBLOCK) {
                int remain = timeout_ms - (int)(port_now_ms() - start);
                if (remain <= 0) return PF_E_TIMEOUT;
                if (wait_fd(fd, 0, remain) <= 0) return PF_E_TIMEOUT;
                continue;
            }
            return PF_E_NET;
        }
    }
}

void port_udp_close(int fd)
{
    if (fd >= 0) sceNetInetClose(fd);
}

/* ---------------------------------------------------------------- threads */
struct PortMutex { SceUID id; };
struct PortSema { SceUID id; };
struct PortThread {
    SceUID id;
    PortThreadFn fn;
    void *arg;
    int done;
    char name[32];
};

static int thread_entry(SceSize args, void *argp)
{
    PortThread *t = *(PortThread **)argp;
    (void)args;
    t->fn(t->arg);
    __sync_fetch_and_sub(&g_threads, 1);
    t->done = 1;
    return 0;
}

PfResult port_mutex_init(PortMutex **out)
{
    PortMutex *m = (PortMutex *)pf_mem_calloc(1, sizeof(*m));
    if (!m) return PF_E_MEM;
    m->id = sceKernelCreateSema("aglantha_mutex", 0, 1, 1, NULL);
    if (m->id < 0) { pf_mem_free(m); return PF_E_MEM; }
    *out = m;
    return PF_OK;
}

void port_mutex_destroy(PortMutex *m)
{
    if (!m) return;
    sceKernelDeleteSema(m->id);
    pf_mem_free(m);
}

void port_mutex_lock(PortMutex *m)
{
    if (m) sceKernelWaitSema(m->id, 1, NULL);
}

void port_mutex_unlock(PortMutex *m)
{
    if (m) sceKernelSignalSema(m->id, 1);
}

PfResult port_sema_init(PortSema **out, int initial)
{
    PortSema *s = (PortSema *)pf_mem_calloc(1, sizeof(*s));
    if (!s) return PF_E_MEM;
    s->id = sceKernelCreateSema("aglantha_sema", 0, initial, 1000, NULL);
    if (s->id < 0) { pf_mem_free(s); return PF_E_MEM; }
    *out = s;
    return PF_OK;
}

void port_sema_destroy(PortSema *s)
{
    if (!s) return;
    sceKernelDeleteSema(s->id);
    pf_mem_free(s);
}

void port_sema_post(PortSema *s)
{
    if (s) sceKernelSignalSema(s->id, 1);
}

PfResult port_sema_wait(PortSema *s, int timeout_ms)
{
    SceUInt t;
    SceUInt *tp = NULL;
    if (!s) return PF_E_ARG;
    if (timeout_ms > 0) {
        t = (SceUInt)(timeout_ms * 1000);
        tp = &t;
    }
    return sceKernelWaitSema(s->id, 1, tp) < 0 ? PF_E_TIMEOUT : PF_OK;
}

PfResult port_thread_start(PortThread **out, const char *name, PortThreadFn fn,
                           void *arg, int stack_kb)
{
    PortThread *t = (PortThread *)pf_mem_calloc(1, sizeof(*t));
    if (!t) return PF_E_MEM;
    t->fn = fn;
    t->arg = arg;
    pf_strlcpy(t->name, name ? name : "worker", sizeof(t->name));
    t->id = sceKernelCreateThread(t->name, thread_entry, 0x18,
                                  (SceSize)(stack_kb > 0 ? stack_kb * 1024 : 0x10000),
                                  0, NULL);
    if (t->id < 0) { pf_mem_free(t); return PF_E_MEM; }
    if (sceKernelStartThread(t->id, sizeof(PortThread *), &t) < 0) {
        sceKernelDeleteThread(t->id);
        pf_mem_free(t);
        return PF_E_MEM;
    }
    __sync_fetch_and_add(&g_threads, 1);
    *out = t;
    return PF_OK;
}

PfResult port_thread_join(PortThread *t, int timeout_ms)
{
    SceUInt tmo;
    SceUInt *tp = NULL;
    int r;
    if (!t) return PF_E_ARG;
    if (timeout_ms > 0) { tmo = (SceUInt)(timeout_ms * 1000); tp = &tmo; }
    r = sceKernelWaitThreadEnd(t->id, tp);
    if (r < 0) return PF_E_TIMEOUT;
    sceKernelDeleteThread(t->id);
    t->id = -1;
    return PF_OK;
}

void port_thread_destroy(PortThread *t) { pf_mem_free(t); }
unsigned port_thread_count(void) { return g_threads; }

/* -------------------------------------------------------------------- jpeg */
static int g_jpeg_inited;
static int g_jpeg_ctx_w, g_jpeg_ctx_h;
static uint8_t g_jpeg_rgba[512 * 384 * 4] __attribute__((aligned(64)));

static int jpeg_dimensions(const uint8_t *d, size_t n, int *w, int *h, int *progressive)
{
    size_t i = 2;
    *w = *h = 0;
    *progressive = 0;
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return 0;
    while (i + 4 <= n) {
        uint8_t marker;
        int len;
        if (d[i] != 0xFF) { i++; continue; }
        marker = d[i + 1];
        i += 2;
        if (marker == 0xD8 || marker == 0xD9 || (marker >= 0xD0 && marker <= 0xD7) ||
            marker == 0x01)
            continue;
        if (i + 2 > n) return 0;
        len = (d[i] << 8) | d[i + 1];
        if (len < 2 || i + (size_t)len > n) return 0;
        if ((marker >= 0xC0 && marker <= 0xC3) ||
            (marker >= 0xC5 && marker <= 0xC7) ||
            (marker >= 0xC9 && marker <= 0xCB) ||
            (marker >= 0xCD && marker <= 0xCF)) {
            if (len < 7) return 0;
            *h = (d[i + 3] << 8) | d[i + 4];
            *w = (d[i + 5] << 8) | d[i + 6];
            *progressive = (marker == 0xC2 || marker == 0xC6 ||
                            marker == 0xCA || marker == 0xCE);
            return *w > 0 && *h > 0;
        }
        i += (size_t)len;
    }
    return 0;
}

PfResult port_jpeg_decode(const uint8_t *data, size_t len,
                          const uint8_t **rgba, int *w, int *h)
{
    int jw = 0, jh = 0, progressive = 0;
    int cw, ch, ret, y;
    if (!data || !len || !rgba || !w || !h) return PF_E_ARG;
    if (!jpeg_dimensions(data, len, &jw, &jh, &progressive)) return PF_E_PARSE;
    av_codec_ensure();
    if (progressive) return PF_E_UNSUPPORTED;
    if (jw <= 0 || jh <= 0 || jw > 512 || jh > 384) return PF_E_UNSUPPORTED;
    /* The hardware decoder requires both dimensions to be multiples of 16
     * (Jellyfin returns e.g. 128x188 for a 2:3 poster).  Create the context
     * rounded up and crop the extra rows afterwards. */
    cw = (jw + 15) & ~15;
    ch = (jh + 15) & ~15;
    if (cw > 512 || ch > 384) return PF_E_UNSUPPORTED;
    if ((size_t)cw * (size_t)ch * 4u > sizeof(g_jpeg_rgba)) return PF_E_MEM;
    if (!g_jpeg_inited) {
        pf_logf("jpeg: init");
        pf_log_flush();
        if (sceJpegInitMJpeg() < 0) {
            pf_logf("jpeg: sceJpegInitMJpeg failed");
            return PF_E_UNSUPPORTED;
        }
        g_jpeg_inited = 1;
        g_jpeg_ctx_w = 0;
        g_jpeg_ctx_h = 0;
    }
    if (g_jpeg_ctx_w != cw || g_jpeg_ctx_h != ch) {
        if (g_jpeg_ctx_w > 0) sceJpegDeleteMJpeg();
        pf_logf("jpeg: create %dx%d", cw, ch);
        pf_log_flush();
        if (sceJpegCreateMJpeg(cw, ch) < 0) {
            pf_logf("jpeg: create %dx%d failed", cw, ch);
            g_jpeg_ctx_w = 0;
            g_jpeg_ctx_h = 0;
            return PF_E_UNSUPPORTED;
        }
        g_jpeg_ctx_w = cw;
        g_jpeg_ctx_h = ch;
    }
    /* The JPEG decoder reads its input through DMA, so the bytes the network
     * thread just wrote must be flushed out of the data cache first. */
    sceKernelDcacheWritebackRange((void *)(uintptr_t)data, (SceSize)len);
    pf_logf("jpeg: decode %d bytes", (int)len);
    pf_log_flush();
    ret = sceJpegDecodeMJpeg((u8 *)(uintptr_t)data, (SceSize)len, g_jpeg_rgba, 0);
    pf_logf("jpeg: decode ret 0x%08x", (unsigned)ret);
    pf_log_flush();
    if (ret < 0) {
        pf_logf("jpeg: decode %dx%d %d bytes failed 0x%08x", jw, jh,
                (int)len, (unsigned)ret);
        return PF_E_PARSE;
    }
    *w = (ret >> 16) & 0xFFFF;
    *h = ret & 0xFFFF;
    if (*w <= 0 || *h <= 0 || *w > cw || *h > ch) { *w = jw; *h = jh; }
    /* The decoded pixels are written by DMA too; drop the stale cache lines. */
    sceKernelDcacheInvalidateRange(g_jpeg_rgba, (SceSize)(cw * ch * 4));
    /* Output rows use the created width as stride, so compact them when the
     * image is narrower or shorter than the context. */
    if (*w != cw) {
        for (y = 0; y < *h; y++)
            memmove(g_jpeg_rgba + (size_t)y * *w * 4,
                    g_jpeg_rgba + (size_t)y * cw * 4, (size_t)*w * 4);
    }
    *rgba = g_jpeg_rgba;
    return PF_OK;
}

/* sceJpeg and sceMpeg share the codec hardware.  A poster decode leaves the
 * JPEG unit holding it, which makes sceMpegCreate fail (or worse), so drop it
 * before video starts; the next poster decode reinitialises it. */
void port_jpeg_shutdown(void)
{
    if (!g_jpeg_inited) return;
    if (g_jpeg_ctx_w > 0) sceJpegDeleteMJpeg();
    sceJpegFinishMJpeg();
    g_jpeg_inited = 0;
    g_jpeg_ctx_w = 0;
    g_jpeg_ctx_h = 0;
}

/* ----------------------------------------------------------- deferred ports */
static unsigned g_audio_calls, g_decode_calls;

int port_audio_open(int rate, int channels)
{
    (void)rate; (void)channels;
    g_audio_calls++;
    return PF_E_UNSUPPORTED;
}

void port_audio_close(void) {}
int port_decode_open(int width, int height)
{
    (void)width; (void)height;
    g_decode_calls++;
    return PF_E_UNSUPPORTED;
}

void port_decode_close(void) {}
unsigned port_audio_calls(void) { return g_audio_calls; }
unsigned port_decode_calls(void) { return g_decode_calls; }

/* -------------------------------------------------------------------- osk */
static int g_osk_open;
static SceUtilityOskParams g_osk_params;
static SceUtilityOskData g_osk_data;
static uint16_t g_osk_desc[128];
static uint16_t g_osk_in[128];
static uint16_t g_osk_out[256];

static void utf8_to_u16(const char *s, uint16_t *dst, size_t cap)
{
    size_t n = 0;
    while (s && *s && n + 1 < cap) {
        unsigned char c = (unsigned char)*s++;
        if (c < 0x80) dst[n++] = c;
        else if ((c & 0xE0) == 0xC0 && *s) {
            unsigned cp = ((c & 0x1F) << 6) | ((unsigned char)*s++ & 0x3F);
            dst[n++] = cp < 0x10000 ? (uint16_t)cp : '?';
        } else dst[n++] = '?';
    }
    dst[n] = 0;
}

static void u16_to_utf8(const uint16_t *s, char *dst, size_t cap)
{
    size_t n = 0;
    while (s && *s && n + 4 < cap) {
        unsigned cp = *s++;
        if (cp < 0x80) dst[n++] = (char)cp;
        else if (cp < 0x800) {
            dst[n++] = (char)(0xC0 | (cp >> 6));
            dst[n++] = (char)(0x80 | (cp & 0x3F));
        } else {
            dst[n++] = (char)(0xE0 | (cp >> 12));
            dst[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            dst[n++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    dst[n] = 0;
}

PfResult port_osk_open(const PortOskDesc *desc)
{
    int lang = 1;
    int swap = 0;
    if (!desc || g_osk_open) return PF_E_BUSY;
    memset(&g_osk_params, 0, sizeof(g_osk_params));
    memset(&g_osk_data, 0, sizeof(g_osk_data));
    memset(g_osk_desc, 0, sizeof(g_osk_desc));
    memset(g_osk_in, 0, sizeof(g_osk_in));
    memset(g_osk_out, 0, sizeof(g_osk_out));
    utf8_to_u16(desc->title, g_osk_desc, PF_ARRAY_LEN(g_osk_desc));
    utf8_to_u16(desc->initial, g_osk_in, PF_ARRAY_LEN(g_osk_in));

    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, &lang);
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_BUTTON_SWAP, &swap);
    g_osk_params.base.size = sizeof(g_osk_params);
    g_osk_params.base.language = lang;
    g_osk_params.base.buttonSwap = swap;
    g_osk_params.base.graphicsThread = 0x11;
    g_osk_params.base.accessThread = 0x13;
    g_osk_params.base.fontThread = 0x12;
    g_osk_params.base.soundThread = 0x10;
    g_osk_params.datacount = 1;
    g_osk_params.data = &g_osk_data;
    g_osk_params.state = PSP_UTILITY_OSK_DIALOG_NONE;

    g_osk_data.language = PSP_UTILITY_OSK_LANGUAGE_ENGLISH;
    g_osk_data.inputtype = desc->numeric ? PSP_UTILITY_OSK_INPUTTYPE_LATIN_DIGIT
                                         : PSP_UTILITY_OSK_INPUTTYPE_ALL;
    g_osk_data.lines = 1;
    g_osk_data.desc = g_osk_desc;
    g_osk_data.intext = g_osk_in;
    g_osk_data.outtext = g_osk_out;
    g_osk_data.outtextlength = (int)PF_ARRAY_LEN(g_osk_out);
    g_osk_data.outtextlimit = desc->max_chars > 0 ? desc->max_chars : 120;
    g_osk_data.result = PSP_UTILITY_OSK_RESULT_UNCHANGED;

    if (sceUtilityOskInitStart(&g_osk_params) < 0) return PF_E_UNSUPPORTED;
    g_osk_open = 1;
    return PF_OK;
}

int port_osk_poll(char *out, size_t cap)
{
    int status;
    if (!g_osk_open) return PF_E_UNSUPPORTED;
    status = sceUtilityOskGetStatus();
    switch (status) {
    case PSP_UTILITY_DIALOG_INIT:
    case PSP_UTILITY_DIALOG_VISIBLE:
        sceUtilityOskUpdate(1);
        return 0;
    case PSP_UTILITY_DIALOG_QUIT:
        sceUtilityOskShutdownStart();
        return 0;
    case PSP_UTILITY_DIALOG_FINISHED:
    case PSP_UTILITY_DIALOG_NONE:
        break;
    default:
        if (status < 0) {
            g_osk_open = 0;
            return PF_E_CANCEL;
        }
        return 0;
    }
    g_osk_open = 0;
    if (g_osk_data.result == PSP_UTILITY_OSK_RESULT_CANCELLED) return PF_E_CANCEL;
    u16_to_utf8(g_osk_out, out, cap);
    return 1;
}

/* -------------------------------------------------------------- diagnostics */
void port_log_write(const char *text, size_t len) { (void)text; (void)len; }
int port_logging_available(void) { return 1; }

void port_memory_info(uint32_t *free_bytes, uint32_t *max_block)
{
    if (free_bytes) *free_bytes = (uint32_t)sceKernelTotalFreeMemSize();
    if (max_block) *max_block = (uint32_t)sceKernelMaxFreeMemSize();
}

const char *port_platform_name(void) { return "PSP"; }

void port_nickname(char *buf, size_t cap)
{
    if (sceUtilityGetSystemParamString(PSP_SYSTEMPARAM_ID_STRING_NICKNAME, buf,
                                       (int)cap) < 0 || !buf[0])
        pf_strlcpy(buf, "PSP", cap);
}

int port_hw_id(uint8_t *out, size_t cap)
{
    /* The WLAN MAC is the only stable, unique identity a user-mode EBOOT can
     * read.  Reading it may need the network modules loaded, which is silent
     * and also needed later for Jellyfin. */
    static uint8_t mac[6];
    static int state;   /* 0 unknown, 1 ready, -1 unavailable */
    int i, nonzero = 0;

    if (state == 0) {
        if (sceWlanGetEtherAddr(mac) < 0) {
            sceUtilityLoadNetModule(PSP_NET_MODULE_COMMON);
            sceUtilityLoadNetModule(PSP_NET_MODULE_INET);
            if (sceWlanGetEtherAddr(mac) < 0) state = -1;
        }
        if (state == 0) {
            for (i = 0; i < 6; i++) nonzero |= mac[i];
            state = nonzero ? 1 : -1;
            pf_logf("hwid: wlan mac %s", state > 0 ? "ready" : "unavailable");
        }
    }
    if (state < 0 || !out || cap < sizeof(mac)) return 0;
    memcpy(out, mac, sizeof(mac));
    return (int)sizeof(mac);
}

/* --------------------------------------------------------- large buffers */
static SceUID g_large_uid = -1;

void *port_mem_alloc_large(size_t bytes)
{
    void *p;
    if (g_large_uid >= 0) return NULL;
    g_large_uid = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER,
                                                "aglantha-video", PSP_SMEM_Low,
                                                (SceSize)bytes, NULL);
    if (g_large_uid < 0) return NULL;
    p = sceKernelGetBlockHeadAddr(g_large_uid);
    if (!p) { sceKernelFreePartitionMemory(g_large_uid); g_large_uid = -1; }
    return p;
}

void port_mem_free_large(void *ptr)
{
    (void)ptr;
    if (g_large_uid >= 0) {
        sceKernelFreePartitionMemory(g_large_uid);
        g_large_uid = -1;
    }
}

/* ------------------------------------------------------------------- video */
#define VID_STRIDE      512
/* The engine writes whole macroblock rows and the NAL API needs headroom:
 * a 480x204 picture is fed to a 512x288 surface. */
#define VID_MAX_H       288
#define VID_SURF_BYTES  (VID_STRIDE * VID_MAX_H * 2)
#define VID_VRAM_OFF    (2 * FB_SIZE)
#define VID_VRAM_PTR(n) ((void *)(uintptr_t)(0x04000000u + VID_VRAM_OFF + \
                         (size_t)(n) * VID_SURF_BYTES))
#define VID_DEC_BYTES   (2u * 1024u * 1024u)
#define VID_AU_OFF      0x100000u

/* The access-unit description sceMpegGetAvcNalAu takes.  It is not in the
 * SDK headers; the layout is fixed by the firmware. */
typedef struct PfAvcNal {
    void   *sps;
    int32_t sps_len;
    void   *pps;
    int32_t pps_len;
    int32_t prefix_len;
    void   *data;
    int32_t data_len;
    int32_t mode;
} PfAvcNal;

SceInt32 sceMpegGetAvcNalAu(SceMpeg *mpeg, PfAvcNal *nal, SceMpegAu *au);

typedef struct VideoCtx {
    PfVideoStream *stream;
    int  src_w, src_h;
    int  got_frame;

    SceMpeg          mpeg;
    SceMpegRingbuffer ring;
    void            *work;
    void            *dec_block;
    uint8_t          au_raw[64] __attribute__((aligned(64)));
    uint8_t         *frame;

    volatile int frames;
    volatile int paused;
    volatile int video_seek_ms;
    volatile int audio_seek_ms;
    volatile int finished;
    volatile int failed;
    char         err[160];

    PfAudioStream *astream;
    int          audio_ch;
    int          audio_src;
    int          audio_edram;
    int          audio_pcm;
    volatile int audio_frames;

    /* Master media clock: the audio hardware is the reference, so picture
     * timing follows what is actually being heard.  audio_ms is the media
     * time of the audio ring that has been handed to the output channel. */
    volatile int      audio_clock;
    volatile uint32_t audio_ms;
    uint64_t          audio_played;
    /* Fallback for a stream without audio; advanced by the video thread only
     * while playback is not paused. */
    uint32_t          wall_ms;
    uint32_t          wall_last;

    volatile int stop;
    PortThread  *thread;
    PortThread  *athread;
} VideoCtx;

static VideoCtx *g_video;
static int g_video_wedged;
/* The last decoded VRAM surface, kept after close so a seek can leave the
 * picture on screen while the next stream is negotiated. */
static uint8_t *g_hold_frame;
static int g_hold_w, g_hold_h, g_hold_valid;
static SceUID g_dec_uid = -1;
static void *g_dec_base;

/* A 4 MB block at a 4 MB boundary: sceMpegCreate takes it as the ME "ddrtop".
 * Try low memory first (usually aligned), then high memory: the top of the
 * user partition is also 4 MB aligned, so this avoids the old 8 MB fallback
 * when only ~6 MB is free (e.g. when launched from PSPLINK). */
static void *video_block_try(int type, size_t bytes)
{
    const size_t align = 4u * 1024u * 1024u;
    SceUID uid;
    void *base;

    uid = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER, "aglantha-dec",
                                        type, (SceSize)bytes, NULL);
    if (uid < 0) return NULL;
    base = sceKernelGetBlockHeadAddr(uid);
    if (base && (((uintptr_t)base & (align - 1u)) == 0)) {
        g_dec_uid = uid;
        g_dec_base = base;
        return base;
    }
    sceKernelFreePartitionMemory(uid);
    return NULL;
}

static void *video_block_alloc(size_t bytes)
{
    const size_t align = 4u * 1024u * 1024u;
    SceUID uid;
    void *base, *p;

    p = video_block_try(PSP_SMEM_Low, bytes);
    if (p) return p;
    p = video_block_try(PSP_SMEM_High, bytes);
    if (p) return p;

    uid = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER, "aglantha-dec",
                                        PSP_SMEM_Low, (SceSize)(bytes + align),
                                        NULL);
    if (uid < 0) return NULL;
    base = sceKernelGetBlockHeadAddr(uid);
    if (!base) {
        sceKernelFreePartitionMemory(uid);
        return NULL;
    }
    p = (void *)(((uintptr_t)base + align - 1u) & ~(align - 1u));
    if ((uint8_t *)p + bytes > (uint8_t *)base + bytes + align) {
        sceKernelFreePartitionMemory(uid);
        return NULL;
    }
    g_dec_uid = uid;
    g_dec_base = base;
    return p;
}

static void video_block_free(void)
{
    if (g_dec_uid >= 0) {
        sceKernelFreePartitionMemory(g_dec_uid);
        g_dec_uid = -1;
        g_dec_base = NULL;
    }
}

#define VID_SAMPLE_CAP (256u * 1024u)
static uint8_t g_sample[VID_SAMPLE_CAP] __attribute__((aligned(64)));

/* ---------------------------------------------------------------- audio */
#define AUD_FRAME_CAP   (8u * 1024u)
#define AUD_IN_BYTES    0x609u
#define AUD_SAMPLES     1024
#define AUD_PCM_BYTES   (AUD_SAMPLES * 2u * 2u)

/* Offsets inside the sceAudiocodec context the firmware reads. */
#define ACTX_ERR        (0x08 / 4)
#define ACTX_IN_BUF     (0x18 / 4)
#define ACTX_IN_SIZE    (0x1C / 4)
#define ACTX_OUT_BUF    (0x20 / 4)
#define ACTX_OUT_BYTES  (0x24 / 4)
#define ACTX_RATE       (0x28 / 4)

static unsigned long g_aac_ctx[128] __attribute__((aligned(64)));
static uint8_t g_aac_in[AUD_IN_BYTES] __attribute__((aligned(64)));
static uint8_t g_aac_frame[AUD_FRAME_CAP] __attribute__((aligned(64)));
static int16_t g_pcm[2][AUD_SAMPLES * 2] __attribute__((aligned(64)));
static volatile int g_audio_gain_q8 = 256;
static int g_audio_clipped;

/* Off/+3/+6/+9/+12/+15/+18 dB as Q8 multipliers. */
static const int g_audio_boost_q8[7] = { 256, 362, 512, 724, 1024, 1448, 2048 };

void port_audio_set_boost_db(int db)
{
    int q8;
    if (db < 0) db = 0;
    if (db > 18) db = 18;
    db -= db % 3;
    q8 = g_audio_boost_q8[db / 3];
    if (q8 == g_audio_gain_q8) return;
    g_audio_gain_q8 = q8;
    pf_logf("audio: boost %+d dB", db);
}

static int audio_open(VideoCtx *v, PfAudioStream *s)
{
    int rc;
    if (!s || s->magic != PF_ASTREAM_MAGIC || s->asc_len < 2) return -1;
    v->astream = s;
    v->audio_ch = -1;
    memset(g_aac_ctx, 0, sizeof(g_aac_ctx));
    memset(g_pcm, 0, sizeof(g_pcm));
    g_audio_clipped = 0;
    g_aac_ctx[ACTX_RATE] = (unsigned long)(s->sample_rate > 0
                                            ? s->sample_rate : 44100);
    pf_logf("audio: codec check");
    pf_log_flush();
    if (sceAudiocodecCheckNeedMem(g_aac_ctx, PSP_CODEC_AAC) < 0) {
        pf_logf("audio: sceAudiocodecCheckNeedMem failed");
        return -1;
    }
    pf_logf("audio: codec edram");
    pf_log_flush();
    if (sceAudiocodecGetEDRAM(g_aac_ctx, PSP_CODEC_AAC) < 0) {
        pf_logf("audio: sceAudiocodecGetEDRAM failed");
        return -1;
    }
    v->audio_edram = 1;
    pf_logf("audio: codec init");
    pf_log_flush();
    if (sceAudiocodecInit(g_aac_ctx, PSP_CODEC_AAC) < 0) {
        pf_logf("audio: sceAudiocodecInit failed");
        return -1;
    }
    /* The rate-converting channel lets Jellyfin's 48 kHz AAC play without a
     * software resampler.  Fall back to the fixed 44.1 kHz channel if the
     * firmware refuses it. */
    pf_logf("audio: reserve %d Hz", s->sample_rate);
    pf_log_flush();
    rc = sceAudioSRCChReserve(AUD_SAMPLES,
                              s->sample_rate > 0 ? s->sample_rate : 44100, 2);
    pf_logf("audio: reserve rc %d", rc);
    pf_log_flush();
    if (rc >= 0) {
        v->audio_src = 1;
        v->audio_ch = rc;
    } else {
        rc = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, AUD_SAMPLES,
                               PSP_AUDIO_FORMAT_STEREO);
        if (rc < 0) {
            pf_logf("audio: no output channel 0x%08x", (unsigned)rc);
            return -1;
        }
        v->audio_ch = rc;
    }
    pf_logf("audio: open, %d Hz, %d ch, asc %d bytes", s->sample_rate,
            s->channels, s->asc_len);
    return 0;
}

static void audio_close(VideoCtx *v)
{
    if (v->audio_src) {
        sceAudioSRCChRelease();
        v->audio_src = 0;
        v->audio_ch = -1;
    } else if (v->audio_ch >= 0) {
        sceAudioChRelease(v->audio_ch);
        v->audio_ch = -1;
    }
    if (v->audio_edram) {
        sceAudiocodecReleaseEDRAM(g_aac_ctx);
        v->audio_edram = 0;
    }
    v->astream = NULL;
}

/* Advances the master clock by one decoded AAC frame.  Called for a frame
 * that was played and also for one that failed to decode, so the picture
 * follows the media timeline instead of waiting on a stopped clock. */
static void audio_clock_advance(VideoCtx *v, int rate)
{
    uint32_t half = (uint32_t)(AUD_SAMPLES * 500u / (uint32_t)rate);
    v->audio_played += AUD_SAMPLES;
    /* The clock counts whole output buffers; centring it on the buffer keeps
     * the error to half a frame either way instead of a constant lead. */
    v->audio_ms = (uint32_t)(v->audio_played * 1000u / (uint64_t)rate) - half;
    v->audio_clock = 1;
}

static void audio_thread(void *arg)
{
    VideoCtx *v = (VideoCtx *)arg;
    int rate = (v->astream && v->astream->sample_rate > 0)
             ? v->astream->sample_rate : 44100;
    for (;;) {
        const uint8_t *data = NULL;
        size_t len = 0;
        PfAudioStreamSample s;
        int16_t *pcm;
        uint32_t in_size;
        int taken, rc;

        if (v->stop) break;
        while (v->paused && !v->stop) port_sleep_ms(20);
        if (v->stop) break;
        while (v->audio_seek_ms > 0 && !v->stop) {
            taken = pf_astream_take(v->astream, g_aac_frame,
                                    sizeof(g_aac_frame), &data, &len, &s);
            if (taken == 0) { port_sleep_ms(5); continue; }
            if (taken < 0) break;
            /* A skipped frame still advances media time, so the picture
             * catches the same position when the fast-forward ends. */
            audio_clock_advance(v, rate);
            if ((int)v->astream->read_ms >= v->audio_seek_ms) {
                v->audio_seek_ms = 0;
                break;
            }
        }
        if (v->stop) break;
        while (v->video_seek_ms > 0 && !v->stop) port_sleep_ms(5);
        if (v->stop) break;
        taken = pf_astream_take(v->astream, g_aac_frame, sizeof(g_aac_frame),
                                &data, &len, &s);
        if (taken == 0) {
            port_sleep_ms(5);
            continue;
        }
        if (taken == -3) {
            snprintf(v->err, sizeof(v->err), "playback interrupted");
            v->failed = 1;
            break;
        }
        if (taken == -1) break;
        if (taken < 0 || !data || len == 0) {
            pf_logf("audio: frame does not fit the decoder buffer");
            continue;
        }

        v->audio_pcm ^= 1;
        pcm = g_pcm[v->audio_pcm];
        in_size = len < AUD_IN_BYTES ? AUD_IN_BYTES : (uint32_t)len;
        if (in_size > sizeof(g_aac_in)) in_size = sizeof(g_aac_in);
        memset(g_aac_in, 0, sizeof(g_aac_in));
        memcpy(g_aac_in, data, len < sizeof(g_aac_in) ? len : sizeof(g_aac_in));
        sceKernelDcacheWritebackRange(g_aac_in, (unsigned)((in_size + 63u) & ~63u));

        g_aac_ctx[ACTX_IN_BUF] = (unsigned long)(uintptr_t)g_aac_in;
        g_aac_ctx[ACTX_IN_SIZE] = in_size;
        g_aac_ctx[ACTX_OUT_BUF] = (unsigned long)(uintptr_t)pcm;
        g_aac_ctx[ACTX_ERR] = 0;
        g_aac_ctx[ACTX_OUT_BYTES] = AUD_PCM_BYTES;
        memset(pcm, 0, AUD_PCM_BYTES);

        rc = sceAudiocodecDecode(g_aac_ctx, PSP_CODEC_AAC);
        if (rc < 0 || g_aac_ctx[ACTX_ERR] != 0) {
            if (v->audio_frames == 0) {
                pf_logf("audio: decode failed 0x%08x err %u", (unsigned)rc,
                        (unsigned)g_aac_ctx[ACTX_ERR]);
                pf_log_flush();
            }
            audio_clock_advance(v, rate);
            continue;
        }
        sceKernelDcacheInvalidateRange(pcm, AUD_PCM_BYTES);
        if (g_audio_gain_q8 > 256) {
            g_audio_clipped += pf_pcm_gain(pcm, AUD_SAMPLES * 2u,
                                           g_audio_gain_q8);
            sceKernelDcacheWritebackRange(pcm, AUD_PCM_BYTES);
        }
        if (v->audio_src)
            sceAudioSRCOutputBlocking(PSP_AUDIO_VOLUME_MAX, pcm);
        else
            sceAudioOutputBlocking(v->audio_ch, PSP_AUDIO_VOLUME_MAX, pcm);
        v->audio_frames++;
        audio_clock_advance(v, rate);
    }
    /* The audio is done; let the picture tail continue from the last heard
     * position against wall time. */
    v->wall_ms = v->audio_ms;
    v->wall_last = port_now_ms();
    v->audio_clock = 0;
    if (g_audio_clipped)
        pf_logf("audio: boost clipped %d samples", g_audio_clipped);
    pf_logf("audio: end (%d frames)", v->audio_frames);
    pf_log_flush();
}

/* How far ahead of the media clock a picture may be shown: roughly the time
 * the Media Engine needs to turn an access unit into a picture. */
#define AV_LEAD_MS 10

/* The media time the picture should be showing.  Audio is the reference
 * while it plays; otherwise wall time advances only while playback does. */
static uint32_t video_master_ms(VideoCtx *v)
{
    uint32_t now;
    if (v->audio_clock) {
        /* Keep the shared position (OSD, seek) on the heard clock. */
        v->wall_ms = v->audio_ms;
        v->wall_last = port_now_ms();
        return v->audio_ms;
    }
    now = port_now_ms();
    if (v->wall_last && !v->paused) v->wall_ms += now - v->wall_last;
    v->wall_last = now;
    return v->wall_ms;
}

static void video_thread(void *arg)
{
    VideoCtx *v = (VideoCtx *)arg;
    SceMpegAu *au = (SceMpegAu *)(void *)v->au_raw;
    const uint8_t *data = NULL;
    size_t len = 0;
    PfVideoStreamSample s;
    int have = 0;
    int first = 1;

    v->wall_last = port_now_ms();

    for (;;) {
        PfAvcNal nal;
        void *dst[4];
        SceInt32 pics = 0;
        uint32_t master = 0;
        int32_t delta = 0;
        int rc, taken, seeking, paced = 0;

        if (v->stop) break;
        if (v->paused) {
            while (v->paused && !v->stop) port_sleep_ms(20);
            v->wall_last = port_now_ms();   /* do not count the pause */
        }
        if (v->stop) break;

        if (!have) {
            taken = pf_vstream_take(v->stream, g_sample, sizeof(g_sample),
                                    &data, &len, &s);
            if (taken == 0) {
                port_sleep_ms(5);
                continue;
            }
            if (taken == -3) {
                snprintf(v->err, sizeof(v->err), "playback interrupted");
                v->failed = 1;
                break;
            }
            if (taken == -1) {
                v->finished = 1;
                break;
            }
            if (taken < 0 || !data || len == 0) {
                snprintf(v->err, sizeof(v->err),
                         "audio/video sample too large");
                v->failed = 1;
                break;
            }
            have = 1;
        }

        seeking = v->video_seek_ms > 0 &&
                  (int)v->stream->read_ms < v->video_seek_ms;
        if (v->video_seek_ms == 0) {
            /* Present at the sample's media time, measured against the
             * master clock.  When late (a stall or a slow decode), skip the
             * wait and keep decoding; the next iteration re-checks and the
             * picture converges back to the audio instead of drifting away
             * for good.  During an in-ring seek the audio thread is parked
             * until the fast-forward ends, so it must not be waited on. */
            paced = 1;
            master = video_master_ms(v);
            delta = (int32_t)(s.pts_ms - master);
            if (delta > AV_LEAD_MS) {
                int wait = delta - AV_LEAD_MS;
                port_sleep_ms(wait > 20 ? 20 : wait);
                continue;
            }
        }
        /* The engine reads the sample directly and does not snoop the CPU
         * cache. */
        sceKernelDcacheWritebackRange(g_sample, (unsigned)((len + 63u) & ~63u));

        memset(&nal, 0, sizeof(nal));
        nal.sps = (void *)v->stream->sps;
        nal.sps_len = v->stream->sps_len;
        nal.pps = (void *)v->stream->pps;
        nal.pps_len = v->stream->pps_len;
        nal.prefix_len = v->stream->nal_len;
        nal.data = (void *)(uintptr_t)data;
        nal.data_len = (int32_t)len;
        nal.mode = first ? 3 : 0;

        au->iPtsMSB = 0xFFFFFFFFu;
        au->iPts = 0xFFFFFFFFu;
        au->iDtsMSB = 0xFFFFFFFFu;
        au->iDts = 0xFFFFFFFFu;

        rc = sceMpegGetAvcNalAu(&v->mpeg, &nal, au);
        if (rc != 0) {
            snprintf(v->err, sizeof(v->err),
                     "sceMpegGetAvcNalAu failed 0x%08x", (unsigned)rc);
            v->failed = 1;
            break;
        }

        dst[0] = v->frame;
        dst[1] = v->frame;
        dst[2] = v->frame;
        dst[3] = v->frame;
        rc = sceMpegAvcDecode(&v->mpeg, au, VID_STRIDE, dst, &pics);
        if (rc != 0) {
            snprintf(v->err, sizeof(v->err),
                     "sceMpegAvcDecode failed 0x%08x", (unsigned)rc);
            v->failed = 1;
            break;
        }
        if (pics > 0) {
            first = 0;
            if (!seeking) {
                if (v->video_seek_ms > 0) {
                    /* The seek target is reached; the audio thread skipped
                     * the same span, so its clock is at the picture. */
                    v->video_seek_ms = 0;
                    v->wall_ms = s.pts_ms;
                    v->wall_last = port_now_ms();
                }
                v->got_frame = 1;
                v->frames++;
                if (v->frames == 1) {
                    pf_logf("video: first picture decoded");
                    pf_log_flush();
                } else if (paced && (v->frames % 120) == 0) {
                    pf_logf("av: clock %u, video %u, delta %d ms",
                            (unsigned)master, (unsigned)s.pts_ms, (int)delta);
                }
            }
        }
        have = 0;
    }

    if (!v->failed && !v->stop) {
        v->finished = 1;
        pf_logf("video: end of stream (%d pictures)", v->frames);
        pf_log_flush();
    } else if (v->failed) {
        pf_logf("video: %s", v->err);
        pf_log_flush();
    }
}

PfResult port_video_open(const void *window, const void *audio, size_t len,
                         int seek_ms)
{
    PfVideoStream *stream = (PfVideoStream *)window;
    VideoCtx *v;
    SceMpegAvcMode mode;
    int mpeg_size;

    port_video_close();
    if (g_video_wedged) {
        pf_logf("video: previous decoder wedged the Media Engine; reboot the PSP");
        return PF_E_UNSUPPORTED;
    }
    if (!stream || len < sizeof(*stream) || stream->magic != PF_VSTREAM_MAGIC ||
        stream->sps_len <= 0 || stream->pps_len <= 0 ||
        stream->data_off > len)
        return PF_E_ARG;

    port_jpeg_shutdown();
    port_av_ensure();

    v = (VideoCtx *)pf_mem_calloc(1, sizeof(*v));
    if (!v) return PF_E_MEM;
    v->stream = stream;
    v->video_seek_ms = seek_ms > 0 ? seek_ms : 0;
    v->audio_seek_ms = seek_ms > 0 ? seek_ms : 0;
    v->audio_ch = -1;
    /* Sound must claim the codec hardware before the ME is created; the other
     * order leaves video without chroma on real hardware. */
    if (audio && audio_open(v, (PfAudioStream *)audio) != 0) {
        pf_logf("video: continuing without audio");
        audio_close(v);
    }
    v->src_w = stream->width > 0 ? stream->width : 480;
    v->src_h = stream->height > 0 ? stream->height : 272;

    /* sceMpegQueryMemSize needs sceMpegInit first. */
    v->dec_block = video_block_alloc(VID_DEC_BYTES);
    if (!v->dec_block) {
        pf_strlcpy(v->err, "out of memory for the decoder block",
                   sizeof(v->err));
        goto fail;
    }
    pf_logf("video: decoder block %u KB, free %u KB",
            (unsigned)(VID_DEC_BYTES / 1024u),
            (unsigned)(sceKernelTotalFreeMemSize() / 1024));
    if (sceMpegInit() < 0) {
        sceMpegFinish();
        if (sceMpegInit() < 0) {
            pf_strlcpy(v->err, "sceMpegInit failed", sizeof(v->err));
            goto fail;
        }
    }
    mpeg_size = sceMpegQueryMemSize(1);   /* the SD mode */
    if (mpeg_size <= 0) {
        pf_strlcpy(v->err, "sceMpegQueryMemSize failed", sizeof(v->err));
        goto fail;
    }
    v->work = memalign(64, (size_t)mpeg_size);
    if (!v->work) {
        pf_strlcpy(v->err, "out of memory for the decoder work area",
                   sizeof(v->err));
        goto fail;
    }
    pf_logf("video: ME work %d KB, free %u KB", mpeg_size / 1024,
            (unsigned)(sceKernelTotalFreeMemSize() / 1024));
    if (sceMpegCreate(&v->mpeg, v->work, mpeg_size, &v->ring, VID_STRIDE, 1,
                      (SceInt32)(uintptr_t)v->dec_block) < 0) {
        pf_strlcpy(v->err, "sceMpegCreate failed", sizeof(v->err));
        goto fail;
    }
    memset(v->au_raw, 0xFF, sizeof(v->au_raw));
    if (sceMpegInitAu(&v->mpeg, (uint8_t *)v->dec_block + VID_AU_OFF,
                      (SceMpegAu *)(void *)v->au_raw) < 0) {
        pf_strlcpy(v->err, "sceMpegInitAu failed", sizeof(v->err));
        goto fail;
    }
    mode.iUnk0 = -1;
    mode.iPixelFormat = 0;            /* SCE_MPEG_AVC_FORMAT_5650 */
    if (sceMpegAvcDecodeMode(&v->mpeg, &mode) < 0) {
        pf_strlcpy(v->err, "sceMpegAvcDecodeMode failed", sizeof(v->err));
        goto fail;
    }

    /* The parameter sets live in the window header; the engine reads them
     * directly. */
    sceKernelDcacheWritebackRange(stream, (unsigned)((sizeof(*stream) + 63u) & ~63u));

    v->frame = (uint8_t *)VID_VRAM_PTR(0);
    g_video = v;
    if (port_thread_start(&v->thread, "video", video_thread, v, 64) != PF_OK) {
        pf_strlcpy(v->err, "could not start the video thread", sizeof(v->err));
        goto fail;
    }
    if (v->astream &&
        port_thread_start(&v->athread, "audio", audio_thread, v, 32) != PF_OK) {
        pf_logf("video: could not start the audio thread");
        v->athread = NULL;
    }
    pf_logf("video: %dx%d stream, %u bytes window, seek %d ms, block %p",
            v->src_w, v->src_h, (unsigned)len, seek_ms, v->dec_block);
    return PF_OK;

fail:
    if (g_video == v) g_video = NULL;
    pf_logf("video: open failed: %s", v->err);
    audio_close(v);
    if (v->mpeg) sceMpegDelete(&v->mpeg);
    sceMpegFinish();
    free(v->work);
    video_block_free();
    pf_mem_free(v);
    return PF_E_UNSUPPORTED;
}

static int video_source(const uint8_t **frame, int *src_w, int *src_h)
{
    if (g_video && g_video->got_frame) {
        *frame = g_video->frame;
        *src_w = g_video->src_w;
        *src_h = g_video->src_h;
        return 1;
    }
    if (g_hold_valid && g_hold_frame) {
        *frame = g_hold_frame;
        *src_w = g_hold_w;
        *src_h = g_hold_h;
        return 1;
    }
    return 0;
}

const void *port_video_frame(int *src_w, int *src_h)
{
    const uint8_t *frame;
    int w, h;
    if (!video_source(&frame, &w, &h)) return NULL;
    if (src_w) *src_w = w;
    if (src_h) *src_h = h;
    return frame;
}

void port_video_draw(int x, int y, int w, int h)
{
    const uint8_t *frame;
    int sw, sh;
    if (w <= 0 || h <= 0) return;
    if (!video_source(&frame, &sw, &sh)) return;
    if (sw > w || sh > h) return;
    sceGuCopyImage(GU_PSM_5650, 0, 0, sw, sh, VID_STRIDE,
                   (void *)(uintptr_t)frame, x, y, FB_STRIDE,
                   (void *)(uintptr_t)(0x04000000u + g_draw_off));
}

void port_video_pause(int paused)
{
    if (g_video) g_video->paused = paused ? 1 : 0;
}

int port_video_position_ms(void)
{
    if (!g_video) return 0;
    /* The OSD and the seek target follow the master clock, not the ring
     * cursor: the clock is what the picture is scheduled against. */
    return (int)(g_video->audio_clock ? g_video->audio_ms : g_video->wall_ms);
}

int port_video_frames(void) { return g_video ? g_video->frames : 0; }
int port_video_finished(void) { return g_video ? g_video->finished : 0; }
int port_video_failed(void) { return g_video ? g_video->failed : 0; }
const char *port_video_error(void) { return g_video ? g_video->err : ""; }

void port_video_close(void)
{
    VideoCtx *v = g_video;
    if (!v) return;
    if (v->got_frame) {
        g_hold_frame = v->frame;
        g_hold_w = v->src_w;
        g_hold_h = v->src_h;
        g_hold_valid = 1;
    }
    g_video = NULL;
    v->stop = 1;
    if (v->athread) {
        if (port_thread_join(v->athread, 1500) == PF_OK)
            port_thread_destroy(v->athread);
        v->athread = NULL;
    }
    if (v->thread) {
        if (port_thread_join(v->thread, 3000) == PF_OK)
            port_thread_destroy(v->thread);
        else {
            /* Never tear the ME down under a thread that is inside it. */
            audio_close(v);
            g_video_wedged = 1;
            pf_logf("video: decoder stuck in the Media Engine; not tearing down");
            return;
        }
    }
    if (v->mpeg) sceMpegDelete(&v->mpeg);
    sceMpegFinish();
    audio_close(v);
    free(v->work);
    video_block_free();
    pf_mem_free(v);
}
