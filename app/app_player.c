/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/app_internal.h"
#include "base/config.h"
#include "base/log.h"
#include "port/port.h"
#include "view/font.h"

#include <string.h>
#include <strings.h>

/* The detail page's track menu indexes its own track table; Jellyfin wants
 * the MediaStream Index.  Off means -1, which is also what stops the server
 * from burning its default subtitle track into the picture; -2 asks the
 * server to apply the user's own preference.  For audio with no language
 * match, the server's DefaultAudioStreamIndex is the track it would pick, so
 * sending it keeps the detail page, the player deck and playback in sync. */
static int app_track_stream(const ItemDetail *d, int type, const char *lang)
{
    int index = item_track_media_index(d, type, lang);
    if (index < 0 && type == 0) index = d->default_audio_index;
    return index >= 0 ? index : -2;
}

static void app_capture_tracks(App *a, const Item *item)
{
    const ItemDetail *d = &a->detail;
    int use_detail = d->item.id[0] && (!item || !strcmp(d->item.id, item->id));
    /* With local rendering, an unknown track means "off" rather than letting
     * Jellyfin burn in its default subtitle (expensive, and it can disagree
     * with what the OSD shows). */
    int local_mode = a->cfg.sub_render == PF_SUB_RENDER_LOCAL;
    int sub = local_mode ? -1 : -2;

    /* -2 lets the server apply its synced per-user audio/subtitle
     * preferences; -1 is an explicit subtitle Off.  When the language is
     * known, pass the MediaStream Index the server gave us. */
    a->play_audio_stream = use_detail
        ? app_track_stream(d, 0, a->cfg.audio_lang) : -2;

    if (!strcasecmp(a->cfg.sub_lang, "off")) {
        sub = -1;
    } else if (use_detail) {
        int found = app_track_stream(d, 1, a->cfg.sub_lang);
        if (found >= 0 || !local_mode) sub = found;
    }
    a->play_sub_stream = sub;
    a->server_sub_stream = sub;
    a->sub_local_active = 0;

    /* Local rendering needs a concrete MediaStream index and a text format.
     * Prefer the track selected on the detail page (it may have no language
     * code); otherwise resolve the preferred language.  Bitmap subtitles stay
     * server-side. */
    if (a->cfg.sub_render == PF_SUB_RENDER_LOCAL && use_detail) {
        Page *p = app_page(a);
        int text = 0;
        int local = -1;
        /* Only trust the detail page selection when it still matches the
         * preferred language (it can be stale after a Settings change). */
        if (p && p->id == PAGE_DETAIL && p->sub_index >= 0 &&
            p->sub_index < d->track_count &&
            d->tracks[p->sub_index].type == 1 &&
            strcasecmp(a->cfg.sub_lang, "off") != 0 &&
            ((!a->cfg.sub_lang[0] &&
              !d->tracks[p->sub_index].language[0]) ||
             (a->cfg.sub_lang[0] &&
              !strcasecmp(d->tracks[p->sub_index].language,
                          a->cfg.sub_lang)))) {
            local = d->tracks[p->sub_index].index;
            text = track_is_text_subtitle(&d->tracks[p->sub_index]);
        } else if (a->cfg.sub_lang[0] &&
                   strcasecmp(a->cfg.sub_lang, "off") != 0) {
            local = detail_sub_stream_index(d, a->cfg.sub_lang, &text);
        }
        if (local >= 0 && text) {
            a->sub_local_active = 1;
            a->play_sub_stream = local;
            a->server_sub_stream = -1;
            pf_logf("subtitles: local rendering track %d", local);
        } else if (local >= 0) {
            a->play_sub_stream = local;
            a->server_sub_stream = local;
            pf_logf("subtitles: track %d is bitmap, server burn-in", local);
        } else if (a->cfg.sub_lang[0] &&
                   strcasecmp(a->cfg.sub_lang, "off") != 0) {
            /* Local rendering has no matching text track in this file; the
             * OSD can still pick one after PlaybackInfo returns its list. */
            a->play_sub_stream = -1;
            a->server_sub_stream = -1;
        }
    }
}

/* ------------------------------------------------------ player OSD tracks */

const Track *app_player_tracks(const App *a, int *count)
{
    if (count) *count = 0;
    if (!a) return NULL;
    if (a->playback.track_count > 0) {
        if (count) *count = a->playback.track_count;
        return a->playback.tracks;
    }
    /* Old playback responses have no track list; the detail page is a
     * usable fallback while it still describes the playing item. */
    if (a->detail.track_count > 0 && a->detail.item.id[0] &&
        a->player_item.id[0] &&
        !strcmp(a->detail.item.id, a->player_item.id)) {
        if (count) *count = a->detail.track_count;
        return a->detail.tracks;
    }
    return NULL;
}

const Track *app_player_track(const App *a, int type, int media_index)
{
    int count = 0, i;
    const Track *tracks = app_player_tracks(a, &count);
    if (!tracks || media_index < 0) return NULL;
    for (i = 0; i < count; i++)
        if (tracks[i].type == type && tracks[i].index == media_index)
            return &tracks[i];
    return NULL;
}

int app_player_active_audio(const App *a)
{
    return a ? a->play_audio_stream : -2;
}

int app_player_active_sub(const App *a)
{
    if (!a) return -1;
    return a->sub_local_active ? a->play_sub_stream : a->server_sub_stream;
}

static void app_player_note_audio(App *a, int index)
{
    const Track *t = app_player_track(a, 0, index);
    if (t && t->language[0])
        pf_strlcpy(a->cfg.audio_lang, t->language, sizeof(a->cfg.audio_lang));
    else
        a->cfg.audio_lang[0] = 0;
    a->cfg.dirty = 1;
}

static void app_player_note_sub(App *a, int index)
{
    const Track *t = app_player_track(a, 1, index);
    if (index == -1)
        pf_strlcpy(a->cfg.sub_lang, "off", sizeof(a->cfg.sub_lang));
    else if (t && t->language[0])
        pf_strlcpy(a->cfg.sub_lang, t->language, sizeof(a->cfg.sub_lang));
    else
        a->cfg.sub_lang[0] = 0;
    a->cfg.dirty = 1;
    if (index >= 0) app_player_apply_sub_profile(a);
}

static void app_sub_profile_key(const App *a, char *buf, size_t cap)
{
    const Track *t = app_player_track(a, 1, app_player_active_sub(a));
    settings_sub_profile_key(t ? t->language : a->cfg.sub_lang, buf, cap);
}

void app_player_apply_sub_profile(App *a)
{
    char key[16];
    int delay = 0, size = 0;
    if (!a) return;
    app_sub_profile_key(a, key, sizeof(key));
    if (!settings_sub_profile_lookup(&a->cfg, key, &delay, &size)) {
        pf_logf("subtitles: no saved style for '%s'", key);
        return;
    }
    a->cfg.sub_delay_ms = delay;
    a->cfg.sub_size = PF_CLAMP(size, 0, PF_SUB_SIZE_COUNT - 1);
    a->cfg.dirty = 1;
    pf_logf("subtitles: restored '%s' style (delay %d ms, size %d)", key,
            delay, a->cfg.sub_size);
}

void app_player_remember_sub_profile(App *a)
{
    char key[16];
    if (!a) return;
    app_sub_profile_key(a, key, sizeof(key));
    settings_sub_profile_store(&a->cfg, key, a->cfg.sub_delay_ms,
                               a->cfg.sub_size);
    a->cfg.dirty = 1;
}

int app_player_fetch_sub(App *a, int index)
{
    if (!a || !a->worker || index < 0) return 0;
    if (a->subtitle_loaded && a->subtitle_index == index &&
        a->subtitle.count > 0)
        return 0;
    a->subtitle_req = app_next_req(a);
    a->subtitle_pending = 1;
    a->subtitle_pending_index = index;
    nw_request_subtitle(a->worker, a->subtitle_req, a->player_item.id,
                        a->playback.media_source_id, index);
    pf_logf("subtitles: fetching track %d for local render (item %s, source %s)",
            index, a->player_item.id,
            a->playback.media_source_id[0] ? a->playback.media_source_id
                                           : "(item)");
    return 1;
}

/* 0 = applied live, 1 = staged for restart when the settings panel closes. */
int app_player_pick_sub(App *a, int index)
{
    if (!a) return 0;
    if (index >= 0) a->video_last_sub = index;
    if (index == app_player_active_sub(a) &&
        a->cfg.sub_render == a->video_start_sub_render) {
        a->video_pending_sub_set = 0;
        return 0;
    }
    /* Stage every track change: cycling the panel must not fetch cues until
     * the user closes it. */
    a->video_pending_sub = index;
    a->video_pending_sub_set = 1;
    app_player_prune_pending(a);
    return a->video_pending_sub_set;
}

void app_player_pick_audio(App *a, int index)
{
    if (!a) return;
    if (index == a->play_audio_stream) {
        a->video_pending_audio_set = 0;
        return;
    }
    a->video_pending_audio = index;
    a->video_pending_audio_set = 1;
}

void app_player_prune_pending(App *a)
{
    if (!a) return;
    if (a->video_pending_sub_set &&
        a->video_pending_sub == app_player_active_sub(a) &&
        a->cfg.sub_render == a->video_start_sub_render)
        a->video_pending_sub_set = 0;
    if (a->video_pending_audio_set &&
        a->video_pending_audio == a->play_audio_stream)
        a->video_pending_audio_set = 0;
}

int app_player_pending(const App *a)
{
    if (!a) return 0;
    return a->video_pending_sub_set || a->video_pending_audio_set ||
           a->cfg.bitrate_kbps != a->video_start_bitrate ||
           a->cfg.video_buffer != a->video_start_buffer ||
           a->cfg.video_cache_mb != a->video_start_cache ||
           a->cfg.sub_render != a->video_start_sub_render;
}

void app_player_discard_pending(App *a)
{
    if (!a) return;
    a->video_pending_sub_set = 0;
    a->video_pending_audio_set = 0;
    a->cfg.bitrate_kbps = a->video_start_bitrate;
    a->cfg.video_buffer = a->video_start_buffer;
    a->cfg.video_cache_mb = a->video_start_cache;
    a->cfg.sub_render = a->video_start_sub_render;
    a->cfg.dirty = 1;
}

int app_player_apply_pending(App *a, int reopen_osd)
{
    const Track *t;
    long long pos;
    int audio, sub, local = 0, restart;

    if (!a || a->video_state != 2) return 0;
    app_player_prune_pending(a);
    if (!app_player_pending(a)) return 0;

    audio = a->video_pending_audio_set ? a->video_pending_audio
                                       : a->play_audio_stream;
    sub = a->video_pending_sub_set ? a->video_pending_sub
                                   : app_player_active_sub(a);
    t = app_player_track(a, 1, sub);
    if (a->cfg.sub_render == PF_SUB_RENDER_LOCAL && sub >= 0 && t &&
        track_is_text_subtitle(t))
        local = 1;
    restart = a->video_pending_audio_set ||
              a->cfg.bitrate_kbps != a->video_start_bitrate ||
              a->cfg.video_buffer != a->video_start_buffer ||
              a->cfg.video_cache_mb != a->video_start_cache ||
              a->cfg.sub_render != a->video_start_sub_render;

    /* A text track can be added, swapped or cleared on the running stream
     * when it has no burned-in subtitles.  The fetch happens here, after the
     * panel closed, not while the user is cycling the track list. */
    if (!restart && a->server_sub_stream == -1 &&
        a->cfg.sub_render == PF_SUB_RENDER_LOCAL &&
        a->cfg.sub_render == a->video_start_sub_render &&
        (sub == -1 || local)) {
        app_player_note_sub(a, sub);
        a->play_sub_stream = sub;
        a->server_sub_stream = -1;
        a->sub_local_active = sub >= 0;
        a->playback.sub_stream = sub;
        a->video_pending_sub_set = 0;
        if (sub >= 0) app_player_fetch_sub(a, sub);
        return 0;
    }

    if (!a->worker) return 0;

    app_player_note_audio(a, audio);
    app_player_note_sub(a, sub);
    a->play_audio_stream = audio;
    a->play_sub_stream = sub;
    a->server_sub_stream = local ? -1 : sub;
    a->sub_local_active = local;
    a->video_pending_sub_set = 0;
    a->video_pending_audio_set = 0;

    pos = app_video_position_ticks(a);
    if (pos < 0) pos = 0;
    a->player_item.position_ticks = pos;
    a->video_restart_paused = a->video_paused;
    a->video_restart_osd = reopen_osd ? 1 : 0;
    app_start_playback(a);
    a->video_restart_pending = 1;
    a->video_restart_ticks = pos;
    app_toast(a, "Applying video settings...", 0);
    pf_logf("player: restarting at %lld ticks with audio %d, subs %d%s",
            pos, audio, sub, local ? " (local)" : "");
    return 1;
}

static int app_player_first_sub(const App *a)
{
    int count = 0, pos;
    const Track *tracks = app_player_tracks(a, &count);
    if (!tracks) return -2;
    pos = track_first_subtitle(tracks, count);
    return pos < 0 ? -2 : tracks[pos].index;
}

void app_player_toggle_subtitles(App *a)
{
    int cur, target;
    if (!a || a->video_state != 2) return;
    cur = app_player_active_sub(a);
    if (cur == -1) {
        target = a->video_last_sub;
        if (target < 0) target = app_player_first_sub(a);
        if (target < 0) return;
        app_player_pick_sub(a, target);
        if (app_player_pending(a)) {
            app_player_apply_pending(a, 1);
            app_toast(a, "Turning subtitles on...", 0);
        } else {
            app_toast(a, "Subtitles on", 0);
        }
    } else {
        if (cur >= 0) a->video_last_sub = cur;
        app_player_pick_sub(a, -1);
        if (app_player_pending(a)) {
            app_player_apply_pending(a, 1);
            app_toast(a, "Turning subtitles off...", 0);
        } else {
            app_toast(a, "Subtitles off", 0);
        }
    }
}

void app_open_player(App *a, const Item *item)
{
    Page *p;
    if (!item) item = &a->detail.item;
    app_capture_tracks(a, item);
    a->player_item = *item;
    a->video_last_sub = a->play_sub_stream >= 0 ? a->play_sub_stream : -1;
    if (a->sub_local_active && a->play_sub_stream >= 0)
        app_player_apply_sub_profile(a);
    port_audio_set_boost_db(a->cfg.audio_boost_db);
    if (a->worker) nw_set_browse(a->worker, 0);
    p = app_push(a, PAGE_PLAYER, item->name[0] ? item->name : "Playback");
    app_enter_page(a, p);
    app_start_playback(a);
}

/* "Start over" plays the same item but ignores the saved position; the start
 * report at 0 lets the server move the resume point too. */
void app_open_player_from_start(App *a, const Item *item)
{
    Item start;
    if (!item) return;
    start = *item;
    start.position_ticks = 0;
    app_open_player(a, &start);
}

/* Switches the player to another item without pushing a page: the autoplay
 * countdown and "play next" in the OSD use it. */
void app_player_play_item(App *a, const Item *item)
{
    Item it;
    if (!a || !item || !item->id[0]) return;
    it = *item;
    app_capture_tracks(a, &it);
    a->player_item = it;
    a->video_last_sub = a->play_sub_stream >= 0 ? a->play_sub_stream : -1;
    if (a->sub_local_active && a->play_sub_stream >= 0)
        app_player_apply_sub_profile(a);
    port_audio_set_boost_db(a->cfg.audio_boost_db);
    app_start_playback(a);
    pf_logf("player: now playing %s", it.name[0] ? it.name : it.id);
}
