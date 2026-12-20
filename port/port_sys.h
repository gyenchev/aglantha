/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Input, lifecycle, CPU clock, dialogs, diagnostics and large buffers. */
#ifndef PORT_SYS_H
#define PORT_SYS_H

#include "base/base.h"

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

/* --------------------------------------------------------------- lifecycle */
PfResult port_init(void);
void     port_shutdown(void);
const char *port_data_dir(void);      /* writable directory, no trailing slash */
const char *port_cache_dir(void);     /* created at boot */
int      port_wants_quit(void);
void     port_exit_saved(void);       /* settings are on disk; leave promptly */
int      port_suspend_resumed(void);  /* consumes the flag */
/* Battery state for the player deck: fills pct (0..100) and charging (1 on
 * AC) and returns 1, or returns 0 when the platform has no reading. */
int      port_battery(int *pct, int *charging);
/* Launches a staged EBOOT through the CFW loader (absolute path required).
 * Normally does not return; a negative PfResult means the launch failed and
 * the old build is still running.  Host builds report PF_E_UNSUPPORTED. */
int      port_update_launch(const char *staged_path);
/* Called from the power callback just before the system sleeps: the network is
 * still up, so the app can tell the server playback stopped.  The console
 * suspends once it returns, so the hook should be quick (a second is fine). */
typedef void (*PortSuspendHook)(void *ctx);
void     port_set_suspend_hook(PortSuspendHook fn, void *ctx);
int      port_on_psp(void);

/* -------------------------------------------------------------------- cpu */
int  port_cpu_mhz(void);
int  port_cpu_set(int mhz);
void port_cpu_restore(void);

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

/* ------------------------------------------------------------- diagnostics */
void port_memory_info(uint32_t *free_bytes, uint32_t *max_block);
const char *port_platform_name(void);
void        port_nickname(char *buf, size_t cap);
/* Hardware identity used to bind encrypted credentials to this console.
 * Fills up to cap bytes and returns the count, or 0 when unavailable. */
int         port_hw_id(uint8_t *out, size_t cap);

/* --------------------------------------------------------- large buffers */
/* User-partition blocks too large for the fixed 6 MB C heap (the decoder
 * block, playback window, SD feeder, subtitle fetch and music file).  Each
 * allocation names its owner so the PSP manager can enforce per-owner limits
 * and report what is live; free with the pointer returned by the allocator. */
typedef enum {
    PORT_MEM_VIDEO_WINDOW = 0,
    PORT_MEM_DECODER,
    PORT_MEM_SD_FEED,
    PORT_MEM_SUBTITLE,
    PORT_MEM_MUSIC,
    PORT_MEM_KIND_COUNT
} PortMemKind;

static inline const char *port_mem_kind_name(PortMemKind kind)
{
    switch (kind) {
    case PORT_MEM_VIDEO_WINDOW: return "video";
    case PORT_MEM_DECODER:      return "decoder";
    case PORT_MEM_SD_FEED:      return "feed";
    case PORT_MEM_SUBTITLE:     return "subtitle";
    case PORT_MEM_MUSIC:        return "music";
    default:                    return "large";
    }
}

static inline size_t port_mem_kind_limit(PortMemKind kind)
{
    switch (kind) {
    case PORT_MEM_VIDEO_WINDOW: return 4u * 1024u * 1024u;
    case PORT_MEM_DECODER:      return 2u * 1024u * 1024u;
    case PORT_MEM_SD_FEED:      return 1u * 1024u * 1024u;
    case PORT_MEM_SUBTITLE:     return 256u * 1024u;
    case PORT_MEM_MUSIC:        return 6u * 1024u * 1024u;
    default:                    return 0;
    }
}

typedef struct PortMemUse {
    PortMemKind kind;
    uint32_t    bytes;
} PortMemUse;

void *port_mem_alloc_large(PortMemKind kind, size_t bytes);
void  port_mem_free_large(void *ptr);
/* Fills the active large-block list (count may exceed cap). */
int   port_mem_blocks(PortMemUse *out, int cap);
/* One-line summary such as "large 4.5 MB: decoder 2.0 MB · video 2.5 MB". */
int   port_mem_summary(char *buf, size_t cap);
/* Bytes occupied by the static ELF image. */
uint32_t port_mem_static_bytes(void);

#endif
