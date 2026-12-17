/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Graphics, textures, capture, JPEG decode and the media entry points. */
#ifndef PORT_GFX_H
#define PORT_GFX_H

#include "base/base.h"

#define PORT_MAX_TEX     32
#define PORT_TEX_POSTER0 0    /* 27 poster slots: 0..26 */
#define PORT_TEX_POSTERS 27
#define PORT_TEX_BACKDROP 27
#define PORT_TEX_FONT       28
#define PORT_TEX_ICONS      29
#define PORT_TEX_FONT_LARGE 30
#define PORT_TEX_PREVIEW    31   /* 160x90 trickplay seek preview */
#define PORT_TEX_COUNT      32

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
/* Translucent ribbon between top[] and bottom[] sampled at w + 1 screen
 * columns starting at x; edges are connected smoothly across columns. */
void     port_ribbon_alpha(int x, int w, const int16_t *top,
                           const int16_t *bottom, uint16_t color, uint8_t alpha);
void     port_clip(int x, int y, int w, int h);
void     port_clip_reset(void);
/* Uploads/replaces a texture.  Ownership differs: the host copies RGB565 and
 * RGBA8888 pixels and aliases the A8 font atlas; the PSP only records the
 * pointer (the core owns the backing buffer) and requires it to stay valid
 * while the texture is drawn. */
void     port_tex_upload(int slot, const void *pixels, int w, int h, PortTexFormat fmt);
/* Marks a region of a texture that was written in place (dynamic font atlas). */
void     port_tex_dirty(int slot, int x, int y, int w, int h);
void     port_draw_quads(int slot, const PortQuad *quads, int count);
/* Packs image pixels for the platform's 16-bit texture upload.  The channel
 * order is native: RGB565 on the host, BGR565 on the PSP (GU_PSM_5650).  Use
 * this for image data; UI colours are packed with the PORT_RGB565 constants. */
uint16_t port_image_rgb565(uint8_t r, uint8_t g, uint8_t b);
/* Smooth bitmap text when it is drawn below its native size. */
void     port_set_font_smoothing(int on);

/* Decodes a JPEG into a port-owned RGBA8888 buffer valid until the next call.
 * Only the network worker calls this. */
PfResult port_jpeg_decode(const uint8_t *data, size_t len,
                          const uint8_t **rgba, int *w, int *h);
/* Releases the PSP JPEG hardware so sceMpeg can claim it (no-op on the host). */
void     port_jpeg_shutdown(void);

/* Development aid: dump the current frame as a binary PPM. */
int      port_debug_capture(const char *path);

/* -------------------------------------------------------- deferred ports */
/* Present but intentionally unused in the browsing-only phase.  Tests assert
 * that the browsing client never calls them. */
int  port_audio_open(int rate, int channels);
void port_audio_close(void);
int  port_decode_open(int width, int height);
void port_decode_close(void);
unsigned port_audio_calls(void);
unsigned port_decode_calls(void);

/* Audio-only player: a complete MP3 rendition owned by the caller, valid until
 * port_audio_stop().  The PSP decodes with sceMp3 on its own thread; the host
 * stub simulates the clock so the UI and tests can drive it. */
/* Optional UI duration for the host simulator's clock; the PSP derives its
 * position from decoded MP3 frames and ignores it. */
void     port_audio_set_duration_hint(int ms);
PfResult port_audio_play_file(const void *data, size_t len, int start_ms);
void     port_audio_stop(void);
void     port_audio_pause(int paused);
void     port_audio_seek(int ms);
int      port_audio_position_ms(void);
int      port_audio_finished(void);
int      port_audio_failed(void);
int      port_audio_playing(void);
const char *port_audio_error(void);

/* Digital gain applied to decoded PCM before it reaches the audio channel.
 * The PSP output call already runs at the hardware volume ceiling, so this is
 * the only way to lift a quiet track.  0..12 dB, clamped by the port. */
void port_audio_set_boost_db(int db);

#endif
