/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef APP_APP_H
#define APP_APP_H

#include "model/worker.h"
#include "port/port.h"
#include "model/settings.h"
#include "model/volume.h"
#include "jelly/subtitle.h"
#include "jelly/trickplay.h"
#include "view/theme.h"

#define APP_PAGE_MAX 8
#define APP_TOAST_MS 3000
/* Keep the "will restart" notice readable before launching the staged build. */
#define APP_UPDATE_LAUNCH_DELAY_MS 3000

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
    PF_OSD_PANEL_INFO,
    PF_OSD_PANEL_CHAPTERS
};

enum {
    APP_BW_IDLE = 0,
    APP_BW_RUNNING,
    APP_BW_DONE,
    APP_BW_FAILED
};
#define PF_AUTOPLAY_DELAY_MS 8000
#define PF_AUTOPLAY_TICK_MS  1000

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
    PAGE_SEARCH,
    PAGE_NOW_PLAYING,
    PAGE_UPDATE,
    PAGE_UPDATE_NOTES
} PageId;

enum {
    MUSIC_REPEAT_OFF = 0,
    MUSIC_REPEAT_ALL,
    MUSIC_REPEAT_ONE
};

enum {
    MUSIC_TAB_ARTISTS = 0,
    MUSIC_TAB_ALBUMS,
    MUSIC_TAB_TRACKS,
    MUSIC_TAB_PLAYLISTS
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
    uint32_t notes_at;  /* L+R release-notes chord */
    int  notes_key;
    int  music_tab;     /* MUSIC_TAB_* for music libraries/playlists */
    int  music_zone;    /* detail: 0 actions, 1 albums/tracks, 2 tracks */
    int  music_focus;
    int  music_scroll;
    int  lyrics_open;
    int  lyrics_scroll;
    char playlist_id[PF_ID_MAX];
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
    int  resume_prompt;   /* Resume / Start over popup */
    int  resume_focus;
    long long resume_ticks;
    int  audio_index;
    char query[64];
    int  recent_focus;
    int  search_scope;    /* 0 all libraries, 1 the library in scope_id */
    char scope_id[PF_ID_MAX];
    char scope_name[96];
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
    SearchData search;
    LoadState search_state;
    int  search_req;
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

    /* Music browsing.  Artist albums and top tracks load one at a time so a
     * single worker result slot can serve both. */
    ListData music;
    LoadState music_state;
    int  music_req;
    Item music_albums[PF_MUSIC_ALBUMS];
    int  music_album_count;
    LoadState music_album_state;
    int  music_album_req;
    Item music_tracks[PF_MUSIC_TRACKS];
    int  music_track_count;
    LoadState music_track_state;
    int  music_track_req;
    int  music_mix_req;
    int  music_mix_shuffle;

    /* Audio queue and now-playing state.  This outlives the page stack, so
     * music keeps playing while the user browses. */
    Item music_queue[PF_MUSIC_QUEUE];
    int  music_queue_count;
    int  music_queue_index;
    int  music_shuffle;
    int  music_repeat;
    int  music_paused;
    int  music_audio_state;   /* 0 idle, 1 loading, 2 playing, 3 finished, 4 failed */
    int  music_audio_req;
    int  music_queue_wanted;  /* index the in-flight audio request is for */
    Item music_item;
    PfPlaybackSource music_src;
    long long music_pos_ticks;
    long long music_base_ticks;
    int  music_duration_ms;
    uint32_t music_report_at;
    int  music_chapter_count;
    Chapter music_chapters[PF_CHAPTER_MAX];
    int  music_lyrics_state;
    int  music_lyrics_req;
    PfLyrics lyrics;
    int  music_theme_state;
    int  music_theme_req;
    Item music_theme;
    int  playlist_req;
    int  playlist_op;
    char playlist_id[PF_ID_MAX];
    char playlist_name[96];
    char playlist_item[PF_ID_MAX];
    char playlist_entry[PF_ID_MAX];
    int  playlist_pending_delete;
    int  music_busy;          /* a worker request owns the audio buffer */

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

    /* Chapters and media segments of the playing item. */
    char extras_item[PF_ID_MAX];
    int  extras_req;
    int  chapter_count;
    Chapter chapters[PF_CHAPTER_MAX];
    int  segment_count;
    PfSegment segments[PF_SEGMENT_MAX];
    int  video_segment;       /* active intro/credits segment, -1 = none */
    int  chapter_focus;
    int  chapter_scroll;

    /* Autoplay next episode: 0 idle, 1 resolving, 2 counting down, 3 none. */
    int  autoplay_state;
    int  autoplay_req;
    int  autoplay_ok;
    Item autoplay_item;
    uint32_t autoplay_at;
    int  autoplay_secs;

    /* Adaptive bitrate: one step down per sustained stall, with a cooldown. */
    uint32_t adapt_stall_at;
    uint32_t adapt_at;
    int  adapt_steps;

    /* Trickplay seek preview. */
    int  trick_req;
    int  trick_pending;
    int  trick_ok;
    int  trick_thumb;         /* thumbnail shown (preview_thumb when -1) */
    int  trick_req_thumb;     /* thumbnail of the in-flight request */
    int  trick_fail;
    int  trick_dirty;
    uint16_t preview_px[PF_TRICK_PREVIEW_W * PF_TRICK_PREVIEW_H]
        __attribute__((aligned(16)));

    char video_err[API_ERR_MAX];

    PfPlaybackReport report;
    /* Copy of the last report plus the live position, kept by the main loop so
     * the suspend hook can send a stop without touching player state. */
    PfPlaybackReport suspend_report;
    int  report_active;
    int  report_started;
    uint32_t report_seq;
    uint32_t report_at;
    uint32_t resumed_at;        /* last app_suspend_resume() (0 = never) */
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

    /* Hardware volume keys: the top step extends into the PCM boost. */
    PfVolumeRatchet vol_ratchet;
    int  vol_seen;              /* last volume the OSD was shown for */
    int  vol_muted;             /* console mute flag */
    uint32_t vol_poll_at;
    uint32_t vol_osd_until;
    int  vol_osd_vol;           /* logical 0..30: 30 while boosted */
    int  vol_osd_boost;

    uint32_t frame_no;
    uint32_t frame_start_us;
    int  frame_ms;
    int  frame_ms_max;
    uint32_t fps_start_ms;
    int  fps_frames;
    int  fps;

    /* Debug overlay: network speed sampled from the transport counters. */
    uint32_t debug_rate_at;
    uint32_t debug_rx_seen, debug_tx_seen;
    uint32_t debug_rx_bps, debug_tx_bps;

    uint32_t last_save_ms;
    uint32_t last_net_poll;
    uint32_t last_net_retry;
    uint32_t net_loss_at;      /* first poll that saw the link down (0 = up) */
    uint32_t last_ping_ms;
    int  net_down;
    int  had_network;
    /* No Wi-Fi link yet: show a reconnect screen instead of a server error
     * and retry the page when APCTL comes up. */
    int  net_waiting;
    uint32_t net_wait_since;   /* start of the wait; 15 s then show the help */
    uint32_t net_wait_at;      /* last fast APCTL sample while waiting */
    PortNetState net_state;    /* last APCTL state sampled by app_net_poll */
    uint32_t net_state_at;     /* when net_state last changed */
    uint32_t net_link_reset_at; /* last forced APCTL reset */
    int  net_state_seen;
    int  vpn_enabled;
    int  vpn_up;
    int  vpn_error;
    int  vpn_home_retry_pending;
    int  vpn_test_state;      /* 0 idle, 1 running, 2 ok, 3 failed */
    int  vpn_test_status;
    int  vpn_test_req;
    char vpn_test_msg[160];

    /* Settings -> Software update.  The list is parsed on the worker; the
     * download stages staging/EBOOT.PBP and the UI launches it. */
    int  update_state;      /* LoadState for the releases list */
    int  update_req;
    PfUpdateList update_list;
    int  update_dl_state;   /* 0 idle, 1 downloading/installing, 2 ready, 3 failed */
    int  update_dl_phase;   /* 1 downloading, 2 unzipping/staging */
    int  update_install_pct;
    int  update_dl_req;
    unsigned long update_dl_bytes;
    unsigned long update_dl_total;
    int  update_sel;        /* release index picked for install */
    uint32_t update_launch_at;
    int  update_launch_pending;
    int  update_commit_done;
    int  update_files_ok;   /* package files applied before font_init */
    char update_err[API_ERR_MAX];
    char update_staged[PF_UPDATE_PATH_MAX];
    char update_version[PF_UPDATE_VERSION_MAX];

    int  issue_state;       /* 0 idle, 1 sending, 2 sent, 3 failed */
    int  issue_req;
    int  issue_number;
    char issue_url[PF_REPORT_URL_MAX];
    char issue_err[API_ERR_MAX];

    int  bw_state;          /* APP_BW_* */
    int  bw_req;
    int  bw_kbps;
    int  bw_suggested_kbps;
    int  bw_quality;
    int  bw_fallback;
    int  bw_via_vpn;
    char bw_msg[API_ERR_MAX];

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
    int  settings_tab_focus;   /* Up moved focus from rows to the tab pills */
    int  settings_focus_from;
    uint32_t settings_focus_at;
    int  settings_lib_menu;    /* 0 none, 1 Visible libraries, 2 Recently added */
    int  settings_lib_focus;
    int  settings_lib_scroll;
    uint32_t page_anim_at;
    int  loading_shown;   /* the current page already shows a loading panel */
    int  diag_scroll;
    int  diag_max_scroll;
    int  diag_follow;
    int  quit_after_save;
    int  mark_req;

    int  held_dir;
    int  held_aux;              /* held shoulder key (PFK_L/PFK_R) */
    int  refresh_latch;         /* L+R refresh already fired for this hold */
    uint32_t repeat_at;
    uint32_t aux_repeat_at;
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
/* Hardware volume: start applies the persisted-boost rule, tick extends the
 * top step into the boost, draw paints the level overlay. */
void     app_volume_init(App *a);
void     app_volume_tick(App *a);
void     app_volume_step(App *a, int dir);
void     app_volume_draw(App *a, const Theme *t);
/* Opens the PSP Wi-Fi dialog, asking first when a connection would be dropped. */
void     app_open_netconf(App *a);
void     app_confirm_playlist_delete(App *a, const Item *playlist);
/* Diagnostics: delete the stored log after a confirmation. */
void     app_confirm_clear_logs(App *a);
int      app_next_req(App *a);
void     app_load_home(App *a);
void     app_load_list(App *a);
void     app_load_list_window(App *a, int start);
void     app_load_search(App *a);
void     app_open_search(App *a);
void     app_load_detail(App *a);
void     app_load_seasons(App *a, const char *series_id);
void     app_load_episodes(App *a, const char *season_id);
void     app_load_play_next(App *a, const char *item_id, int item_type);
void     app_load_music_albums(App *a, const char *artist_id);
void     app_load_music_tracks(App *a, const char *parent_id, int artist_mode);
void     app_open_playlist(App *a, const Item *playlist);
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
/* Per-language subtitle style memory. */
void app_player_apply_sub_profile(App *a);
void app_player_remember_sub_profile(App *a);
void     app_report_progress(App *a);
long long app_video_position_ticks(const App *a);
/* Autoplay countdown: >0 while "Next episode in N" is on screen. */
int      app_autoplay_remaining(const App *a);
/* Player OSD actions: skip the active intro/credits range, and control the
 * autoplay countdown. */
int      app_player_skip_segment(App *a);
void     app_autoplay_cancel(App *a);
int      app_autoplay_start_now(App *a);
void     app_sign_in(App *a);
void     app_mark(App *a, const Item *item, int favorite, int value);
void     app_go_connect(App *a, const char *msg);
void     app_retry_current(App *a);
/* Reloads the current browsing page in place, keeping its selection. */
void     app_refresh_page(App *a);
void     app_settings_changed(App *a);
/* Settings -> Network bandwidth test; refuses while a stream is running. */
void     app_start_bandwidth(App *a);
void     app_apply_bandwidth(App *a);
/* Asks before replacing the Playback bitrate with the measured suggestion. */
void     app_confirm_bandwidth(App *a);

/* app_update.c — GitHub releases, staged download and the boot commit. */
void     app_update_check(App *a);
void     app_update_confirm(App *a);
void     app_update_install(App *a);
void     app_update_tick(App *a);
void     app_update_boot_commit(App *a);
void     app_take_update(App *a);

/* app_issue.c — send this run's log as a GitHub issue from Diagnostics. */
void     app_issue_import_token(App *a);
void     app_issue_send(App *a, const char *value);
void     app_take_issue(App *a);

enum {
    APP_EDIT_HOST = 1,
    APP_EDIT_PORT,
    APP_EDIT_USER,
    APP_EDIT_PASSWORD,
    APP_EDIT_DEVICE,
    APP_EDIT_SEARCH,
    APP_EDIT_PLAYLIST,
    APP_EDIT_PLAYLIST_RENAME,
    APP_EDIT_REPORT
};

const Theme *app_theme(const App *a);
void    app_begin_edit(App *a, int field);
void    app_open_player(App *a, const Item *item);
void    app_open_player_from_start(App *a, const Item *item);

/* app_music.c — audio queue, now playing and music detail helpers. */
void app_music_play_item(App *a, const Item *item);
void app_music_play_list(App *a, const Item *items, int count, int start);
void app_music_queue_album(App *a, const Item *items, int count, int start,
                           int play);
void app_music_open_now(App *a);
void app_music_toggle(App *a);
void app_music_next(App *a, int user);
void app_music_prev(App *a);
void app_music_seek(App *a, long long delta_ticks);
void app_music_toggle_shuffle(App *a);
void app_music_cycle_repeat(App *a);
void app_music_stop(App *a);
void app_music_tick(App *a);
void app_music_take(App *a);
void app_music_load_lyrics(App *a);
int  app_music_active(const App *a);
const Item *app_music_current(const App *a);
void app_music_remove_queue(App *a, int index);
void app_music_move_queue(App *a, int from, int dir);
void app_music_draw_bar(App *a, const Theme *t);
void app_music_playlist_action(App *a, int op, const char *playlist_id,
                               const char *name, const char *item_id,
                               const char *entry_id);
void app_music_take_playlist(App *a);
void app_music_theme_start(App *a, const char *item_id);
void app_music_take_theme(App *a);
void app_music_play_theme(App *a);
void app_music_instant_mix(App *a, const Item *seed, int shuffle);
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
void    app_net_wait_start(App *a);
void    app_net_wait_retry(App *a);
void    app_suspend_resume(App *a);
const char *app_page_name(PageId id);

#endif
