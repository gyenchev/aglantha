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

/* One table for every item type: the Jellyfin `Type` wire strings, the label
 * shown in the UI, and the predicates that used to be scattered switches. */
typedef struct {
    int type;
    const char *wire;
    const char *wire_alt;
    const char *display;
    unsigned in_library : 1;
    unsigned playable : 1;
    unsigned container : 1;
} ItemTypeInfo;

static const ItemTypeInfo item_types[] = {
    { PF_ITEM_UNKNOWN, NULL,            NULL,              "Item",       0, 0, 0 },
    { PF_ITEM_MOVIE,   "Movie",         NULL,              "Movie",      1, 1, 0 },
    { PF_ITEM_SERIES,  "Series",        NULL,              "Series",     1, 0, 1 },
    { PF_ITEM_SEASON,  "Season",        NULL,              "Season",     0, 0, 1 },
    { PF_ITEM_EPISODE, "Episode",       NULL,              "Episode",    1, 1, 0 },
    { PF_ITEM_BOXSET,  "BoxSet",        NULL,              "Collection", 1, 0, 1 },
    { PF_ITEM_FOLDER,  "Folder",        "CollectionFolder", "Folder",    0, 0, 1 },
    { PF_ITEM_VIEW,    "UserView",      NULL,              "Library",    0, 0, 0 },
    { PF_ITEM_VIDEO,   "Video",         "MusicVideo",      "Video",      1, 1, 0 },
    { PF_ITEM_ARTIST,  "MusicArtist",   "Artist",          "Artist",     1, 0, 1 },
    { PF_ITEM_ALBUM,   "MusicAlbum",    "Album",           "Album",      1, 0, 1 },
    { PF_ITEM_AUDIO,   "Audio",         "MusicTrack",      "Track",      1, 1, 0 },
    { PF_ITEM_AUDIO,   "AudioBook",     "PodcastEpisode",  "Track",      1, 1, 0 },
    { PF_ITEM_PLAYLIST,"Playlist",      NULL,              "Playlist",   0, 0, 1 },
    { PF_ITEM_OTHER,   "TvChannel",     "LiveTvProgram",   "Item",       0, 0, 0 }
};

/* Jellyfin CollectionType strings; the browse support rules stay in
 * jelly/api.c, which also falls back to the view name. */
typedef struct {
    int type;
    const char *wire;
} ItemCollectionInfo;

static const ItemCollectionInfo item_collections[] = {
    { PF_COLL_MOVIES,    "movies" },
    { PF_COLL_TVSHOWS,   "tvshows" },
    { PF_COLL_MUSIC,     "music" },
    { PF_COLL_BOOKS,     "books" },
    { PF_COLL_PHOTOS,    "photos" },
    { PF_COLL_LIVETV,    "livetv" },
    { PF_COLL_BOXSETS,   "boxsets" },
    { PF_COLL_PLAYLISTS, "playlists" },
    { PF_COLL_PODCASTS,  "podcasts" }
};

static const ItemTypeInfo *item_type_info(int type)
{
    int i;
    for (i = 0; i < (int)PF_ARRAY_LEN(item_types); i++)
        if (item_types[i].type == type) return &item_types[i];
    return NULL;
}

int item_type_from_wire(const char *wire)
{
    int i;
    if (!wire) return PF_ITEM_UNKNOWN;
    for (i = 0; i < (int)PF_ARRAY_LEN(item_types); i++) {
        const ItemTypeInfo *ti = &item_types[i];
        if ((ti->wire && !strcasecmp(wire, ti->wire)) ||
            (ti->wire_alt && !strcasecmp(wire, ti->wire_alt)))
            return ti->type;
    }
    return PF_ITEM_OTHER;
}

int item_collection_from_wire(const char *wire)
{
    int i;
    if (!wire || !wire[0]) return PF_COLL_NONE;
    for (i = 0; i < (int)PF_ARRAY_LEN(item_collections); i++)
        if (!strcasecmp(wire, item_collections[i].wire))
            return item_collections[i].type;
    return PF_COLL_UNKNOWN;
}

const char *item_type_name(int type)
{
    const ItemTypeInfo *ti = item_type_info(type);
    return ti ? ti->display : "Item";
}

int item_is_playable(const Item *it)
{
    const ItemTypeInfo *ti;
    if (!it) return 0;
    ti = item_type_info(it->type);
    return ti && ti->playable;
}

int item_is_container(const Item *it)
{
    const ItemTypeInfo *ti;
    if (!it) return 0;
    ti = item_type_info(it->type);
    return ti && ti->container;
}

int item_type_in_library(int type)
{
    const ItemTypeInfo *ti = item_type_info(type);
    return ti && ti->in_library;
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
    } else if (it->type == PF_ITEM_AUDIO) {
        if (it->artist_name[0] && it->album_name[0])
            snprintf(buf, cap, "%s  ·  %s", it->artist_name, it->album_name);
        else if (it->artist_name[0])
            snprintf(buf, cap, "%s", it->artist_name);
        else if (it->album_name[0])
            snprintf(buf, cap, "%s", it->album_name);
    } else if (it->type == PF_ITEM_ALBUM) {
        if (it->artist_name[0]) snprintf(buf, cap, "%s", it->artist_name);
    } else if (it->type == PF_ITEM_ARTIST && it->play_count > 0) {
        snprintf(buf, cap, "%d plays", it->play_count);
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

void item_apply_mark(Item *it, int played, int favorite, long long position)
{
    if (!it) return;
    if (played >= 0) it->played = (uint8_t)played;
    if (favorite >= 0) it->favorite = (uint8_t)favorite;
    if (position >= 0) it->position_ticks = position;
}

static int track_matches(const Track *t, const char *lang)
{
    if (!lang || !lang[0]) return 0;
    return !strcasecmp(t->language, lang);
}

static int track_first(const Track *tracks, int count, int type)
{
    int i;
    if (!tracks) return -1;
    for (i = 0; i < count; i++)
        if (tracks[i].type == type) return i;
    return -1;
}

static int track_by_language(const Track *tracks, int count, int type, const char *lang)
{
    int i;
    if (!tracks || !lang || !lang[0]) return -1;
    for (i = 0; i < count; i++)
        if (tracks[i].type == type && track_matches(&tracks[i], lang)) return i;
    return -1;
}

int track_first_subtitle(const Track *tracks, int count)
{
    int i, first = -1;
    if (!tracks) return -1;
    for (i = 0; i < count; i++) {
        if (tracks[i].type != 1) continue;
        if (first < 0) first = i;
        if (track_is_text_subtitle(&tracks[i])) return i;
    }
    return first;
}

int track_count_of(const Track *tracks, int count, int type)
{
    int i, n = 0;
    if (!tracks) return 0;
    for (i = 0; i < count; i++)
        if (tracks[i].type == type) n++;
    return n;
}

int track_nth(const Track *tracks, int count, int type, int n)
{
    int i;
    if (!tracks || n < 0) return -1;
    for (i = 0; i < count; i++) {
        if (tracks[i].type != type) continue;
        if (n-- == 0) return i;
    }
    return -1;
}

int track_position(const Track *tracks, int count, int type, int pos)
{
    int i, n = 0;
    if (!tracks) return -1;
    for (i = 0; i < count; i++) {
        if (tracks[i].type != type) continue;
        if (i == pos) return n;
        n++;
    }
    return -1;
}

int item_track_first(const ItemDetail *d, int type)
{
    return d ? track_first(d->tracks, d->track_count, type) : -1;
}

int item_track_by_language(const ItemDetail *d, int type, const char *lang)
{
    return d ? track_by_language(d->tracks, d->track_count, type, lang) : -1;
}

int item_track_media_index(const ItemDetail *d, int type, const char *lang)
{
    int pos = item_track_by_language(d, type, lang);
    return pos < 0 ? -1 : d->tracks[pos].index;
}

int detail_audio_index(const ItemDetail *d, const char *lang)
{
    int pos, i;
    if (!d) return -1;
    pos = item_track_by_language(d, 0, lang);
    if (pos < 0 && d->default_audio_index >= 0) {
        for (i = 0; i < d->track_count; i++)
            if (d->tracks[i].type == 0 &&
                d->tracks[i].index == d->default_audio_index) {
                pos = i;
                break;
            }
    }
    return pos >= 0 ? pos : item_track_first(d, 0);
}

int detail_sub_index(const ItemDetail *d, const char *lang)
{
    int pos;
    if (!d || !lang || !lang[0] || !strcasecmp(lang, "off")) return -1;
    pos = item_track_by_language(d, 1, lang);
    return pos >= 0 ? pos : item_track_first(d, 1);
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
    int pos;
    if (is_text) *is_text = 0;
    if (!d || !lang || !strcasecmp(lang, "off")) return -1;
    if (lang[0]) {
        pos = item_track_by_language(d, 1, lang);
        if (pos < 0) return -1;
    } else {
        pos = track_first_subtitle(d->tracks, d->track_count);
        if (pos < 0) return -1;
    }
    if (is_text) *is_text = track_is_text_subtitle(&d->tracks[pos]);
    return d->tracks[pos].index;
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

int item_is_audio(const Item *it)
{
    return it && (it->type == PF_ITEM_AUDIO ||
                  it->type == PF_ITEM_ALBUM ||
                  it->type == PF_ITEM_ARTIST);
}

/* "1. Song" / "2-3. Song" with the disc only when the album has more than
 * one.  The caller decides whether to include the artist. */
void item_track_label(const Item *it, char *buf, size_t cap)
{
    if (!buf || cap == 0) return;
    buf[0] = 0;
    if (!it) return;
    if (it->disc_number > 1 && it->track_number > 0)
        snprintf(buf, cap, "%d-%02d  %s", it->disc_number, it->track_number,
                 it->name);
    else if (it->track_number > 0)
        snprintf(buf, cap, "%02d  %s", it->track_number, it->name);
    else
        pf_strlcpy(buf, it->name, cap);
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

/* ------------------------------------------------------------- search groups */
/* Only types the rest of the client can open get a group.  Anything else
 * (audio, books, live TV, ...) is skipped, so it can never leave an empty
 * heading on the search screen. */
static const char *const search_group_names[PF_SEARCH_GROUPS] = {
    "Movies", "Shows", "Episodes", "Collections", "Videos"
};

int item_search_group(int type)
{
    switch (type) {
    case PF_ITEM_MOVIE:   return 0;
    case PF_ITEM_SERIES:
    case PF_ITEM_SEASON:  return 1;
    case PF_ITEM_EPISODE: return 2;
    case PF_ITEM_BOXSET:  return 3;
    case PF_ITEM_VIDEO:   return 4;
    default:              return -1;
    }
}

const char *item_search_group_name(int group)
{
    if (group < 0 || group >= PF_SEARCH_GROUPS) return "";
    return search_group_names[group];
}

int item_search_group_count(void)
{
    return PF_SEARCH_GROUPS;
}

int item_search_group_items(Item *items, int count)
{
    Item tmp[PF_SEARCH_ITEMS];
    int n = 0, group;
    if (!items || count <= 0) return 0;
    if (count > PF_SEARCH_ITEMS) count = PF_SEARCH_ITEMS;
    for (group = 0; group < PF_SEARCH_GROUPS; group++) {
        int i;
        for (i = 0; i < count; i++) {
            if (item_search_group(items[i].type) != group) continue;
            tmp[n++] = items[i];
        }
    }
    for (group = 0; group < n; group++) items[group] = tmp[group];
    return n;
}
