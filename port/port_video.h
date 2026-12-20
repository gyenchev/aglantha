/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PSP video playback: PSMF -> sceMpeg -> 8888 frame buffers.
 *
 * The decoder runs on its own thread and publishes finished frames; the page
 * timer keeps drawing the UI at 60 fps while the Media Engine decodes at the
 * stream frame rate. */
#ifndef PORT_VIDEO_H
#define PORT_VIDEO_H

#include "base/base.h"

/* Reserves the decoder's aligned partition block before the playback window
 * is allocated, so later layout/fragmentation cannot block video open.
 * port_video_open consumes the reservation. */
PfResult port_video_reserve_decoder(void);
void     port_video_release_reserved(void);

/* Opens a PfVideoStream (raw AVC samples streamed by the network worker) and
 * starts decoding.  The buffer must stay valid until port_video_close(). */
PfResult port_video_open(const void *window, const void *audio, size_t len,
                         int seek_ms);

/* Latest decoded frame in 8888 format, or NULL before the first frame. */
const void *port_video_frame(int *src_w, int *src_h);

/* Draws the latest frame as a textured quad (call between gfx begin/end). */
void port_video_draw(int x, int y, int w, int h);

void port_video_pause(int paused);
int  port_video_position_ms(void);

int  port_video_frames(void);
int  port_video_finished(void);
int  port_video_failed(void);
const char *port_video_error(void);

/* Stops decoding and joins the decoder thread. */
void port_video_close(void);

#endif
