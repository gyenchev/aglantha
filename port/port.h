/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Platform seam.  The portable core only sees this header; the PSP port and the
 * host port implement it.  No PSP headers leak into base/io/jelly/model/view. */
#ifndef PORT_H
#define PORT_H

#include "base/base.h"
#include "port/port_video.h"

/* ------------------------------------------------------------------ input */
typedef enum {
    PFK_UP = 0, PFK_DOWN, PFK_LEFT, PFK_RIGHT,
    PFK_CROSS, PFK_CIRCLE, PFK_SQUARE, PFK_TRIANGLE,
    PFK_L, PFK_R, PFK_START, PFK_SELECT,
    PFK_COUNT
} PfKey;

typedef struct PortInput {
    uint32_t held;
    uint32_t pressed;
    uint32_t released;
    int      analog_x;   /* -100..100, 0 = centre */
    int      analog_y;
} PortInput;

#define PFK_BIT(k) (1u << (k))

void port_input_poll(PortInput *in);
void port_input_rumble(int strength); /* no-op on PSP */

/* --------------------------------------------------------------- graphics */
#define PORT_MAX_TEX     32
#define PORT_TEX_POSTER0 0    /* 27 poster slots: 0..26 */
#define PORT_TEX_POSTERS 27
#define PORT_TEX_BACKDROP 27
#define PORT_TEX_FONT       28
#define PORT_TEX_ICONS      29
#define PORT_TEX_FONT_LARGE 30
#define PORT_TEX_COUNT      31

typedef enum {
    PORT_FMT_RGB565 = 0,
    PORT_FMT_RGBA8888 = 1,
    PORT_FMT_A8 = 2          /* 1 byte per pixel, alpha only (white RGB) */
} PortTexFormat;

typedef struct PortQuad {
    int16_t  x, y, w, h;
    uint16_t u0, v0, u1, v1;   /* normalized 0..65535 */
    uint16_t color;            /* RGB565 tint */
    uint8_t  alpha;
} PortQuad;

#define PORT_SCREEN_W 480
#define PORT_SCREEN_H 272

PfResult port_gfx_init(void);
/* Loads the PSP AV modules (JPEG, MPEG/AVC, AAC).  Safe to call repeatedly. */
PfResult port_av_ensure(void);
void     port_gfx_shutdown(void);
void     port_gfx_begin(void);
void     port_gfx_finish(void);
void     port_gfx_present(void);
void     port_gfx_end(void);
void     port_clear(uint16_t color);
void     port_rect(int x, int y, int w, int h, uint16_t color);
void     port_rect_alpha(int x, int y, int w, int h, uint16_t color, uint8_t alpha);
void     port_clip(int x, int y, int w, int h);
void     port_clip_reset(void);
/* Uploads/replaces a texture.  The pixel pointer must stay valid while drawn;
 * the core owns static backing buffers. */
void     port_tex_upload(int slot, const void *pixels, int w, int h, PortTexFormat fmt);
/* Marks a region of a texture that was written in place (dynamic font atlas). */
void     port_tex_dirty(int slot, int x, int y, int w, int h);
void     port_draw_quads(int slot, const PortQuad *quads, int count);
uint16_t port_rgb(uint8_t r, uint8_t g, uint8_t b);
/* Native 16-bit image layout used by GU_PSM_5650 (PSP is BGR565). */
uint16_t port_image_rgb565(uint8_t r, uint8_t g, uint8_t b);
/* Smooth bitmap text when it is drawn below its native size. */
void     port_set_font_smoothing(int on);

/* --------------------------------------------------------------- lifecycle */
PfResult port_init(void);
void     port_shutdown(void);
const char *port_data_dir(void);      /* writable directory, no trailing slash */
const char *port_cache_dir(void);     /* created at boot */
void     port_exit_request(void);
int      port_exit_requested(void);
int      port_wants_quit(void);
void     port_exit_saved(void);       /* settings are on disk; leave promptly */
int      port_suspend_resumed(void);  /* consumes the flag */
/* Called from the power callback just before the system sleeps: the network is
 * still up, so the app can tell the server playback stopped.  The console
 * suspends once it returns, so the hook should be quick (a second is fine). */
typedef void (*PortSuspendHook)(void *ctx);
void     port_set_suspend_hook(PortSuspendHook fn, void *ctx);
int      port_on_psp(void);

/* ------------------------------------------------------------------- time */
uint32_t port_now_us(void);           /* wraps every ~71 minutes */
uint32_t port_now_ms(void);
uint32_t port_random(void);
void     port_random_bytes(void *buf, size_t len);
uint64_t port_wall_seconds(void);
void     port_sleep_ms(int ms);

/* -------------------------------------------------------------------- cpu */
int  port_cpu_mhz(void);
int  port_cpu_set(int mhz);
void port_cpu_restore(void);

/* ------------------------------------------------------------------- file */
enum {
    PORT_OPEN_READ    = 1 << 0,
    PORT_OPEN_WRITE   = 1 << 1,
    PORT_OPEN_CREATE  = 1 << 2,
    PORT_OPEN_TRUNC   = 1 << 3,
    PORT_OPEN_APPEND  = 1 << 4
};

int      port_fs_open(const char *path, int flags, int mode);
int      port_fs_read(int fd, void *buf, int bytes);
int      port_fs_write(int fd, const void *buf, int bytes);
int64_t  port_fs_seek(int fd, int64_t offset, int whence);
int      port_fs_close(int fd);
int      port_fs_mkdir(const char *path);
int      port_fs_remove(const char *path);
int      port_fs_rename(const char *from, const char *to);
int      port_fs_stat(const char *path, uint32_t *size, int *is_dir);
int      port_fs_exists(const char *path);
int      port_fs_read_file(const char *path, void *buf, size_t cap, size_t *out_len);
int      port_fs_write_file_atomic(const char *path, const void *buf, size_t len);
/* Lists a directory, calling fn for each entry name (no path, no . or ..). */
typedef void (*PortDirFn)(const char *name, void *ctx);
int      port_fs_list_dir(const char *path, PortDirFn fn, void *ctx);

/* ---------------------------------------------------------------- network */
typedef enum {
    PORT_NET_DOWN = 0,
    PORT_NET_CONNECTED,
    PORT_NET_CONNECTING,
    PORT_NET_FAILED
} PortNetState;

PfResult     port_net_init(void);
void         port_net_shutdown(void);
PortNetState port_net_state(void);
PfResult     port_net_ensure(int timeout_ms);   /* may open APCTL dialog? no */
/* Called from the network wait loops so a player can keep feeding its ring
 * from the card while a connect/handshake/receive is stalled. */
typedef void (*PortWaitHook)(void *ctx);
void         port_set_wait_hook(PortWaitHook fn, void *ctx);
void         port_wait_hook(void);
void         port_net_set_preferred_profile(int id);
int          port_net_preferred_profile(void);
/* Maps the active PSP connection to its stored infrastructure profile
 * (1..8) and optionally copies the profile name.  Returns 0 when the
 * console is disconnected or the slot cannot be identified. */
int          port_net_current_profile(char *name, size_t cap);
/* Drops the active APCTL connection (needed before the Wi-Fi dialog opens). */
int          port_net_disconnect(void);
/* Connects one saved infrastructure profile (1..8). */
int          port_net_connect_profile(int id);
int          port_wlan_switch_on(void);
void         port_keep_awake(int active);
int          port_netconf_open(void);           /* PSP network settings dialog */
int          port_netconf_poll(void);           /* 1 done, 0 running, <0 error */
int          port_tcp_connect(const char *host, int port, int timeout_ms,
                              char *err, size_t errcap);
int          port_tcp_send(int fd, const void *buf, size_t len, int timeout_ms);
int          port_tcp_recv(int fd, void *buf, size_t len, int timeout_ms);
void         port_tcp_close(int fd);
PfResult     port_dns_resolve(const char *host, char *ip, size_t cap,
                              char *err, size_t errcap);

/* UDP for the WireGuard transport.  Addresses are IPv4 in network byte order. */
int  port_udp_open(char *err, size_t errcap);
int  port_udp_resolve(const char *host, uint32_t *addr_be, char *err, size_t errcap);
int  port_udp_sendto(int fd, uint32_t addr_be, int port, const void *buf,
                     size_t len, int timeout_ms);
/* >0 bytes, PF_E_TIMEOUT, or another negative error. */
int  port_udp_recvfrom(int fd, void *buf, size_t len, int timeout_ms,
                       uint32_t *from_addr_be, int *from_port);
void port_udp_close(int fd);

/* ---------------------------------------------------------------- threads */
typedef struct PortMutex PortMutex;
typedef struct PortSema  PortSema;
typedef struct PortThread PortThread;

PfResult port_mutex_init(PortMutex **out);
void     port_mutex_destroy(PortMutex *m);
void     port_mutex_lock(PortMutex *m);
void     port_mutex_unlock(PortMutex *m);

PfResult port_sema_init(PortSema **out, int initial);
void     port_sema_destroy(PortSema *s);
void     port_sema_post(PortSema *s);
/* returns PF_OK when acquired, PF_E_TIMEOUT when the wait expired */
PfResult port_sema_wait(PortSema *s, int timeout_ms);

typedef void (*PortThreadFn)(void *arg);
PfResult port_thread_start(PortThread **out, const char *name, PortThreadFn fn,
                           void *arg, int stack_kb);
/* Bounded join; returns PF_E_TIMEOUT if the thread did not finish. */
PfResult port_thread_join(PortThread *t, int timeout_ms);
void     port_thread_destroy(PortThread *t);
unsigned port_thread_count(void);

/* ------------------------------------------------------------------- jpeg */
/* Decodes a JPEG into a port-owned RGBA8888 buffer valid until the next call.
 * Only the network worker calls this. */
PfResult port_jpeg_decode(const uint8_t *data, size_t len,
                          const uint8_t **rgba, int *w, int *h);

/* -------------------------------------------------------- deferred ports */
/* Present but intentionally unused in the browsing-only phase.  Tests assert
 * that the browsing client never calls them. */
int  port_audio_open(int rate, int channels);
void port_audio_close(void);
int  port_decode_open(int width, int height);
void port_decode_close(void);
unsigned port_audio_calls(void);
unsigned port_decode_calls(void);

/* ------------------------------------------------------- audio output gain */
/* Digital gain applied to decoded PCM before it reaches the audio channel.
 * The PSP output call already runs at the hardware volume ceiling, so this is
 * the only way to lift a quiet track.  0..12 dB, clamped by the port. */
void port_audio_set_boost_db(int db);

/* -------------------------------------------------------------------- osk */
typedef struct PortOskDesc {
    const char *title;
    const char *initial;
    int         multiline;
    int         numeric;
    int         password;
    int         max_chars;
} PortOskDesc;

PfResult port_osk_open(const PortOskDesc *desc);
/* 1 = finished (out filled), 0 = still open, PF_E_CANCEL / PF_E_UNSUPPORTED */
int      port_osk_poll(char *out, size_t cap);

/* ---------------------------------------------------------------- logging */
void port_log_write(const char *text, size_t len);
int  port_logging_available(void);

/* ------------------------------------------------------------- diagnostics */
void port_memory_info(uint32_t *free_bytes, uint32_t *max_block);
const char *port_platform_name(void);
void        port_nickname(char *buf, size_t cap);
/* Hardware identity used to bind encrypted credentials to this console.
 * Fills up to cap bytes and returns the count, or 0 when unavailable. */
int         port_hw_id(uint8_t *out, size_t cap);

/* Development aid: dump the current frame as a binary PPM. */
int         port_debug_capture(const char *path);

#endif

/* --------------------------------------------------------- large buffers */
/* A user-partition block, for buffers too large for the C heap (the video
 * decode window).  One live block at a time. */
void *port_mem_alloc_large(size_t bytes);
void  port_mem_free_large(void *ptr);
