/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef MODEL_ITEM_H
#define MODEL_ITEM_H

#include "base/base.h"

#define PF_ID_MAX 40
#define PF_NAME_MAX 128
#define PF_OVERVIEW_MAX 400
#define PF_TRACK_MAX 20
#define PF_HOME_ITEMS 16
#define PF_LIST_ITEMS 96
#define PF_SEASON_ITEMS 24
#define PF_EPISODE_ITEMS 64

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
    PF_COLL_UNKNOWN
} PfCollectionType;

typedef struct Item {
    char id[PF_ID_MAX];
    char name[PF_NAME_MAX];
    char parent_id[PF_ID_MAX];
    char series_id[PF_ID_MAX];
    char season_id[PF_ID_MAX];
    char series_name[96];
    char overview[PF_OVERVIEW_MAX];
    char official_rating[12];
    char image_id[PF_ID_MAX];
    char image_tag[24];
    char backdrop_id[PF_ID_MAX];
    char backdrop_tag[24];
    long long runtime_ticks;
    long long position_ticks;
    uint32_t  date_created;
    int  year;
    int  season_number;
    int  episode_number;
    int  community_rating;      /* permille, 0..1000 */
    uint8_t type;               /* PfItemType */
    uint8_t collection;         /* PfCollectionType for views */
    uint8_t is_folder;
    uint8_t can_play;           /* video media type */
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
    int  track_count;
    Track tracks[PF_TRACK_MAX];
} ItemDetail;

typedef struct HomeData {
    Item libraries[PF_HOME_ITEMS];
    int library_count;
    Item resume[PF_HOME_ITEMS];
    int resume_count;
    Item nextup[PF_HOME_ITEMS];
    int nextup_count;
    Item latest[PF_HOME_ITEMS];
    int latest_count;
} HomeData;

typedef struct ListData {
    Item items[PF_LIST_ITEMS];
    int count;
    int total;
    int start;
    int limit;
} ListData;

void item_clear(Item *it);
void item_copy(Item *dst, const Item *src);
const char *item_type_name(int type);
int  item_is_playable(const Item *it);
int  item_is_container(const Item *it);
/* "S1 E2 · Series name" for episodes, empty otherwise. */
void item_subtitle(const Item *it, char *buf, size_t cap);
/* "2019 · PG-13 · 1h 52m · 7.8" */
void item_meta_line(const Item *it, char *buf, size_t cap);
void item_progress_label(const Item *it, char *buf, size_t cap);
int  item_progress_pct(const Item *it);
int  item_find(const Item *items, int count, const char *id);
int  item_is_empty(const Item *it);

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
