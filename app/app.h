/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef APP_APP_H
#define APP_APP_H

#include "model/worker.h"
#include "port/port.h"
#include "model/settings.h"
#include "model/diag.h"
#include "model/update.h"
#include "jelly/subtitle.h"
#include "view/theme.h"

#define APP_PAGE_MAX 8
#define APP_TOAST_MS 3000

enum {
    PF_OSD_REW30 = 0,
    PF_OSD_REW10,
    PF_OSD_PLAY,
    PF_OSD_FWD10,
    PF_OSD_FWD30,
    PF_OSD_SUBS,
    PF_OSD_VIDEO,
    PF_OSD_COUNT
};

enum {
    PF_OSD_PANEL_NONE = 0,
    PF_OSD_PANEL_SUBS,
    PF_OSD_PANEL_VIDEO,
    PF_OSD_PANEL_INFO
};

typedef enum {
    PAGE_NONE = 0,
    PAGE_CONNECT,
    PAGE_HOME,
    PAGE_LIBRARY,
    PAGE_DETAIL,
    PAGE_PLAYER,
    PAGE_SETTINGS,
    PAGE_DIAGNOSTICS,
    PAGE_VPN,
    PAGE_UPDATE
} PageId;

/* Confirm overlay actions (app_dialogs.c / app_input.c). */
enum {
    APP_CONFIRM_NONE = 0,
    APP_CONFIRM_NETCONF,
    APP_CONFIRM_UPDATE,
    APP_CONFIRM_DIAG
};

typedef enum {
    LOAD_IDLE = 0,
    LOADING,
    LOADED,
    ERROR
} LoadState;

typedef struct UiImage {
    char key[80];
    int  state;       /* 0 empty, 1 loading, 2 ready, 3 failed */
    int  req;
    int  last_used;
    int  dirty;
    uint32_t retry_at;
} UiImage;

typedef struct Page {
    PageId id;
    char parent_id[PF_ID_MAX];
    char title[96];
    char include[48];
    int  recursive;
    int  collection;
    int  start;
    int  total;
    int  focus;
    int  section;
    int  scroll;        /* library: absolute index of the first visible item */
    int  view;          /* library view the current window was loaded for */
    int  fetch_start;   /* server start for the in-flight list request */
    int  fetch_keep;    /* 1 = keep scroll/focus when the window arrives */
    int  scroll_dir;    /* last vertical move: -1 up, 1 down, 0 none */
    int  anim_from;     /* pixel slide: initial offset, 0 when idle */
    int  anim_offset;
    uint32_t anim_at;
    int  focus_from;    /* list/settings selection slide */
    uint32_t title_at;  /* when the row title started scrolling */
    uint32_t focus_at;
    uint32_t menu_at;
    int  menu;          /* 0 none, 1 sort, 2 filter */
    int  menu_focus;
    int  detail_focus;
    int  detail_type;     /* item type when the detail page was opened */
    int  detail_zone;     /* 0 = actions, 1 = seasons / episodes */
    int  season_focus;
    int  season_scroll;
    int  episode_focus;
    int  episode_scroll;
    int  desc_focus;      /* description text selected */
    int  desc_open;       /* full-description popup */
    int  desc_scroll;
    uint32_t desc_at;
    int  audio_index;
    char query[64];
    int  sub_index;
    int  vpn_tab;
    int  vpn_peer_focus;
    int  vpn_scroll;
    int  vpn_modal;        /* 0 none, 1 public key, 2 test, 3 peer detail */
    int  vpn_modal_focus;
    LoadState load;
    int  req;
    char err[API_ERR_MAX];
} Page;

typedef struct App {
    Settings cfg;
    char data_dir[256];
    char settings_path[320];
    NetWorker *worker;
    Page pages[APP_PAGE_MAX];
    int  depth;
    int  run;

    HomeData home;
    LoadState home_state;
    int  home_req;
    ListData list;
    LoadState list_state;
    int  list_req;
    ItemDetail detail;
    LoadState detail_state;
    int  detail_req;

    Item seasons[PF_SEASON_ITEMS];
    int  season_count;
    LoadState season_state;
    int  season_req;

    Item episodes[PF_EPISODE_ITEMS];
    int  episode_count;
    LoadState episode_state;
    int  episode_req;

    Item play_next;
    int  play_next_ok;
    LoadState play_next_state;
    int  play_next_req;
    Item player_item;
    PfPlaybackSource playback;
    LoadState playback_state;
    int  playback_req;
    int  video_state;        /* 0 idle, 1 buffering, 2 playing, 3 finished, 4 failed */
    int  video_req;
    int  video_ms, video_target;
    int  video_frames;
    int  video_paused;
    int  video_osd;
    int  video_osd_sel;
    uint32_t video_osd_at;      /* last user interaction while the OSD is up */
    uint32_t video_boost_at;    /* last Up/Down volume change */
    int  video_osd_panel;       /* 0 none, 1 subtitles, 2 video & audio, 3 info */
    int  video_panel_focus;
    int  video_pending_sub;     /* staged media index: -2 auto, -1 off */
    int  video_pending_sub_set;
    int  video_pending_audio;
    int  video_pending_audio_set;
    int  video_last_sub;        /* Square toggles back to this track */
    int  video_start_bitrate;   /* values the live stream was started with */
    int  video_start_buffer;
    int  video_start_cache;
    int  video_start_sub_render;
    int  video_restart_pending; /* stream is being restarted with new settings */
    int  video_restart_paused;
    int  video_restart_osd;
    long long video_restart_ticks;
    int  video_seeking;
    int  video_seek_pending;
    uint32_t video_seek_at;
    long long video_seek_ticks;
    uint32_t seek_held;
    uint32_t seek_repeat_at;
    long long seek_repeat_step;
    int  video_pos_ms;
    int  buffer_valid;
    long long buffer_start_ticks;
    long long buffer_end_ticks;
    int  ram_buffer_ms;       /* queued in the decoder's 30 s ring */
    uint32_t cache_used_bytes;
    uint32_t cache_cap_bytes;
    int  play_audio_stream, play_sub_stream;
    int  server_sub_stream;   /* what PlaybackInfo asks the server to burn in */
    int  sub_local_active;    /* text track is rendered from fetched cues */
    int  subtitle_req;
    int  subtitle_pending;
    int  subtitle_pending_index; /* track the in-flight fetch was for */
    int  subtitle_loaded;
    int  subtitle_index;      /* MediaStream index of the loaded cues */
    PfSubtitle subtitle;
    char video_err[API_ERR_MAX];

    PfPlaybackReport report;
    /* Copy of the last report plus the live position, kept by the main loop so
     * the suspend hook can send a stop without touching player state. */
    PfPlaybackReport suspend_report;
    int  report_active;
    int  report_started;
    uint32_t report_seq;
    uint32_t report_at;
    long long report_position;
    long long report_runtime;

    int  req_counter;
    LoadState auth_state;
    char auth_err[API_ERR_MAX];
    int  auth_req;

    UiImage imgs[NW_POSTER_SLOTS];
    UiImage backdrop_img;
    uint16_t poster_px[NW_POSTER_SLOTS][NW_POSTER_W * NW_POSTER_TEX_H]
        __attribute__((aligned(16)));
    uint16_t backdrop_px[NW_BACKDROP_TEX_W * NW_BACKDROP_H]
        __attribute__((aligned(16)));
    int  img_req_counter;
    int  uploads_this_frame;

    char toast[180];
    int  toast_bad;
    uint32_t toast_until;
    char status[160];

    uint32_t frame_no;
    uint32_t frame_start_us;
    int  frame_ms;
    int  frame_ms_max;
    uint32_t fps_start_ms;
    int  fps_frames;
    int  fps;

    uint32_t last_save_ms;
    uint32_t last_net_poll;
    uint32_t last_net_retry;
    uint32_t last_ping_ms;
    int  net_down;
    int  had_network;
    int  vpn_enabled;
    int  vpn_up;
    int  vpn_error;
    int  vpn_home_retry_pending;
    int  vpn_test_state;      /* 0 idle, 1 running, 2 ok, 3 failed */
    int  vpn_test_status;
    int  vpn_test_req;
    char vpn_test_msg[160];

    int  osk_active;
    int  osk_target;
    char osk_out[256];
    int  netconf_active;
    int  netconf_prompt;   /* open the Wi-Fi dialog once the connect page shows */
    int  netconf_save_profile; /* remember the slot picked in the PSP dialog */
    int  netconf_prev_profile; /* slot to reconnect if the dialog changes nothing */
    int  netconf_disconnect_pending;
    uint32_t netconf_disconnect_at;
    int  confirm_active;
    int  confirm_action;
    char confirm_title[48];
    char confirm_msg[160];
    int  startup_wifi_pending;
    int  startup_wifi_waiting;
    int  startup_wifi_selected;
    int  startup_wifi_off;
    uint32_t startup_wifi_at;
    int  connect_focus;
    int  settings_scroll;
    int  settings_tab;
    int  settings_tab_from;
    uint32_t settings_tab_at;
    int  settings_focus_from;
    uint32_t settings_focus_at;
    uint32_t page_anim_at;
    int  loading_shown;   /* the current page already shows a loading panel */
    int  diag_scroll;
    int  diag_req;
    int  diag_exporting;
    char diag_bundle[DIAG_BUNDLE_MAX];

    LoadState update_state;
    int  update_req;
    int  update_configured;
    int  update_available;
    PfUpdateManifest update;
    char update_err[API_ERR_MAX];
    int  update_dl_state;    /* 0 idle, 1 running, 2 done, 3 failed */
    int  update_dl_req;
    int  update_dl_bytes;
    int  update_dl_total;
    char update_dl_path[320];
    uint32_t started_ms;

    int  quit_after_save;
    int  mark_req;

    int  held_dir;
    uint32_t repeat_at;
    uint32_t analog_at;
} App;

/* app.c */
PfResult app_init(App *a, const char *data_dir);
void     app_shutdown(App *a);
void     app_frame(App *a, const PortInput *in);
void     app_apply_settings(App *a, int clear_auth);
void     app_apply_ui_scale(App *a);
void     app_save_settings(App *a);
void     app_toast(App *a, const char *msg, int bad);
/* Opens the PSP Wi-Fi dialog, asking first when a connection would be dropped. */
void     app_open_netconf(App *a);
int      app_next_req(App *a);
void     app_load_home(App *a);
void     app_load_list(App *a);
void     app_load_list_window(App *a, int start);
void     app_load_detail(App *a);
void     app_load_seasons(App *a, const char *series_id);
void     app_load_episodes(App *a, const char *season_id);
void     app_load_play_next(App *a, const char *item_id, int item_type);
void     app_play_next(App *a);
void     app_start_playback(App *a);
void     app_seek_playback(App *a, long long ticks);
/* Player OSD: tracks come from PlaybackInfo, not the detail page. */
const Track *app_player_tracks(const App *a, int *count);
const Track *app_player_track(const App *a, int type, int media_index);
int  app_player_active_audio(const App *a);
int  app_player_active_sub(const App *a);
/* Live text-track changes return 0; restart-required ones stage and return 1. */
int  app_player_pick_sub(App *a, int media_index);
void app_player_pick_audio(App *a, int media_index);
int  app_player_pending(const App *a);
void app_player_prune_pending(App *a);
void app_player_discard_pending(App *a);
int  app_player_apply_pending(App *a, int reopen_osd);
void app_player_toggle_subtitles(App *a);
void     app_report_progress(App *a);
long long app_video_position_ticks(const App *a);
void     app_sign_in(App *a);
void     app_mark(App *a, const Item *item, int favorite, int value);
void     app_go_connect(App *a, const char *msg);
void     app_retry_current(App *a);
void     app_settings_changed(App *a);

enum {
    APP_EDIT_HOST = 1,
    APP_EDIT_PORT,
    APP_EDIT_USER,
    APP_EDIT_PASSWORD,
    APP_EDIT_DEVICE,
    APP_EDIT_SEARCH,
    APP_EDIT_UPDATE_URL
};

/* Shared confirm overlay used by the dialogs and the tool pages. */
void app_confirm_request(App *a, int action, const char *title, const char *msg);

/* Update check/download and the diagnostics bundle. */
void app_update_check(App *a);
void app_update_download(App *a);
void app_take_update(App *a);
void app_diag_export(App *a);
void app_take_diag(App *a);

const Theme *app_theme(const App *a);
void    app_begin_edit(App *a, int field);
void    app_open_player(App *a, const Item *item);
void    app_open_player_from_start(App *a, const Item *item);
Page   *app_page(App *a);
Page   *app_push(App *a, PageId id, const char *title);
void    app_pop(App *a);
void    app_replace_bottom(App *a, PageId id);
void    app_open_detail(App *a, const Item *item);
void    app_open_library(App *a, const Item *view);
void    app_enter_page(App *a, Page *p);
int     app_poster_slot(App *a, const Item *item, int frame);
int     app_backdrop_slot(App *a, const ItemDetail *d, int frame);
void    app_upload_textures(App *a);
void    app_handle_error(App *a, const NwError *e);
void    app_signal_network_ok(App *a);
void    app_suspend_resume(App *a);
const char *app_page_name(PageId id);

#endif
