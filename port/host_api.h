/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host-only helpers for the simulator and the automated tests. Not used by the
 * PSP build and not included by the portable core. */
#ifndef HOST_API_H
#define HOST_API_H

#include "port/port.h"

void host_input_set_held(uint32_t mask);
void host_input_tap(PfKey key);
void host_input_analog(int x, int y);
void host_suspend_simulate(void);        /* the console woke up */
void host_suspend_before(void);          /* what the PSP power callback does */
void host_set_exit_saved_hook(void (*fn)(void *), void *ctx);

/* Writes the last presented frame as a binary PPM (P6). */
int  host_gfx_capture_ppm(const char *path);
void host_gfx_set_capture_every(int frame_interval, const char *dir);

/* Network listen address for the in-process fake server, for logs. */
void host_set_fake_server(const char *host, int port);

/* Simulated APCTL state (PORT_NET_*) for the reconnect-screen scripts. */
void host_net_set(int state);
/* Number of forced APCTL disconnects requested by the app. */
int  host_net_disconnect_count(void);
/* Simulated Wi-Fi SSID shown while connecting. */
void host_net_set_name(const char *name);

/* Test hook: whether the decoder block is still held (reserved or active). */
int  host_video_reserved(void);
/* Test/diagnostic hook: whether a host video stream is currently open. */
int  host_video_active(void);

/* Simulated console volume for the screenshot scripts.  -1 disables it. */
void host_volume_enable(int value);
void host_volume_press(int delta);
void host_volume_mute(int on);

#endif
