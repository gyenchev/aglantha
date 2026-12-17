/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef MODEL_ITEM_H
#define MODEL_ITEM_H

#include "base/base.h"
#include "jelly/segments.h"

#define PF_ID_MAX 40
#define PF_NAME_MAX 128
#define PF_OVERVIEW_MAX 400
#define PF_TRACK_MAX 20
#define PF_HOME_ITEMS 16
#define PF_LIST_ITEMS 96
#define PF_SEASON_ITEMS 24
#define PF_EPISODE_ITEMS 64
/* One server page of global search results.  Paging uses L/R, so the buffer
 * stays as small as a screenful-and-a-bit instead of holding every hit. */
#define PF_SEARCH_ITEMS 16
#define PF_SEARCH_GROUPS 5
#define PF_SEARCH_TEXT_MAX 64
#define PF_MUSIC_ALBUMS 48
#define PF_MUSIC_TRACKS 128
#define PF_MUSIC_QUEUE 96
#define PF_LYRIC_MAX 128

typedef enum {
    PF_ITEM_UNKNOWN = 0,
    PF_ITEM_MOVIE,
    PF_ITEM_SERIES,
    PF_ITEM_SEASON,
    PF_ITEM_EPISODE,
    PF_ITEM_BOXSET,
    PF_ITEM_FOLDER,
    PF_ITEM_VIEW,
    PF_ITEM_VIDEO,
    PF_ITEM_ARTIST,
    PF_ITEM_ALBUM,
    PF_ITEM_AUDIO,
    PF_ITEM_PLAYLIST,
    PF_ITEM_OTHER
} PfItemType;

typedef enum {
    PF_COLL_NONE = 0,
    PF_COLL_MOVIES,
    PF_COLL_TVSHOWS,
    PF_COLL_MUSIC,
    PF_COLL_BOOKS,
    PF_COLL_PHOTOS,
    PF_COLL_LIVETV,
    PF_COLL_BOXSETS,
    PF_COLL_PLAYLISTS,
    PF_COLL_PODCASTS,
    PF_COLL_UNKNOWN
} PfCollectionType;

typedef struct Item {
    char id[PF_ID_MAX];
    char name[PF_NAME_MAX];
    char parent_id[PF_ID_MAX];
    char series_id[PF_ID_MAX];
    char season_id[PF_ID_MAX];
    char series_name[96];
    char album_id[PF_ID_MAX];
    char artist_id[PF_ID_MAX];
    char album_name[96];
    char artist_name[96];
    char playlist_item_id[PF_ID_MAX];
    char overview[PF_OVERVIEW_MAX];
    char official_rating[12];
    char image_id[PF_ID_MAX];
    char image_tag[24];
    char backdrop_id[PF_ID_MAX];
    char backdrop_tag[24];
    long long runtime_ticks;
    long long position_ticks;
    uint32_t  date_created;
    uint32_t  date_added;       /* DateLastMediaAdded when newer (series) */
    int  year;
    int  season_number;
    int  episode_number;
    int  track_number;
    int  disc_number;
    int  play_count;
    int  community_rating;      /* permille, 0..1000 */
    uint8_t type;               /* PfItemType */
    uint8_t collection;         /* PfCollectionType for views */
    uint8_t is_folder;
    uint8_t can_play;           /* video or audio media type */
    uint8_t played;
    uint8_t favorite;
} Item;

typedef struct Track {
    int  index;
    int  type;                  /* 0 audio, 1 subtitle */
    char language[12];
    char display[80];
    char codec[16];
    int  channels;
    int  is_default;
    int  is_external;
} Track;

typedef struct ItemDetail {
    Item item;
    char container[24];
    int  bitrate;
    int  width, height;
    int  default_audio_index;
    int  track_count;
    Track tracks[PF_TRACK_MAX];
    int  chapter_count;
    Chapter chapters[PF_CHAPTER_MAX];
} ItemDetail;

typedef struct HomeData {
    Item libraries[PF_HOME_ITEMS];
    int library_count;
    Item resume[PF_HOME_ITEMS];
    int resume_count;
    Item nextup[PF_HOME_ITEMS];
    int nextup_count;
    /* Latest items are partitioned by library in library order. */
    Item latest[PF_HOME_ITEMS];
    int latest_count;
    unsigned char latest_off[PF_HOME_ITEMS];
    unsigned char latest_n[PF_HOME_ITEMS];
} HomeData;

typedef struct ListData {
    Item items[PF_LIST_ITEMS];
    int count;
    int total;
    int start;
    int limit;
} ListData;

/* Search hits for the current query page.  Items are reordered into the
 * display groups (movies, shows, episodes, collections, videos) so the page
 * can draw one heading per non-empty group. */
typedef struct SearchData {
    Item items[PF_SEARCH_ITEMS];
    int count;
    int total;
    int start;
} SearchData;

void item_clear(Item *it);
void item_copy(Item *dst, const Item *src);
/* Jellyfin wire strings and the single per-type table in model/item.c. */
int  item_type_from_wire(const char *wire);
int  item_collection_from_wire(const char *wire);
const char *item_type_name(int type);
int  item_is_playable(const Item *it);
int  item_is_container(const Item *it);
int  item_is_audio(const Item *it);
/* "1. Song" / "2-3. Song" with the disc only when more than one. */
void item_track_label(const Item *it, char *buf, size_t cap);
/* 1 when a library listing includes this item type (Movie, Series, Episode,
 * Video, BoxSet); see app_open_library's default include filter. */
int  item_type_in_library(int type);
/* "S1 E2 · Series name" for episodes, empty otherwise. */
void item_subtitle(const Item *it, char *buf, size_t cap);
/* "2019 · PG-13 · 1h 52m · 7.8" */
void item_meta_line(const Item *it, char *buf, size_t cap);
void item_progress_label(const Item *it, char *buf, size_t cap);
int  item_progress_pct(const Item *it);
int  item_find(const Item *items, int count, const char *id);
int  item_is_empty(const Item *it);
/* Search grouping: -1 for a type the client cannot open, otherwise one of
 * the fixed group indexes (movies, shows, episodes, collections, videos).
 * Group headings are only drawn for groups that have hits. */
int  item_search_group(int type);
const char *item_search_group_name(int group);
int  item_search_group_count(void);
/* Stable reorder of a search page into group order, so hits of one kind sit
 * together without disturbing the server's order inside a group.  Returns the
 * number of supported hits; unsupported types are dropped. */
int  item_search_group_items(Item *items, int count);
/* Applies a partial mark update; a negative value leaves that field alone. */
void item_apply_mark(Item *it, int played, int favorite, long long position);

/* Track lookup over a MediaStreams list.  Positions index tracks[0..count),
 * while Track.index is the MediaStream index the server uses.  All helpers
 * return -1 when nothing matches. */
/* Position of the first text subtitle, else the first subtitle. */
int  track_first_subtitle(const Track *tracks, int count);
int  track_count_of(const Track *tracks, int count, int type);
/* Position of the n-th (0-based) track of `type`. */
int  track_nth(const Track *tracks, int count, int type, int n);
/* Position of `pos` among the tracks of `type`, -1 when it is not one. */
int  track_position(const Track *tracks, int count, int type, int pos);
/* ItemDetail wrappers; `type` is 0 audio, 1 subtitle. */
int  item_track_first(const ItemDetail *d, int type);
int  item_track_by_language(const ItemDetail *d, int type, const char *lang);
/* MediaStream Index for a language match, -1 when there is none. */
int  item_track_media_index(const ItemDetail *d, int type, const char *lang);

int  detail_audio_index(const ItemDetail *d, const char *lang);
int  detail_sub_index(const ItemDetail *d, const char *lang);
/* 1 when the subtitle track carries text (ASS/SRT/VTT), 0 for bitmap subs. */
int  track_is_text_subtitle(const Track *t);
/* MediaStream index for local rendering: the preferred language, or the first
 * text subtitle when `lang` is empty.  -1 for off / no track. */
int  detail_sub_stream_index(const ItemDetail *d, const char *lang,
                             int *is_text);
void detail_track_label(const ItemDetail *d, int track_type, int index, char *buf, size_t cap);
/* Formats a track from any MediaStreams list (player OSD, no ItemDetail). */
void track_label(const Track *t, int track_type, char *buf, size_t cap);
void detail_cycle_audio(const ItemDetail *d, int *index, int dir);
void detail_cycle_sub(const ItemDetail *d, int *index, int dir);

#endif
