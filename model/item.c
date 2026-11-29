/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <strings.h>
#include "model/item.h"

void item_clear(Item *it)
{
    if (it) memset(it, 0, sizeof(*it));
}

void item_copy(Item *dst, const Item *src)
{
    if (dst && src) *dst = *src;
}

const char *item_type_name(int type)
{
    switch (type) {
    case PF_ITEM_MOVIE:   return "Movie";
    case PF_ITEM_SERIES:  return "Series";
    case PF_ITEM_SEASON:  return "Season";
    case PF_ITEM_EPISODE: return "Episode";
    case PF_ITEM_BOXSET:  return "Collection";
    case PF_ITEM_FOLDER:  return "Folder";
    case PF_ITEM_VIEW:    return "Library";
    case PF_ITEM_VIDEO:   return "Video";
    default:              return "Item";
    }
}

int item_is_playable(const Item *it)
{
    if (!it) return 0;
    return it->type == PF_ITEM_MOVIE || it->type == PF_ITEM_EPISODE ||
           it->type == PF_ITEM_VIDEO;
}

int item_is_container(const Item *it)
{
    if (!it) return 0;
    return it->type == PF_ITEM_SERIES || it->type == PF_ITEM_SEASON ||
           it->type == PF_ITEM_BOXSET || it->type == PF_ITEM_FOLDER;
}

void item_subtitle(const Item *it, char *buf, size_t cap)
{
    if (!buf || cap == 0) return;
    buf[0] = 0;
    if (!it) return;
    if (it->type == PF_ITEM_EPISODE) {
        if (it->series_name[0] && it->season_number >= 0 && it->episode_number > 0)
            snprintf(buf, cap, "S%d E%d  %s", it->season_number, it->episode_number,
                     it->series_name);
        else if (it->series_name[0])
            snprintf(buf, cap, "%s", it->series_name);
        else
            snprintf(buf, cap, "Season %d, Episode %d", it->season_number,
                     it->episode_number);
    } else if (it->type == PF_ITEM_SEASON && it->series_name[0]) {
        snprintf(buf, cap, "%s", it->series_name);
    }
}

void item_meta_line(const Item *it, char *buf, size_t cap)
{
    char runtime[32];
    char rating[16];
    size_t n = 0;
    if (!buf || cap == 0) return;
    buf[0] = 0;
    if (!it) return;
    if (it->year > 0)
        n += (size_t)snprintf(buf + n, cap - n, "%d", it->year);
    if (it->official_rating[0]) {
        n += (size_t)snprintf(buf + n, cap - n, "%s%s", n ? "  ·  " : "",
                              it->official_rating);
    }
    if (it->runtime_ticks > 0) {
        pf_format_ticks(runtime, sizeof(runtime), it->runtime_ticks);
        n += (size_t)snprintf(buf + n, cap - n, "%s%s", n ? "  ·  " : "", runtime);
    }
    if (it->community_rating > 0) {
        snprintf(rating, sizeof(rating), "%d.%d", it->community_rating / 100,
                 (it->community_rating % 100) / 10);
        snprintf(buf + n, cap - n, "%s%s", n ? "  ·  " : "", rating);
    }
}

void item_progress_label(const Item *it, char *buf, size_t cap)
{
    char total[32], pos[32];
    if (!buf || cap == 0) return;
    buf[0] = 0;
    if (!it || it->position_ticks <= 0) return;
    pf_format_ticks(pos, sizeof(pos), it->position_ticks);
    if (it->runtime_ticks > 0) {
        pf_format_ticks(total, sizeof(total), it->runtime_ticks);
        snprintf(buf, cap, "%s of %s", pos, total);
    } else {
        snprintf(buf, cap, "%s watched", pos);
    }
}

int item_progress_pct(const Item *it)
{
    if (!it || it->position_ticks <= 0 || it->runtime_ticks <= 0) return 0;
    return (int)((it->position_ticks * 100) / it->runtime_ticks);
}

int item_find(const Item *items, int count, const char *id)
{
    int i;
    if (!items || !id) return -1;
    for (i = 0; i < count; i++)
        if (!strcmp(items[i].id, id)) return i;
    return -1;
}

int item_is_empty(const Item *it)
{
    return !it || !it->id[0];
}

static int track_matches(const Track *t, const char *lang)
{
    if (!lang || !lang[0]) return 0;
    return !strcasecmp(t->language, lang);
}

int detail_audio_index(const ItemDetail *d, const char *lang)
{
    int i, first = -1;
    if (!d) return -1;
    for (i = 0; i < d->track_count; i++) {
        if (d->tracks[i].type != 0) continue;
        if (first < 0) first = i;
        if (track_matches(&d->tracks[i], lang)) return i;
    }
    return first;
}

int detail_sub_index(const ItemDetail *d, const char *lang)
{
    int i, first = -1;
    if (!d || !lang || !lang[0] || !strcasecmp(lang, "off")) return -1;
    for (i = 0; i < d->track_count; i++) {
        if (d->tracks[i].type != 1) continue;
        if (first < 0) first = i;
        if (track_matches(&d->tracks[i], lang)) return i;
    }
    return first;
}

int track_is_text_subtitle(const Track *t)
{
    static const char * const image_codecs[] = {
        "pgs", "pgssub", "hdmv_pgs_subtitle", "dvdsub", "dvd_subtitle",
        "dvbsub", "dvb_subtitle", "vobsub", "xsub"
    };
    int i;
    if (!t) return 0;
    for (i = 0; i < (int)PF_ARRAY_LEN(image_codecs); i++)
        if (!strcasecmp(t->codec, image_codecs[i])) return 0;
    return 1;
}

int detail_sub_stream_index(const ItemDetail *d, const char *lang, int *is_text)
{
    int i, first_text = -1, first_any = -1;
    if (is_text) *is_text = 0;
    if (!d || !lang || !strcasecmp(lang, "off")) return -1;
    for (i = 0; i < d->track_count; i++) {
        const Track *t = &d->tracks[i];
        int text;
        if (t->type != 1) continue;
        text = track_is_text_subtitle(t);
        if (text && first_text < 0) first_text = t->index;
        if (first_any < 0) first_any = t->index;
        if (lang[0] && track_matches(t, lang)) {
            if (is_text) *is_text = text;
            return t->index;
        }
    }
    if (lang[0]) return -1;
    if (first_text >= 0) {
        if (is_text) *is_text = 1;
        return first_text;
    }
    if (first_any >= 0) {
        if (is_text) *is_text = 0;
        return first_any;
    }
    return -1;
}

void track_label(const Track *t, int track_type, char *buf, size_t cap)
{
    char lang[16];
    if (!buf || cap == 0) return;
    if (!t) {
        pf_strlcpy(buf, track_type == 0 ? "Default" : "Off", cap);
        return;
    }
    if (t->language[0]) {
        snprintf(lang, sizeof(lang), "%s", t->language);
        pf_ascii_lower(lang);
        snprintf(buf, cap, "%s%s%s", lang,
                 t->channels > 0 ? " · " : "",
                 t->channels > 0 ? (t->channels == 1 ? "mono" : "stereo") : "");
    } else {
        snprintf(buf, cap, "%s%s%s", t->display[0] ? t->display : "Track",
                 t->codec[0] ? " · " : "", t->codec);
    }
}

void detail_track_label(const ItemDetail *d, int track_type, int index, char *buf, size_t cap)
{
    if (!buf || cap == 0) return;
    if (index < 0 || !d || index >= d->track_count || d->tracks[index].type != track_type) {
        if (track_type == 0) pf_strlcpy(buf, "Default", cap);
        else pf_strlcpy(buf, "Off", cap);
        return;
    }
    track_label(&d->tracks[index], track_type, buf, cap);
}

void detail_cycle_audio(const ItemDetail *d, int *index, int dir)
{
    int count = 0, positions[PF_TRACK_MAX], i;
    int cur = -1, pos = 0;
    if (!d || !index) return;
    for (i = 0; i < d->track_count; i++) {
        if (d->tracks[i].type != 0) continue;
        if (i == *index) cur = count;
        positions[count++] = i;
    }
    if (count == 0) return;
    if (cur < 0) cur = 0;
    else cur = (cur + dir + count) % count;
    (void)pos;
    *index = positions[cur];
}

void detail_cycle_sub(const ItemDetail *d, int *index, int dir)
{
    /* -1 means off and participates in the cycle. */
    int count = 1, positions[PF_TRACK_MAX], i;
    int cur = 0, pos = 0;
    if (!d || !index) return;
    positions[0] = -1;
    for (i = 0; i < d->track_count; i++) {
        if (d->tracks[i].type != 1) continue;
        if (i == *index) cur = count;
        positions[count++] = i;
    }
    if (count == 1) { *index = -1; return; }
    cur = (cur + dir + count) % count;
    (void)pos;
    *index = positions[cur];
}
