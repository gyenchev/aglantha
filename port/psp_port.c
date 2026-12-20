/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PSP port: GU graphics, controller input, Memory Stick files, Wi-Fi sockets,
 * kernel threads, sceJpeg, sceUtility dialogs and power management. */
#include "port/port.h"
#include "port/psp_internal.h"
#include "base/mem.h"
#include "base/log.h"
#include "base/ppm.h"
#include "base/netprofile.h"

#include <pspkernel.h>
#include <pspinit.h>
#include <systemctrl.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspgu.h>
#include <pspgum.h>
#include <pspiofilemgr.h>
#include <psppower.h>
#include <psprtc.h>
#include <psputility.h>
#include "jelly/jpegdim.h"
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
static uint16_t *g_capture_buf;
static uint32_t g_draw_off;
/* psp_media.c blits decoded frames into the same draw buffer. */
uint32_t psp_gfx_draw_offset(void) { return g_draw_off; }
static int g_font_smooth;
static char g_capture_path[160];
static int g_capture_request;
/* The GE reads vertex data asynchronously, so a buffer must stay untouched
 * until the draw has been submitted and flushed.  One arena per frame, reset
 * after the previous frame's sceGuSync, is enough for the whole UI.  It lives
 * on the heap so the bundled font's .rodata does not shrink the user
 * partition below what the aligned decoder block needs. */
#define GFX_VTX_MAX 24576
static GuVtx *g_vtx;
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
    if (!g_vtx) {
        g_vtx = (GuVtx *)pf_mem_alloc_aligned(
            (size_t)GFX_VTX_MAX * sizeof(GuVtx), 64);
        if (!g_vtx) return PF_E_MEM;
    }
    sceGuInit();
    sceGuStart(GU_DIRECT, g_list);
    sceGuDrawBuffer(GU_PSM_5650, (void *)0, PSP_FB_STRIDE);
    sceGuDispBuffer(480, 272, (void *)PSP_FB_SIZE, PSP_FB_STRIDE);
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
    if (g_vtx) {
        pf_mem_free_aligned(g_vtx);
        g_vtx = NULL;
    }
    if (g_capture_buf) {
        pf_mem_free_aligned(g_capture_buf);
        g_capture_buf = NULL;
    }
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

/* GU_PSM_5650 stores BBBBBGGGGGGRRRRR, while pf_ppm_write takes the host's
 * RGB565 order.  The capture buffer is a private copy, so swap it in place. */
static void capture_to_rgb565(uint16_t *fb, int count)
{
    int i;
    for (i = 0; i < count; i++) {
        uint16_t v = fb[i];
        fb[i] = (uint16_t)(((v & 31u) << 11) | (v & 0x07E0u) | ((v >> 11) & 31u));
    }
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
        if (!g_capture_buf)
            g_capture_buf = (uint16_t *)pf_mem_alloc_aligned(
                (size_t)PSP_FB_STRIDE * PSP_FB_HEIGHT * sizeof(uint16_t), 16);
        if (g_capture_buf) {
            sceGuStart(GU_DIRECT, g_capture_list);
            sceGuCopyImage(GU_PSM_5650, 0, 0, 480, 272, PSP_FB_STRIDE,
                           (void *)(uintptr_t)(0x04000000u + g_draw_off),
                           0, 0, PSP_FB_STRIDE, g_capture_buf);
            sceGuFinish();
            sceGuSync(0, 0);
            capture_to_rgb565(g_capture_buf, PSP_FB_STRIDE * 272);
            pf_ppm_write((const uint8_t *)g_capture_buf, PSP_FB_STRIDE, 480,
                         272, g_capture_path);
        }
        g_capture_request = 0;
    }
    sceDisplayWaitVblankStart();
    sceGuSwapBuffers();
    g_draw_off = g_draw_off == 0 ? PSP_FB_SIZE : 0;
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

void port_ribbon_alpha(int x, int w, const int16_t *top,
                       const int16_t *bottom, uint16_t color, uint8_t alpha)
{
    uint32_t c;
    GuVtx *v;
    int i, count;
    if (!top || !bottom || w <= 0 || alpha == 0) return;
    count = (w + 1) * 2;
    v = vtx_alloc(count);
    c = pack_color(color, alpha);
    for (i = 0; i <= w; i++) {
        GuVtx *a = &v[i * 2];
        GuVtx *b = a + 1;
        a->u = 0; a->v = 0; a->color = c;
        a->x = (float)(x + i); a->y = (float)top[i]; a->z = 0;
        b->u = 0; b->v = 0; b->color = c;
        b->x = (float)(x + i); b->y = (float)bottom[i]; b->z = 0;
    }
    vtx_flush(v, count);
    sceGuDisable(GU_TEXTURE_2D);
    sceGuDrawArray(GU_TRIANGLE_STRIP,
                   GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF |
                   GU_TRANSFORM_2D, count, NULL, v);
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

static volatile int g_hook_lock, g_hook_users, g_hook_changing;

static void hook_lock(void)
{
    while (__sync_lock_test_and_set(&g_hook_lock, 1))
        port_sleep_ms(1);
}

static void hook_unlock(void)
{
    __sync_lock_release(&g_hook_lock);
}

void port_set_wait_hook(PortWaitHook fn, void *ctx)
{
    hook_lock();
    /* Stop new callbacks and wait for the ones in flight before changing the
     * context. */
    g_hook_changing = 1;
    while (g_hook_users) {
        hook_unlock();
        port_sleep_ms(1);
        hook_lock();
    }
    g_wait_hook = fn;
    g_wait_ctx = ctx;
    g_hook_changing = 0;
    hook_unlock();
}

void port_wait_hook(void)
{
    PortWaitHook fn;
    void *ctx;
    hook_lock();
    fn = g_hook_changing ? NULL : g_wait_hook;
    ctx = g_wait_ctx;
    if (fn) g_hook_users++;
    hook_unlock();
    if (fn) {
        fn(ctx);
        hook_lock();
        g_hook_users--;
        hook_unlock();
    }
}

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

int port_battery(int *pct, int *charging)
{
    int p, ac;
    if (!pct || !charging) return 0;
    p = scePowerGetBatteryLifePercent();
    if (p < 0) return 0;
    if (p > 100) p = 100;
    ac = scePowerIsPowerOnline();
    *pct = p;
    *charging = ac == 1;
    return 1;
}
int port_on_psp(void) { return 1; }

/* The running EBOOT cannot replace itself, so the new build is launched from
 * staging/ and commits the swap on its first frames.  The path must be
 * absolute: a relative path leaves the CFW loader in a blank boot. */
int port_update_launch(const char *staged_path)
{
    struct SceKernelLoadExecVSHParam vsh;
    const char *colon;
    int rc;

    colon = staged_path ? strchr(staged_path, ':') : NULL;
    if (!staged_path || !staged_path[0] ||
        (staged_path[0] != '/' && (!colon || colon[1] != '/'))) {
        pf_logf("update: refusing a non-absolute staged path");
        return PF_E_ARG;
    }
    pf_logf("update: launching staged %s", staged_path);
    pf_log_flush();
    memset(&vsh, 0, sizeof(vsh));
    vsh.size = sizeof(vsh);
    vsh.key = "game";
    vsh.unk5 = 0x10000;
    rc = sctrlKernelLoadExecVSHWithApitype(PSP_INIT_APITYPE_MS2, staged_path,
                                           &vsh);
    pf_logf("update: staged launch returned %d", rc);
    pf_log_flush();
    return rc < 0 ? (int)PF_E_IO : rc;
}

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

int port_fs_rmdir(const char *path) { return sceIoRmdir(path) < 0 ? PF_E_IO : 0; }
int port_fs_remove(const char *path) { return sceIoRemove(path) < 0 ? PF_E_IO : 0; }
int port_fs_rename(const char *from, const char *to)
{
    return sceIoRename(from, to) < 0 ? PF_E_IO : 0;
}
void port_fs_sync(void) { sceIoSync("ms0:", 0); }

int port_fs_stat(const char *path, uint32_t *size, int *is_dir)
{
    SceIoStat st;
    if (sceIoGetstat(path, &st) < 0) return PF_E_NOTFOUND;
    if (st.st_size < 0 || (uint64_t)st.st_size > 0xFFFFFFFFu)
        return PF_E_UNSUPPORTED;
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
static volatile uint32_t g_net_generation;
static int g_saved_wlan_power_save = -1;
static int g_pref_profile;
/* The UI kicks the link every couple of seconds while the worker may already
 * be waiting on the same connect; two threads issuing sceNetApctlConnect
 * restarts the association. */
static uint32_t g_net_connect_ms;

static void apctl_handler(int old_state, int new_state, int event, int error, void *arg)
{
    (void)arg;
    pf_logf("net: apctl %d -> %d (event %d, error 0x%08X)", old_state,
            new_state, event, error);
    if (new_state != old_state) g_net_generation++;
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

uint32_t port_net_generation(void) { return g_net_generation; }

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

static int psp_name_copy(char *dst, size_t cap, const unsigned char *src,
                         size_t len)
{
    size_t i, o = 0;
    int valid;
    if (!dst || cap == 0) return 0;
    dst[0] = 0;
    if (!src || len == 0) return 0;
    valid = pf_utf8_valid((const char *)src, len);
    for (i = 0; i < len && o + 1 < cap; i++) {
        unsigned char c = src[i];
        if (valid) {
            if (c >= 0x20 && c != 0x7f) dst[o++] = (char)c;
        } else {
            dst[o++] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
        }
    }
    dst[o] = 0;
    return o > 0;
}

static int psp_slot_network_name(int slot, char *name, size_t cap)
{
    netData nd;
    size_t len;
    if (slot <= 0 || slot > PF_NETPROFILE_SLOTS) return 0;
    if (sceUtilityCheckNetParam(slot) != 0) return 0;
    memset(&nd, 0, sizeof(nd));
    if (sceUtilityGetNetParam(slot, PSP_NETPARAM_SSID, &nd) >= 0) {
        nd.asString[sizeof(nd.asString) - 1] = 0;
        len = strlen(nd.asString);
        if (len > 0 &&
            psp_name_copy(name, cap, (const unsigned char *)nd.asString, len))
            return 1;
    }
    memset(&nd, 0, sizeof(nd));
    if (sceUtilityGetNetParam(slot, PSP_NETPARAM_NAME, &nd) >= 0) {
        nd.asString[sizeof(nd.asString) - 1] = 0;
        len = strlen(nd.asString);
        if (len > 0 &&
            psp_name_copy(name, cap, (const unsigned char *)nd.asString, len))
            return 1;
    }
    return 0;
}

int port_net_connection_name(char *name, size_t cap)
{
    SceNetApctlInfo info, slen;
    netData nd;
    char prof[64];
    unsigned int len;
    int i;

    if (!name || cap == 0) return 0;
    name[0] = 0;

    memset(&info, 0, sizeof(info));
    memset(&slen, 0, sizeof(slen));
    if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_SSID, &info) >= 0 &&
        sceNetApctlGetInfo(PSP_NET_APCTL_INFO_SSID_LENGTH, &slen) >= 0) {
        len = slen.ssidLength;
        if (len > 0 && len <= sizeof(info.ssid) &&
            psp_name_copy(name, cap, info.ssid, (size_t)len))
            return 1;
    }

    memset(&info, 0, sizeof(info));
    if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_PROFILE_NAME, &info) >= 0) {
        info.name[sizeof(info.name) - 1] = 0;
        if (info.name[0]) {
            for (i = 1; i <= PF_NETPROFILE_SLOTS; i++) {
                if (sceUtilityCheckNetParam(i) != 0) continue;
                memset(&nd, 0, sizeof(nd));
                if (sceUtilityGetNetParam(i, PSP_NETPARAM_NAME, &nd) < 0)
                    continue;
                nd.asString[sizeof(nd.asString) - 1] = 0;
                if (strcmp(nd.asString, info.name)) continue;
                if (psp_slot_network_name(i, name, cap)) return 1;
                break;
            }
            pf_strlcpy(prof, info.name, sizeof(prof));
            if (psp_name_copy(name, cap, (const unsigned char *)prof,
                              strlen(prof)))
                return 1;
        }
    }

    if (g_pref_profile > 0 && psp_slot_network_name(g_pref_profile, name, cap))
        return 1;
    return 0;
}

int port_net_current_profile(char *name, size_t cap)
{
    SceNetApctlInfo info, ssid, slen;
    PfNetProfile profiles[PF_NETPROFILE_SLOTS];
    netData nd;
    char prof[64];
    unsigned int len = 0;
    int used_ssid = 0;
    int i;

    if (name && cap) name[0] = 0;
    if (port_net_state() != PORT_NET_CONNECTED) return 0;

    memset(&info, 0, sizeof(info));
    if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_PROFILE_NAME, &info) < 0)
        return 0;
    info.name[sizeof(info.name) - 1] = 0;
    pf_strlcpy(prof, info.name, sizeof(prof));
    if (name && cap) pf_strlcpy(name, prof, cap);

    /* Read the stored slots once; the name/SSID preference order is policy
     * and lives in base/netprofile.c so the host tests can pin it. */
    memset(profiles, 0, sizeof(profiles));
    for (i = 1; i <= PF_NETPROFILE_SLOTS; i++) {
        PfNetProfile *p = &profiles[i - 1];
        int n;
        if (sceUtilityCheckNetParam(i) != 0) continue;
        p->valid = 1;
        memset(&nd, 0, sizeof(nd));
        if (sceUtilityGetNetParam(i, PSP_NETPARAM_NAME, &nd) >= 0) {
            nd.asString[sizeof(nd.asString) - 1] = 0;
            pf_strlcpy(p->name, nd.asString, sizeof(p->name));
        }
        memset(&nd, 0, sizeof(nd));
        if (sceUtilityGetNetParam(i, PSP_NETPARAM_SSID, &nd) >= 0) {
            nd.asString[sizeof(nd.asString) - 1] = 0;
            n = (int)strlen(nd.asString);
            if (n > 0 && n < (int)sizeof(p->ssid)) {
                memcpy(p->ssid, nd.asString, (size_t)n);
                p->ssid_len = n;
            }
        }
    }

    memset(&ssid, 0, sizeof(ssid));
    memset(&slen, 0, sizeof(slen));
    if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_SSID, &ssid) >= 0 &&
        sceNetApctlGetInfo(PSP_NET_APCTL_INFO_SSID_LENGTH, &slen) >= 0) {
        len = slen.ssidLength;
        if (len > 0 && len <= sizeof(ssid.ssid)) used_ssid = 1;
    }
    return pf_netprofile_match(profiles, PF_NETPROFILE_SLOTS, prof,
                               used_ssid ? ssid.ssid : NULL,
                               used_ssid ? len : 0);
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
    if (ns == PORT_NET_DOWN &&
        (!g_net_connect_ms ||
         pf_elapsed_ms_at_least(g_net_connect_ms, port_now_ms(), 5000u))) {
        int ids[PF_NETPROFILE_SLOTS];
        int cr = -1;
        int n = pf_netprofile_candidates(g_pref_profile, ids,
                                         PF_NETPROFILE_SLOTS);
        int i;
        g_net_connect_ms = port_now_ms();
        for (i = 0; i < n; i++) {
            cr = sceNetApctlConnect(ids[i]);
            if (g_pref_profile > 0)
                pf_logf("net: preferred profile %d -> %d", ids[i], cr);
            else
                pf_logf("net: apctl connect %d -> %d", ids[i], cr);
            if (cr >= 0) break;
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

/* InitStart is asynchronous: GetStatus reports NONE until the utility
 * thread has started.  Remember that the dialog was actually seen so NONE
 * afterwards can mean "closed", and keep a watchdog for a dialog that never
 * appears. */
static uint32_t g_netconf_opened_ms;
static int g_netconf_shown;
static int g_netconf_last_status;

int port_netconf_open(void)
{
    static pspUtilityNetconfData data;
    static struct pspUtilityNetconfAdhoc adhocparam;
    int lang = 0;
    /* The utility needs the network modules loaded.  The worker used to do
     * this through port_net_ensure() before its first job; now the dialog is
     * often the first network user on a cold start. */
    if (net_init() != 0) return PF_E_NET;
    memset(&data, 0, sizeof(data));
    /* The SDK sample and pkgi-psp both pass a zeroed adhoc block even for
     * infrastructure mode; the utility does not accept a NULL pointer. */
    memset(&adhocparam, 0, sizeof(adhocparam));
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
    data.adhocparam = &adhocparam;
    if (sceUtilityNetconfInitStart(&data) < 0) return PF_E_UNSUPPORTED;
    g_netconf_shown = 0;
    g_netconf_last_status = -1;
    g_netconf_opened_ms = port_now_ms();
    return PF_OK;
}

int port_netconf_poll(void)
{
    int status = sceUtilityNetconfGetStatus();
    if (status != g_netconf_last_status) {
        pf_logf("netconf: status %d", status);
        pf_log_flush();
        g_netconf_last_status = status;
    }
    /* Only a dialog that actually reached the screen counts as shown; an
     * immediately aborted INIT or FINISHED must not turn into "updated". */
    if (status == PSP_UTILITY_DIALOG_VISIBLE ||
        status == PSP_UTILITY_DIALOG_QUIT)
        g_netconf_shown = 1;
    switch (status) {
    case PSP_UTILITY_DIALOG_NONE:
        /* The SDK sample ends only on FINISHED.  Before the dialog is seen,
         * NONE is the asynchronous start, not a completed run. */
        if (g_netconf_shown) return 1;
        if ((uint32_t)(port_now_ms() - g_netconf_opened_ms) >= 5000u) {
            pf_logf("netconf: dialog never appeared");
            return -1;
        }
        return 0;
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

/* A socket wait must notice a link drop instead of polling to its own
 * deadline.  port_net_state() is a kernel call, so sample it at most every
 * 100 ms and give the link 500 ms to recover before failing the call. */
static int net_wait_link_lost(uint32_t *down_since, uint32_t *checked_ms)
{
    uint32_t now = port_now_ms();
    if ((uint32_t)(now - *checked_ms) < 100u) return 0;
    *checked_ms = now;
    if (port_net_state() == PORT_NET_CONNECTED) {
        *down_since = 0;
        return 0;
    }
    if (!*down_since) {
        *down_since = now;
        return 0;
    }
    return (uint32_t)(now - *down_since) >= 500u;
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
        uint8_t resbuf[1024];
        int rid = -1;
        struct in_addr in;
        if (sceNetResolverCreate(&rid, resbuf, sizeof(resbuf)) < 0) {
            if (err) pf_strlcpy(err, "DNS resolver unavailable", errcap);
            return PF_E_NET;
        }
        if (sceNetResolverStartNtoA(rid, host, &in, 2, 2) < 0) {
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
    /* Connect must not block: the PSP TCP stack can sit on an unanswered
     * SYN for a minute or more, and this call runs on the network worker.
     * A stalled connect there also stalls a VPN toggle queued behind it.
     * Non-blocking connect returns EINPROGRESS, so the wait below bounds it. */
    {
        int one = 1;
        sceNetInetSetsockopt(fd, SOL_SOCKET, SO_NONBLOCK, &one, sizeof(one));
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
    uint32_t down_since = 0, link_check = start;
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
                if (net_wait_link_lost(&down_since, &link_check))
                    return PF_E_NET;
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
    uint32_t down_since = 0, link_check = start;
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
                if (net_wait_link_lost(&down_since, &link_check))
                    return PF_E_NET;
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
int port_udp_open(int port, char *err, size_t errcap)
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
    sa.sin_port = htons((uint16_t)port);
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
        if (sceNetResolverStartNtoA(rid, host, &in, 2, 2) < 0) {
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

int port_thread_is_self(const PortThread *t)
{
    return t && sceKernelGetThreadId() == t->id;
}

/* -------------------------------------------------------------------- jpeg */
static int g_jpeg_inited;
static int g_jpeg_ctx_w, g_jpeg_ctx_h;
static uint8_t g_jpeg_rgba[512 * 384 * 4] __attribute__((aligned(64)));

PfResult port_jpeg_decode(const uint8_t *data, size_t len,
                          const uint8_t **rgba, int *w, int *h)
{
    int jw = 0, jh = 0, progressive;
    int cw, ch, ret, y;
    if (!data || !len || !rgba || !w || !h) return PF_E_ARG;
    if (!pf_jpeg_dimensions(data, len, &jw, &jh)) return PF_E_PARSE;
    progressive = pf_jpeg_progressive(data, len);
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

/* The audio-only player lives in port/psp_media.c next to the video audio
 * thread; these counters keep the diagnostics page linkable. */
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
    pf_utf8_to_utf16(desc->title, g_osk_desc, PF_ARRAY_LEN(g_osk_desc));
    pf_utf8_to_utf16(desc->initial, g_osk_in, PF_ARRAY_LEN(g_osk_in));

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
        return 0;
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
    pf_utf16_to_utf8(g_osk_out, PF_ARRAY_LEN(g_osk_out), out, cap);
    return 1;
}

/* -------------------------------------------------------------- diagnostics */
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
/* The decoder window, the SD feeder buffer and the music file buffer can be
 * live at the same time, so keep a small table instead of a single block. */
#define PORT_LARGE_SLOTS 4
static SceUID g_large_uid[PORT_LARGE_SLOTS] = { -1, -1, -1, -1 };
static void *g_large_ptr[PORT_LARGE_SLOTS];

static volatile int g_large_lock;

static void large_lock(void)
{
    while (__sync_lock_test_and_set(&g_large_lock, 1))
        port_sleep_ms(1);
}

static void large_unlock(void)
{
    __sync_lock_release(&g_large_lock);
}

void *port_mem_alloc_large(size_t bytes)
{
    int i;
    void *p;
    large_lock();
    for (i = 0; i < PORT_LARGE_SLOTS; i++) {
        if (g_large_uid[i] >= 0) continue;
        g_large_uid[i] = sceKernelAllocPartitionMemory(
            PSP_MEMORY_PARTITION_USER, "aglantha-large", PSP_SMEM_Low,
            (SceSize)bytes, NULL);
        if (g_large_uid[i] < 0) {
            g_large_uid[i] = -1;
            large_unlock();
            return NULL;
        }
        p = sceKernelGetBlockHeadAddr(g_large_uid[i]);
        if (!p) {
            sceKernelFreePartitionMemory(g_large_uid[i]);
            g_large_uid[i] = -1;
            large_unlock();
            return NULL;
        }
        g_large_ptr[i] = p;
        large_unlock();
        return p;
    }
    large_unlock();
    return NULL;
}

void port_mem_free_large(void *ptr)
{
    int i;
    if (!ptr) return;
    large_lock();
    for (i = 0; i < PORT_LARGE_SLOTS; i++) {
        if (g_large_ptr[i] != ptr) continue;
        sceKernelFreePartitionMemory(g_large_uid[i]);
        g_large_uid[i] = -1;
        g_large_ptr[i] = NULL;
        break;
    }
    large_unlock();
}
