/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Audio queue, the now-playing state and the music worker results.  The
 * player state lives in App, not in a Page, so tracks keep playing while the
 * user browses the library (MUS-2/MUS-7). */
#include "app/app_internal.h"
#include "base/config.h"
#include "base/log.h"
#include "port/port.h"
#include "view/buttons.h"
#include "view/font.h"
#include "view/widget.h"

const Item *app_music_current(const App *a)
{
    if (!a || a->music_queue_count <= 0 ||
        a->music_queue_index < 0 || a->music_queue_index >= a->music_queue_count)
        return NULL;
    return &a->music_queue[a->music_queue_index];
}

int app_music_active(const App *a)
{
    return a && a->music_queue_count > 0 && a->music_queue_index >= 0 &&
           a->music_queue_index < a->music_queue_count &&
           a->music_audio_state != 0;
}

static void music_report_fill(App *a, int kind, int failed)
{
    PfPlaybackReport r;
    const Item *it = app_music_current(a);
    memset(&r, 0, sizeof(r));
    if (it) {
        pf_strlcpy(r.item_id, it->id, sizeof(r.item_id));
        pf_strlcpy(r.media_source_id, a->music_src.media_source_id,
                   sizeof(r.media_source_id));
        if (!r.media_source_id[0])
            pf_strlcpy(r.media_source_id, it->id, sizeof(r.media_source_id));
        pf_strlcpy(r.play_session_id, a->music_src.play_session_id,
                   sizeof(r.play_session_id));
    }
    r.kind = kind;
    r.seq = ++a->report_seq;
    r.position_ticks = a->music_pos_ticks;
    r.start_time_ticks = a->report.start_time_ticks;
    r.paused = a->music_paused;
    r.failed = failed;
    r.direct = a->music_src.direct;
    r.audio_stream = -1;
    r.sub_stream = -1;
    a->report = r;
    a->suspend_report = r;
    a->report_active = 1;
    a->report_position = r.position_ticks;
    if (a->worker) nw_request_report(a->worker, &r);
}

static void music_report_start(App *a)
{
    a->report.start_time_ticks =
        (long long)port_wall_seconds() * 10000000LL;
    a->report_started = 1;
    music_report_fill(a, 0, 0);
    a->music_report_at = port_now_ms() + 10000u;
}

static void music_report_stop(App *a, int failed, int finished)
{
    const Item *it;
    long long pos;
    if (!a->report_active) return;
    it = app_music_current(a);
    if (!it) {
        a->report_active = 0;
        a->report_started = 0;
        return;
    }
    pos = finished ? it->runtime_ticks : a->music_pos_ticks;
    if (pos < 0) pos = 0;
    if (it->runtime_ticks > 0 && pos > it->runtime_ticks) pos = it->runtime_ticks;
    a->music_pos_ticks = pos;
    music_report_fill(a, 2, failed);
    if (a->detail.item.id[0] && !strcmp(a->detail.item.id, it->id)) {
        a->detail.item.position_ticks = finished ? 0 : pos;
        if (finished) a->detail.item.played = 1;
    }
    if (a->music_queue_index >= 0 &&
        a->music_queue_index < a->music_queue_count) {
        a->music_queue[a->music_queue_index].position_ticks =
            finished ? 0 : pos;
        if (finished) a->music_queue[a->music_queue_index].played = 1;
    }
    a->report_active = 0;
    a->report_started = 0;
}

static void music_start_index(App *a, int index, long long start_ticks,
                              int user)
{
    const Item *it;
    if (!a || index < 0 || index >= a->music_queue_count) return;
    if (a->music_audio_state == 2 || a->music_audio_state == 1) {
        port_audio_stop();
        music_report_stop(a, 0, a->music_audio_state == 3);
        if (a->worker) nw_audio_release(a->worker);
    }
    a->music_busy = 0;
    a->music_queue_index = index;
    it = &a->music_queue[index];
    a->music_item = *it;
    if (start_ticks < 0) start_ticks = user ? it->position_ticks : 0;
    if (start_ticks < 0) start_ticks = 0;
    a->music_base_ticks = start_ticks;
    a->music_pos_ticks = start_ticks;
    a->music_duration_ms = (int)(it->runtime_ticks / 10000);
    a->music_chapter_count = 0;
    a->music_audio_state = 1;
    a->music_paused = 0;
    a->music_queue_wanted = index;
    a->music_audio_req = app_next_req(a);
    a->music_lyrics_state = 0;
    a->music_lyrics_req = 0;
    memset(&a->lyrics, 0, sizeof(a->lyrics));
    if (a->worker) {
        nw_set_config(a->worker, &a->cfg, 0);
        nw_request_audio(a->worker, a->music_audio_req, it->id, start_ticks);
    }
    pf_logf("music: play %s at %lld ticks (queue %d/%d)", it->name,
            start_ticks, index + 1, a->music_queue_count);
}

void app_music_play_list(App *a, const Item *items, int count, int start)
{
    int i, n;
    if (!a || !items || count <= 0) return;
    if (count > PF_MUSIC_QUEUE) count = PF_MUSIC_QUEUE;
    for (i = 0; i < count; i++) a->music_queue[i] = items[i];
    a->music_queue_count = count;
    n = start;
    if (n < 0) n = 0;
    if (n >= count) n = 0;
    if (a->music_shuffle) {
        int j;
        for (i = count - 1; i > 0; i--) {
            Item tmp;
            j = (int)(port_random() % (uint32_t)(i + 1));
            tmp = a->music_queue[i];
            a->music_queue[i] = a->music_queue[j];
            a->music_queue[j] = tmp;
        }
        n = 0;
    }
    music_start_index(a, n, -1, 1);
}

void app_music_queue_album(App *a, const Item *items, int count, int start,
                           int play)
{
    int i;
    if (!a || !items) return;
    if (count > PF_MUSIC_QUEUE) count = PF_MUSIC_QUEUE;
    for (i = 0; i < count; i++) a->music_queue[i] = items[i];
    a->music_queue_count = count;
    a->music_queue_index = start;
    if (play && count > 0) app_music_play_list(a, items, count, start);
    else if (count > 0) a->music_audio_state = 0;
}

void app_music_play_item(App *a, const Item *item)
{
    if (!a || !item) return;
    app_music_play_list(a, item, 1, 0);
}

void app_music_open_now(App *a)
{
    Page *p;
    if (!a || !app_music_active(a)) return;
    if (app_page(a) && app_page(a)->id == PAGE_NOW_PLAYING) return;
    p = app_push(a, PAGE_NOW_PLAYING, "Now playing");
    p->lyrics_open = 0;
    p->lyrics_scroll = 0;
    app_enter_page(a, p);
    if (a->music_lyrics_state == 0) app_music_load_lyrics(a);
}

void app_music_toggle(App *a)
{
    if (!a || !app_music_active(a)) return;
    if (a->music_audio_state == 1) return;
    if (a->music_audio_state == 3) {
        app_music_next(a, 0);
        return;
    }
    a->music_paused = !a->music_paused;
    port_audio_pause(a->music_paused);
    if (a->music_paused) {
        music_report_fill(a, 1, 0);
        a->music_report_at = port_now_ms() + 10000u;
    } else {
        music_report_start(a);
    }
}

void app_music_next(App *a, int user)
{
    int next;
    if (!a || a->music_queue_count <= 0) return;
    if (user && a->music_repeat == MUSIC_REPEAT_ONE) {
        /* A manual Next still advances; repeat one only loops at the end. */
    }
    next = a->music_queue_index + 1;
    if (next >= a->music_queue_count) {
        if (a->music_repeat == MUSIC_REPEAT_ALL) next = 0;
        else {
            a->music_audio_state = 3;
            music_report_stop(a, 0, 1);
            port_audio_stop();
            if (a->worker) nw_audio_release(a->worker);
            a->music_audio_state = 0;
            return;
        }
    }
    music_start_index(a, next, 0, user);
}

void app_music_prev(App *a)
{
    int prev;
    if (!a || a->music_queue_count <= 0) return;
    if (port_audio_position_ms() > 3000) {
        app_music_seek(a, -a->music_pos_ticks);
        return;
    }
    prev = a->music_queue_index - 1;
    if (prev < 0) prev = a->music_repeat == MUSIC_REPEAT_ALL
                           ? a->music_queue_count - 1 : 0;
    music_start_index(a, prev, 0, 1);
}

void app_music_seek(App *a, long long delta_ticks)
{
    const Item *it;
    long long target, base;
    int rel;
    if (!a || !app_music_active(a)) return;
    it = app_music_current(a);
    if (!it) return;
    target = a->music_pos_ticks + delta_ticks;
    if (target < 0) target = 0;
    if (it->runtime_ticks > 0 && target > it->runtime_ticks)
        target = it->runtime_ticks;
    base = a->music_base_ticks;
    if (target < base) {
        /* The downloaded rendition starts at base; restart it lower. */
        music_start_index(a, a->music_queue_index, target, 1);
        return;
    }
    rel = (int)((target - base) / 10000);
    port_audio_seek(rel);
    a->music_pos_ticks = target;
    music_report_fill(a, 1, 0);
    a->music_report_at = port_now_ms() + 10000u;
}

void app_music_toggle_shuffle(App *a)
{
    int i, cur = a->music_queue_index;
    a->music_shuffle = !a->music_shuffle;
    if (a->music_shuffle && a->music_queue_count > 1) {
        const Item *playing = app_music_current(a);
        for (i = a->music_queue_count - 1; i > 0; i--) {
            Item tmp;
            int j = (int)(port_random() % (uint32_t)(i + 1));
            tmp = a->music_queue[i];
            a->music_queue[i] = a->music_queue[j];
            a->music_queue[j] = tmp;
        }
        if (playing) {
            for (i = 0; i < a->music_queue_count; i++) {
                if (!strcmp(a->music_queue[i].id, playing->id)) {
                    a->music_queue_index = i;
                    break;
                }
            }
        }
        cur = a->music_queue_index;
        (void)cur;
    }
    app_toast(a, a->music_shuffle ? "Shuffle on" : "Shuffle off", 0);
}

void app_music_cycle_repeat(App *a)
{
    a->music_repeat = (a->music_repeat + 1) % 3;
    app_toast(a, a->music_repeat == MUSIC_REPEAT_OFF ? "Repeat off"
               : a->music_repeat == MUSIC_REPEAT_ALL ? "Repeat all"
                                                     : "Repeat one", 0);
}

void app_music_stop(App *a)
{
    if (!a) return;
    if (app_music_active(a) && a->report_active) music_report_stop(a, 0, 0);
    port_audio_stop();
    if (a->worker) nw_audio_release(a->worker);
    a->music_audio_state = 0;
    a->music_paused = 0;
    a->music_busy = 0;
    a->music_lyrics_state = 0;
    memset(&a->lyrics, 0, sizeof(a->lyrics));
}

void app_music_remove_queue(App *a, int index)
{
    int i;
    if (!a || index < 0 || index >= a->music_queue_count) return;
    if (index == a->music_queue_index) app_music_next(a, 1);
    if (a->music_queue_count <= 0) return;
    if (index == a->music_queue_index) index--;
    for (i = index; i + 1 < a->music_queue_count; i++)
        a->music_queue[i] = a->music_queue[i + 1];
    a->music_queue_count--;
    if (a->music_queue_index >= a->music_queue_count)
        a->music_queue_index = a->music_queue_count - 1;
}

void app_music_move_queue(App *a, int from, int dir)
{
    int to = from + dir;
    Item tmp;
    if (!a || from < 0 || from >= a->music_queue_count ||
        to < 0 || to >= a->music_queue_count)
        return;
    tmp = a->music_queue[from];
    a->music_queue[from] = a->music_queue[to];
    a->music_queue[to] = tmp;
    if (a->music_queue_index == from) a->music_queue_index = to;
    else if (a->music_queue_index == to) a->music_queue_index = from;
}

static void music_auto_next(App *a)
{
    const Item *it = app_music_current(a);
    int next;
    if (a->music_repeat == MUSIC_REPEAT_ONE && it) {
        music_start_index(a, a->music_queue_index, 0, 0);
        return;
    }
    next = a->music_queue_index + 1;
    if (next < a->music_queue_count) {
        music_start_index(a, next, 0, 0);
    } else if (a->music_repeat == MUSIC_REPEAT_ALL) {
        music_start_index(a, 0, 0, 0);
    } else {
        a->music_audio_state = 3;
        music_report_stop(a, 0, 1);
        port_audio_stop();
        if (a->worker) nw_audio_release(a->worker);
        a->music_audio_state = 0;
        app_toast(a, "Queue finished", 0);
    }
}

void app_music_tick(App *a)
{
    if (!a || a->music_audio_state != 2) return;
    a->music_pos_ticks = a->music_base_ticks +
                         (long long)port_audio_position_ms() * 10000LL;
    if (port_audio_failed()) {
        music_report_stop(a, 1, 0);
        a->music_audio_state = 4;
        app_toast(a, port_audio_error()[0] ? port_audio_error()
                                           : "Audio playback failed", 1);
        port_audio_stop();
        if (a->worker) nw_audio_release(a->worker);
        return;
    }
    if (port_audio_finished()) {
        music_auto_next(a);
        return;
    }
    if ((int32_t)(port_now_ms() - a->music_report_at) >= 0) {
        music_report_fill(a, 1, 0);
        a->music_report_at = port_now_ms() + 10000u;
    }
}

void app_music_load_lyrics(App *a)
{
    const Item *it = app_music_current(a);
    if (!a || !a->worker || !it) return;
    if (a->music_lyrics_state == LOADING) return;
    a->music_lyrics_state = LOADING;
    a->music_lyrics_req = app_next_req(a);
    nw_request_lyrics(a->worker, a->music_lyrics_req, it->id);
}

static void music_handle_audio(App *a, const NwAudioEvent *ev)
{
    if (!ev->ok) {
        a->music_audio_state = 4;
        a->music_busy = 0;
        app_toast(a, ev->err[0] ? ev->err : "Could not play this track", 1);
        return;
    }
    a->music_src = ev->src;
    a->music_pos_ticks = a->music_base_ticks;
    port_audio_set_duration_hint(a->music_duration_ms);
    if (port_audio_play_file(ev->data, ev->len, 0) != PF_OK) {
        a->music_audio_state = 4;
        app_toast(a, "Audio output is unavailable", 1);
        if (a->worker) nw_audio_release(a->worker);
        return;
    }
    a->music_chapter_count = ev->chapter_count;
    if (ev->chapter_count > 0)
        memcpy(a->music_chapters, ev->chapters,
               (size_t)ev->chapter_count * sizeof(Chapter));
    a->music_busy = 1;
    a->music_audio_state = 2;
    a->music_paused = 0;
    music_report_start(a);
    if (a->music_lyrics_state == 0) app_music_load_lyrics(a);
    pf_logf("music: playing %s (%u bytes)", a->music_item.name,
            (unsigned)ev->len);
}

void app_music_take(App *a)
{
    NwAudioEvent ae;
    NwLyricsEvent le;
    if (!a) return;
    while (a->worker && nw_take_audio(a->worker, &ae)) {
        if (ae.req != a->music_audio_req) continue;
        music_handle_audio(a, &ae);
    }
    while (a->worker && nw_take_lyrics(a->worker, &le)) {
        if (le.req != a->music_lyrics_req) continue;
        if (le.ok) {
            a->lyrics = le.lyrics;
            a->music_lyrics_state = LOADED;
            pf_logf("lyrics: %d lines%s", le.lyrics.count,
                    le.lyrics.timed ? " (timed)" : "");
        } else {
            a->music_lyrics_state = ERROR;
            memset(&a->lyrics, 0, sizeof(a->lyrics));
        }
    }
}

void app_music_instant_mix(App *a, const Item *seed, int shuffle)
{
    if (!a || !a->worker || !seed || !seed->id[0]) return;
    a->music_mix_req = app_next_req(a);
    a->music_mix_shuffle = shuffle;
    nw_set_config(a->worker, &a->cfg, 0);
    nw_request_music(a->worker, a->music_mix_req, seed->id, 1, "Audio", 0,
                     PF_MUSIC_TRACKS, PF_SORT_NAME, 3);
    app_toast(a, "Building instant mix...", 0);
}

void app_music_theme_start(App *a, const char *item_id)
{
    if (!a || !a->worker || !item_id || !item_id[0]) return;
    a->music_theme_state = LOADING;
    a->music_theme_req = app_next_req(a);
    nw_request_theme(a->worker, a->music_theme_req, item_id);
}

void app_music_take_theme(App *a)
{
    NwMusicEvent me;
    while (a->worker && nw_take_theme(a->worker, &me)) {
        if (me.req != a->music_theme_req) continue;
        a->music_theme_state = me.ok ? LOADED : ERROR;
        if (!me.ok) continue;
        a->music_theme = me.item;
        pf_logf("theme: ready %s", me.item.name);
    }
}

void app_music_play_theme(App *a)
{
    if (!a) return;
    if (a->music_theme_state != LOADED || !a->music_theme.id[0]) {
        app_toast(a, "No theme music for this item", 1);
        return;
    }
    pf_logf("theme: play %s", a->music_theme.name);
    app_music_play_item(a, &a->music_theme);
}

void app_music_playlist_action(App *a, int op, const char *playlist_id,
                               const char *name, const char *item_id,
                               const char *entry_id)
{
    if (!a || !a->worker) return;
    a->playlist_op = op;
    a->playlist_req = app_next_req(a);
    pf_strlcpy(a->playlist_id, playlist_id ? playlist_id : "",
               sizeof(a->playlist_id));
    pf_strlcpy(a->playlist_name, name ? name : "", sizeof(a->playlist_name));
    pf_strlcpy(a->playlist_item, item_id ? item_id : "", sizeof(a->playlist_item));
    pf_strlcpy(a->playlist_entry, entry_id ? entry_id : "",
               sizeof(a->playlist_entry));
    nw_set_config(a->worker, &a->cfg, 0);
    nw_request_playlist(a->worker, a->playlist_req, op, playlist_id, name,
                        item_id, entry_id);
}

void app_music_take_playlist(App *a)
{
    NwPlaylistEvent pe;
    Page *p = app_page(a);
    while (a->worker && nw_take_playlist(a->worker, &pe)) {
        if (pe.req != a->playlist_req &&
            !(p && p->id == PAGE_LIBRARY && pe.req == p->req))
            continue;
        if (!pe.ok) {
            app_toast(a, pe.err[0] ? pe.err : "Playlist request failed", 1);
            if (p && p->id == PAGE_LIBRARY) p->load = LOADED;
            continue;
        }
        switch (pe.op) {
        case NW_PLAYLIST_LIST:
        case NW_PLAYLIST_ITEMS:
            if (p && p->id == PAGE_LIBRARY && pe.req == p->req) {
                a->list = pe.list;
                a->list_state = LOADED;
                p->load = LOADED;
                p->start = pe.list.start;
                p->total = pe.list.total;
            }
            break;
        case NW_PLAYLIST_CREATE:
            app_toast(a, "Playlist created", 0);
            if (p && p->id == PAGE_LIBRARY) {
                p->load = LOAD_IDLE;
                app_load_list(a);
            }
            break;
        case NW_PLAYLIST_RENAME:
            app_toast(a, "Playlist renamed", 0);
            if (p && p->id == PAGE_LIBRARY) {
                p->load = LOAD_IDLE;
                app_load_list(a);
            }
            break;
        case NW_PLAYLIST_DELETE:
            app_toast(a, "Playlist deleted", 0);
            if (p && p->id == PAGE_LIBRARY) {
                p->playlist_id[0] = 0;
                p->load = LOAD_IDLE;
                app_load_list(a);
            }
            break;
        case NW_PLAYLIST_ADD:
            app_toast(a, "Added to playlist", 0);
            break;
        case NW_PLAYLIST_REMOVE:
            app_toast(a, "Removed from playlist", 0);
            if (p && p->id == PAGE_LIBRARY) {
                p->load = LOAD_IDLE;
                app_load_list(a);
            }
            break;
        default:
            break;
        }
    }
}

/* Compact bar above the footer on every browsing page (MUS-2/MUS-7). */
void app_music_draw_bar(App *a, const Theme *t)
{
    const Item *it;
    Page *p = app_page(a);
    char line[192];
    char time[32], total[32];
    int y = PORT_SCREEN_H - 24 - 19;
    int pct;
    int pos_ms;
    const char *state;

    if (!a || !app_music_active(a)) return;
    if (p && (p->id == PAGE_PLAYER || p->id == PAGE_NOW_PLAYING)) return;
    it = app_music_current(a);
    if (!it) return;
    pos_ms = (int)((a->music_pos_ticks - a->music_base_ticks) / 10000);
    if (pos_ms < 0) pos_ms = 0;
    pct = it->runtime_ticks > 0
        ? (int)(a->music_pos_ticks * 100 / it->runtime_ticks) : 0;
    if (pct > 100) pct = 100;
    state = a->music_audio_state == 1 ? "Loading"
          : a->music_paused ? "Paused"
          : a->music_audio_state == 4 ? "Error" : "Playing";
    snprintf(line, sizeof(line), "%s  %s  ·  %s", state, it->name,
             it->artist_name[0] ? it->artist_name : it->album_name);
    pf_format_ticks(time, sizeof(time), a->music_pos_ticks);
    pf_format_ticks(total, sizeof(total), it->runtime_ticks);
    port_rect_alpha(0, y, PORT_SCREEN_W, 19, t->panel, 235);
    port_rect(0, y, 3, 19, t->accent);
    text_draw_max(8, y + 2, line, 1, t->text, 330);
    snprintf(line, sizeof(line), "%s / %s", time, total);
    text_draw(PORT_SCREEN_W - text_width(line, 1) - 8, y + 2, line, 1,
              t->text_dim);
    ui_progress(t, 8, y + 16, PORT_SCREEN_W - 16, 2, pct);
    (void)pos_ms;
}
