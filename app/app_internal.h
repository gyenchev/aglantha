/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef APP_APP_INTERNAL_H
#define APP_APP_INTERNAL_H

/* Helpers shared between the app/ modules only.  Everything in app.h stays the
 * public surface; these are the file-static helpers that now cross a
 * translation unit after the app.c split. */
#include "app/app.h"
#include "page/page.h"

/* Confirm overlay action ids (app_dialogs.c / app_input.c). */
enum {
    APP_CONFIRM_NONE = 0,
    APP_CONFIRM_NETCONF,
    APP_CONFIRM_BANDWIDTH,
    APP_CONFIRM_PLAYLIST_DELETE,
    APP_CONFIRM_UPDATE,
    APP_CONFIRM_CLEAR_LOGS
};

/* app_requests.c — worker result handlers, called once per frame. */
void app_take_home(App *a);
void app_take_list(App *a);
void app_take_search(App *a);
void app_take_detail(App *a);
void app_take_music(App *a);
void app_take_play_next(App *a);
void app_take_bandwidth(App *a);
void app_take_mark(App *a);
void app_take_errors(App *a);

/* app_session.c */
void app_take_session(App *a);
void app_take_vpn_test(App *a);
void app_save_connected_profile(App *a);
void app_startup_wifi_tick(App *a);

/* app_playback.c */
void app_stop_video(App *a);
void app_begin_stream(App *a);
void app_report_stop(App *a, int failed);
void app_report_tick(App *a);
void app_suspend_hook(void *ctx);
void app_start_pending_seek(App *a);
void app_take_playback(App *a);
void app_take_subtitle(App *a);
void app_take_video(App *a);
void app_take_extras(App *a);
void app_take_trickplay(App *a);
void app_autoplay_begin(App *a);
void app_autoplay_tick(App *a);
void app_update_segment(App *a);
void app_adaptive_check(App *a);

/* app_player.c */
int  app_player_fetch_sub(App *a, int index);
void app_player_play_item(App *a, const Item *item);
void app_player_apply_sub_profile(App *a);

/* app_images.c */
void app_take_images(App *a);

/* app_dialogs.c */
void app_confirm_open(App *a, int action, const char *title, const char *msg);
void app_confirm_draw(App *a, const Theme *t);
void app_confirm_action(App *a);
void app_poll_osk(App *a);
void app_startup_wifi_draw(App *a, const Theme *t);

/* app_input.c */
void app_input(App *a, const PortInput *in);

/* app_net.c */
int  app_netconf_restore(App *a);
void app_suspend_check(App *a);
void app_net_poll(App *a);

/* app_issue.c */
int  app_issue_token_configured(App *a);

#endif
