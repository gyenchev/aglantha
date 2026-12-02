/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/app_internal.h"
#include "base/log.h"
#include "base/mem.h"
#include "jelly/api.h"
#include "port/port.h"
#include "view/text.h"

#include <strings.h>

static long long app_report_clamp(const App *a, long long pos)
{
    if (pos < 0) pos = 0;
    if (a->report_runtime > 0 && pos > a->report_runtime)
        pos = a->report_runtime;
    return pos;
}

static void app_report_update_source(App *a)
{
    pf_strlcpy(a->report.item_id, a->player_item.id,
               sizeof(a->report.item_id));
    pf_strlcpy(a->report.media_source_id, a->playback.media_source_id,
               sizeof(a->report.media_source_id));
    if (!a->report.media_source_id[0])
        pf_strlcpy(a->report.media_source_id, a->player_item.id,
                   sizeof(a->report.media_source_id));
    pf_strlcpy(a->report.play_session_id, a->playback.play_session_id,
               sizeof(a->report.play_session_id));
    a->report.direct = a->playback.direct;
    a->report.audio_stream = a->playback.audio_stream;
    a->report.sub_stream = a->playback.sub_stream;
    a->report_runtime = a->player_item.runtime_ticks;
}

/* The suspend hook runs on the power callback thread after the main loop has
 * been parked, so it sends this snapshot instead of reading live state. */
static void app_report_snapshot(App *a)
{
    a->suspend_report = a->report;
    a->suspend_report.kind = 2;
    a->suspend_report.failed = 0;
    a->suspend_report.paused = a->video_paused;
    a->suspend_report.position_ticks = app_report_clamp(a, a->report_position);
}

/* Runs just before the console sleeps: stop the server's session now instead
 * of letting it guess playback is still running until its idle timer fires.
 * Playback continues after resume, so the app's own report state is left
 * alone; app_suspend_resume() sends a progress report that brings the item
 * back to Now Playing. */
void app_suspend_hook(void *ctx)
{
    App *a = (App *)ctx;
    PfPlaybackReport r;
    if (!a || !a->worker || !a->report_active || !a->report_started) return;
    r = a->suspend_report;
    r.kind = 2;
    r.seq = ++a->report_seq;
    nw_request_report(a->worker, &r);
    pf_logf("report: suspend stop seq %u at %lld ticks", (unsigned)r.seq,
            r.position_ticks);
    nw_wait_reports(a->worker, 1200);
}

static void app_report_begin(App *a)
{
    a->report_active = 1;
    a->report_started = 0;
    a->report_position = a->playback.start_ticks;
    app_report_update_source(a);
    app_report_snapshot(a);
    a->report_at = port_now_ms();
}

static void app_report_send(App *a, int kind, int failed)
{
    PfPlaybackReport r;
    if (!a || !a->worker || !a->report_active) return;
    r = a->report;
    r.kind = kind;
    r.seq = ++a->report_seq;
    r.failed = failed;
    r.position_ticks = app_report_clamp(a, a->report_position);
    r.paused = a->video_paused;
    if (kind == 0) {
        r.start_time_ticks = (long long)port_wall_seconds() * 10000000LL;
        a->report.start_time_ticks = r.start_time_ticks;
        a->report_started = 1;
    }
    nw_request_report(a->worker, &r);
}

void app_report_progress(App *a)
{
    if (!a || !a->report_active || !a->report_started) return;
    if (a->net_down) {
        a->report_at = port_now_ms() + 10000;
        return;
    }
    a->report_position = app_video_position_ticks(a);
    app_report_snapshot(a);
    app_report_send(a, 1, 0);
    a->report_at = port_now_ms() + 10000;
}

void app_report_stop(App *a, int failed)
{
    int finished;
    long long pos;
    if (!a || !a->report_active) return;
    finished = !failed && a->video_state == 3;
    if (finished)
        a->report_position = a->report_runtime;
    else
        a->report_position = app_report_clamp(a, a->report_position);
    app_report_send(a, 2, failed);
    pos = finished ? 0 : a->report_position;
    if (a->detail.item.id[0] && !strcmp(a->detail.item.id, a->report.item_id)) {
        a->detail.item.position_ticks = pos;
        if (finished) a->detail.item.played = 1;
    }
    if (a->player_item.id[0] && !strcmp(a->player_item.id, a->report.item_id))
        a->player_item.position_ticks = pos;
    a->report_active = 0;
    a->report_started = 0;
}

void app_report_tick(App *a)
{
    uint32_t now;
    if (!a || !a->report_active || a->video_state != 2) return;
    if (a->startup_wifi_pending || a->startup_wifi_waiting) return;
    if (a->video_seeking || a->video_seek_pending) return;
    now = port_now_ms();
    if (!a->report_started) {
        a->report_position = a->player_item.position_ticks;
        if (a->net_down) return;
        app_report_send(a, 0, 0);
        a->report_at = now + 10000;
        return;
    }
    a->report_position = app_video_position_ticks(a);
    app_report_snapshot(a);
    if ((int32_t)(now - a->report_at) >= 0)
        app_report_progress(a);
}

void app_stop_video(App *a)
{
    if (!a) return;
    if (a->report_active) {
        if (a->video_state == 2)
            a->report_position = app_video_position_ticks(a);
        app_report_stop(a, a->video_state == 4);
    }
    port_video_close();
    if (a->video_state != 0 && a->worker) nw_video_release(a->worker);
    pf_subtitle_free(&a->subtitle);
    a->subtitle_req = 0;
    a->subtitle_pending = 0;
    a->subtitle_loaded = 0;
    a->subtitle_index = -1;
    a->video_state = 0;
    a->video_req = 0;
    a->playback_state = LOAD_IDLE;
    a->playback_req = 0;
    memset(&a->playback, 0, sizeof(a->playback));
    a->video_ms = a->video_target = 0;
    a->video_frames = 0;
    a->video_paused = 0;
    a->video_osd = 0;
    a->video_osd_sel = 0;
    a->video_osd_at = 0;
    a->video_osd_panel = PF_OSD_PANEL_NONE;
    a->video_panel_focus = 0;
    a->video_pending_sub_set = 0;
    a->video_pending_audio_set = 0;
    a->subtitle_pending_index = -1;
    a->video_restart_pending = 0;
    a->video_restart_paused = 0;
    a->video_restart_osd = 0;
    a->video_restart_ticks = 0;
    a->play_audio_stream = -2;
    a->server_sub_stream = -2;
    a->video_seeking = 0;
    a->video_seek_pending = 0;
    a->seek_repeat_step = 0;
    a->seek_repeat_at = 0;
    a->video_pos_ms = 0;
    a->video_err[0] = 0;
    a->buffer_valid = 0;
    a->buffer_start_ticks = 0;
    a->buffer_end_ticks = 0;
    a->report_active = 0;
    a->report_started = 0;
    a->report_position = 0;
    a->report_runtime = 0;
    memset(&a->report, 0, sizeof(a->report));
}

void app_start_playback(App *a)
{
    int audio, sub;
    if (!a || !a->worker || !a->player_item.id[0]) return;
    /* app_stop_video() clears the per-item track choices; the caller has just
     * selected the ones for this playback (or app_capture_tracks() did). */
    audio = a->play_audio_stream;
    sub = a->server_sub_stream;
    app_stop_video(a);
    a->play_audio_stream = audio;
    a->server_sub_stream = sub;
    /* Let a just-queued stop report land before the new start report. */
    nw_wait_reports(a->worker, 800);
    a->playback_state = LOADING;
    memset(&a->playback, 0, sizeof(a->playback));
    a->status[0] = 0;
    a->playback_req = app_next_req(a);
    nw_set_config(a->worker, &a->cfg, 0);
    a->video_paused = 0;
    a->video_osd = 0;
    a->video_seeking = 0;
    a->video_seek_pending = 0;
    a->video_start_bitrate = a->cfg.bitrate_kbps;
    a->video_start_buffer = a->cfg.video_buffer;
    a->video_start_cache = a->cfg.video_cache_mb;
    a->video_start_sub_render = a->cfg.sub_render;
    nw_request_playback(a->worker, a->playback_req, a->player_item.id,
                        a->cfg.bitrate_kbps, a->player_item.position_ticks,
                        a->play_audio_stream, a->server_sub_stream);
    pf_logf("playback: req %d item %s at %lld ticks", a->playback_req,
            a->player_item.id, a->player_item.position_ticks);
}

long long app_video_position_ticks(const App *a)
{
    if (!a) return 0;
    if (a->music_audio_state == 2 && a->video_state == 0)
        return a->music_pos_ticks;
    if (a->video_seek_pending)
        return a->video_seek_ticks;
    if (a->video_seeking)
        return a->player_item.position_ticks;
    if (a->video_state == 0 && a->playback_state != LOADED)
        return a->player_item.position_ticks;
    return a->playback.start_ticks + (long long)port_video_position_ms() * 10000;
}

void app_seek_playback(App *a, long long ticks)
{
    long long limit, before;
    if (!a || !a->worker || !a->player_item.id[0] || a->video_state != 2)
        return;
    before = app_video_position_ticks(a);
    if (ticks < 0) ticks = 0;
    limit = a->player_item.runtime_ticks;
    if (limit > 50000000LL && ticks > limit - 50000000LL)
        ticks = limit - 50000000LL;
    else if (limit > 0 && ticks > limit)
        ticks = limit;
    a->video_seek_ticks = ticks;
    a->video_seek_pending = 1;
    a->video_seek_at = port_now_ms() + 600;
    a->seek_repeat_step = ticks - before;
    a->seek_repeat_at = port_now_ms() + (uint32_t)a->cfg.seek_repeat_ms;
    pf_logf("playback: seek queued to %lld ticks", ticks);
}

void app_start_pending_seek(App *a)
{
    long long ticks;
    uint32_t now;
    if (!a || !a->video_seek_pending)
        return;
    now = port_now_ms();
    if (a->seek_held) {
        /* Holding a seek button keeps adding steps to the pending target,
         * but the stream only repositions after release. */
        if (a->cfg.seek_repeat_ms > 0 && a->seek_repeat_step != 0 &&
            (int32_t)(now - a->seek_repeat_at) >= 0) {
            app_seek_playback(a, app_video_position_ticks(a) +
                                 a->seek_repeat_step);
        }
        a->video_seek_at = port_now_ms() + 600;
        return;
    }
    if ((int32_t)(now - a->video_seek_at) < 0)
        return;
    ticks = a->video_seek_ticks;
    a->video_seek_pending = 0;
    a->seek_repeat_step = 0;
    a->player_item.position_ticks = ticks;
    a->video_seeking = 1;
    app_report_progress(a);
    a->video_pos_ms = (int)(ticks / 10000);
    a->video_frames = 0;
    a->video_err[0] = 0;
    {
        long long cstart = 0, cend = 0;
        if (a->worker && nw_cache_range(a->worker, &cstart, &cend) &&
            ticks >= cstart && ticks <= cend) {
            a->video_req = app_next_req(a);
            /* Keep the live stream job: it replays cached segments and then
             * continues from the network. */
            port_video_close();
            nw_request_cache_seek(a->worker, a->video_req, ticks);
            a->video_state = 2;
            pf_logf("playback: cached seek to %lld ticks (%lld..%lld)",
                    ticks, cstart, cend);
            return;
        }
    }
    /* Keep the player page and the last decoded VRAM surface: the picture
     * stays up while the replacement stream is negotiated. */
    port_video_close();
    nw_video_release(a->worker);
    a->video_state = 2;

    a->playback_state = LOADING;
    memset(&a->playback, 0, sizeof(a->playback));
    a->status[0] = 0;
    a->playback_req = app_next_req(a);
    nw_set_config(a->worker, &a->cfg, 0);
    nw_request_playback(a->worker, a->playback_req, a->player_item.id,
                        a->cfg.bitrate_kbps, ticks,
                        a->play_audio_stream, a->server_sub_stream);
    pf_logf("playback: seeking to %lld ticks", ticks);
}

void app_begin_stream(App *a)
{
    char safe[192];
    size_t n;
    if (!a || !a->worker || !a->playback.url[0]) return;
    a->subtitle_pending = 0;
    nw_request_stream(a->worker, a->video_req, a->playback.url,
                      a->playback.start_ticks);
    /* The stream URL carries the API key in its query string; never put that
     * in the log. */
    n = strcspn(a->playback.url, "?");
    if (n >= sizeof(safe)) n = sizeof(safe) - 1;
    memcpy(safe, a->playback.url, n);
    safe[n] = 0;
    pf_logf("playback: stream %s", safe);
}

/* PlaybackInfo is the first place a "Play next" or home-resume playback gets
 * a track list.  With local rendering, pick the matching text track there so
 * the server is never asked to burn subtitles. */
static void app_auto_local_subtitle(App *a)
{
    const Track *tracks;
    int count = 0, i, match = -1, first = -1;
    if (!a || a->cfg.sub_render != PF_SUB_RENDER_LOCAL) return;
    if (!strcasecmp(a->cfg.sub_lang, "off")) return;
    if (a->sub_local_active || a->play_sub_stream >= 0) return;
    tracks = app_player_tracks(a, &count);
    for (i = 0; i < count; i++) {
        if (tracks[i].type != 1) continue;
        if (!track_is_text_subtitle(&tracks[i])) continue;
        if (first < 0) first = tracks[i].index;
        if (a->cfg.sub_lang[0] &&
            !strcasecmp(tracks[i].language, a->cfg.sub_lang)) {
            match = tracks[i].index;
            break;
        }
    }
    if (a->cfg.sub_lang[0]) {
        if (match < 0) return;
    } else {
        match = first;
    }
    if (match < 0) return;
    a->play_sub_stream = match;
    a->server_sub_stream = -1;
    a->sub_local_active = 1;
    a->playback.sub_stream = match;
    pf_logf("subtitles: local rendering auto-picked track %d", match);
}

void app_take_playback(App *a)
{
    NwPlaybackEvent pe;
    while (nw_take_playback(a->worker, &pe)) {
        if (pe.req != a->playback_req) continue;
        if (!app_page(a) || app_page(a)->id != PAGE_PLAYER) continue;
        if (pe.ok && pe.src.url[0]) {
            a->playback = pe.src;
            /* The server was asked for -1 so it does not burn in the
             * track we render locally; reports still name it. */
            if (a->sub_local_active && a->play_sub_stream >= 0)
                a->playback.sub_stream = a->play_sub_stream;
            else
                app_auto_local_subtitle(a);
            a->playback_state = LOADED;
            a->video_req = app_next_req(a);
            /* During a seek the player keeps showing the last decoded
             * picture with its own overlay; switching to the buffering
             * page here would throw that frame away. */
            if (!a->video_seeking) {
                a->video_state = 1;
                a->video_ms = a->video_target = 0;
            }
            a->video_err[0] = 0;
            if (a->sub_local_active && a->play_sub_stream >= 0 &&
                !(a->subtitle_loaded &&
                  a->subtitle_index == a->play_sub_stream)) {
                if (!app_player_fetch_sub(a, a->play_sub_stream))
                    app_begin_stream(a);
            } else {
                app_begin_stream(a);
            }
        } else {
            app_report_stop(a, 1);
            a->playback_state = ERROR;
            a->video_state = 4;
            a->video_seek_pending = 0;
            a->video_seeking = 0;
            a->video_restart_pending = 0;
            a->video_restart_paused = 0;
            a->video_restart_osd = 0;
            memset(&a->playback, 0, sizeof(a->playback));
        }
    }
}

void app_take_subtitle(App *a)
{
    NwSubtitleEvent se;
    while (nw_take_subtitle(a->worker, &se)) {
        if (se.req != a->subtitle_req) {
            if (se.data) pf_mem_free((void *)se.data);
            continue;
        }
        a->subtitle_pending = 0;
        {
            int index = a->subtitle_pending_index;
            int live = a->video_state == 2;
            pf_subtitle_free(&a->subtitle);
            a->subtitle_loaded = 0;
            a->subtitle_index = -1;
            if (se.ok && se.data && se.len &&
                pf_subtitle_parse(&a->subtitle, se.data, se.len) == PF_OK) {
                a->subtitle_loaded = 1;
                a->subtitle_index = index;
                text_prewarm(a->subtitle.text);
                pf_logf("subtitles: %d cues loaded for track %d",
                        a->subtitle.count, index);
            } else {
                pf_logf("subtitles: local track unavailable; no overlay");
                app_toast(a, "Subtitles unavailable", 1);
            }
            if (se.data) pf_mem_free((void *)se.data);
            /* A swap while the film is running must not start a second
             * stream job; only the initial fetch gates playback. */
            if (!live) app_begin_stream(a);
        }
    }
}

void app_take_video(App *a)
{
    NwVideoEvent ve;
    while (nw_take_video(a->worker, &ve)) {
        if (ve.req != a->video_req) continue;
        if (ve.ok) {
            int was_seeking = a->video_seeking;
            if (port_video_open(ve.data, ve.audio, ve.len,
                                ve.seek_ms) == PF_OK) {
                a->playback.start_ticks = ve.start_ticks;
                a->video_state = 2;
                a->video_frames = 0;
                if (!was_seeking) a->video_paused = 0;
                a->video_seeking = 0;
                if (!was_seeking) a->video_osd = 0;
                a->video_pos_ms = (int)(ve.start_ticks / 10000) +
                                  port_video_position_ms();
                if (a->video_restart_pending) {
                    a->video_restart_pending = 0;
                    a->video_paused = a->video_restart_paused ? 1 : 0;
                    a->video_restart_paused = 0;
                    if (a->video_restart_osd) {
                        a->video_osd = 1;
                        a->video_osd_sel = PF_OSD_VIDEO;
                        a->video_osd_panel = PF_OSD_PANEL_NONE;
                        a->video_osd_at = port_now_ms();
                        a->video_restart_osd = 0;
                    }
                }
                if (a->video_paused) port_video_pause(1);
                if (was_seeking && a->report_active) {
                    app_report_update_source(a);
                    /* The seek commit already reported the target;
                     * wait for the next periodic check-in. */
                    a->report_at = port_now_ms() + 10000;
                } else {
                    app_report_begin(a);
                }
                pf_logf("video: playing %dx%d, %d frames%s", ve.width,
                        ve.height, ve.frames,
                        ve.from_cache ? " (cache)" : "");
            } else {
                app_report_stop(a, 1);
                a->video_state = 4;
                a->video_seeking = 0;
                a->video_seek_pending = 0;
                a->video_restart_pending = 0;
                a->video_restart_paused = 0;
                a->video_restart_osd = 0;
                pf_strlcpy(a->video_err, port_video_error(),
                           sizeof(a->video_err));
            }
        } else {
            if (a->video_state == 2)
                a->report_position = app_video_position_ticks(a);
            app_report_stop(a, 1);
            a->video_state = 4;
            a->video_seeking = 0;
            a->video_seek_pending = 0;
            a->video_restart_pending = 0;
            a->video_restart_paused = 0;
            a->video_restart_osd = 0;
            pf_strlcpy(a->video_err, ve.err, sizeof(a->video_err));
        }
    }
    if ((a->video_state == 1 || a->video_seeking) && a->worker) {
        static uint32_t last_log;
        uint32_t now = port_now_ms();
        int stage = 0;
        nw_video_progress(a->worker, &a->video_ms, &a->video_target,
                          &stage, NULL, 0);
        if (pf_deadline_reached(last_log, now, 2000)) {
            last_log = now;
            pf_logf("player: buffering %d/%d ms, stage %d",
                    a->video_ms, a->video_target, stage);
        }
    }
    if (a->video_state == 2) {
        a->video_frames = port_video_frames();
        if (!a->video_seeking)
            a->video_pos_ms = (int)(a->playback.start_ticks / 10000) +
                              port_video_position_ms();
        if (port_video_failed()) {
            a->report_position = app_video_position_ticks(a);
            app_report_stop(a, 1);
            a->video_state = 4;
            pf_strlcpy(a->video_err, port_video_error(),
                       sizeof(a->video_err));
        } else if (port_video_finished()) {
            a->video_state = 3;
            app_report_stop(a, 0);
            pf_logf("video: finished after %d frames", a->video_frames);
        }
    }
}
