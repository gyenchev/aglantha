/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <strings.h>
#include "jelly/parse.h"

#include <stdlib.h>

static int type_from_string(const char *s)
{
    if (!s) return PF_ITEM_UNKNOWN;
    if (!strcasecmp(s, "Movie")) return PF_ITEM_MOVIE;
    if (!strcasecmp(s, "Series")) return PF_ITEM_SERIES;
    if (!strcasecmp(s, "Season")) return PF_ITEM_SEASON;
    if (!strcasecmp(s, "Episode")) return PF_ITEM_EPISODE;
    if (!strcasecmp(s, "BoxSet")) return PF_ITEM_BOXSET;
    if (!strcasecmp(s, "Folder") || !strcasecmp(s, "CollectionFolder")) return PF_ITEM_FOLDER;
    if (!strcasecmp(s, "UserView")) return PF_ITEM_VIEW;
    if (!strcasecmp(s, "Video") || !strcasecmp(s, "MusicVideo")) return PF_ITEM_VIDEO;
    if (!strcasecmp(s, "TvChannel") || !strcasecmp(s, "LiveTvProgram")) return PF_ITEM_OTHER;
    return PF_ITEM_OTHER;
}

static int collection_from_string(const char *s)
{
    if (!s || !s[0]) return PF_COLL_NONE;
    if (!strcasecmp(s, "movies")) return PF_COLL_MOVIES;
    if (!strcasecmp(s, "tvshows")) return PF_COLL_TVSHOWS;
    if (!strcasecmp(s, "music")) return PF_COLL_MUSIC;
    if (!strcasecmp(s, "books")) return PF_COLL_BOOKS;
    if (!strcasecmp(s, "photos")) return PF_COLL_PHOTOS;
    if (!strcasecmp(s, "livetv")) return PF_COLL_LIVETV;
    if (!strcasecmp(s, "boxsets")) return PF_COLL_BOXSETS;
    if (!strcasecmp(s, "playlists")) return PF_COLL_PLAYLISTS;
    return PF_COLL_UNKNOWN;
}

uint32_t jelly_iso_to_unix(const char *iso)
{
    int y = 0, mo = 1, d = 1, h = 0, mi = 0, se = 0;
    int64_t days, era, yoe, doy, doe;
    if (!iso) return 0;
    if (sscanf(iso, "%4d-%2d-%2dT%2d:%2d:%2d", &y, &mo, &d, &h, &mi, &se) < 3)
        return 0;
    if (mo < 1 || mo > 12 || d < 1 || d > 31) return 0;
    /* days from civil (valid for Gregorian dates) */
    y -= mo <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    days = era * 146097 + doe - 719468;
    if (days < 0) return 0;
    return (uint32_t)(days * 86400 + h * 3600 + mi * 60 + se);
}

static void copy_id(char *dst, size_t cap, const PfJson *obj, const char *key)
{
    const char *v = pf_json_str(pf_json_get(obj, key), NULL);
    if (v) pf_strlcpy(dst, v, cap);
}

static void image_tag_from(const PfJson *node, const char *key, char *dst, size_t cap)
{
    const PfJson *tags = pf_json_get(node, key);
    const char *v = pf_json_str(pf_json_get(tags, "Primary"), NULL);
    if (v) pf_strlcpy(dst, v, cap);
}

void jelly_parse_item(const PfJson *node, Item *out)
{
    const PfJson *ud;
    const char *s;
    if (!out) return;
    item_clear(out);
    if (!node) return;
    copy_id(out->id, sizeof(out->id), node, "Id");
    s = pf_json_str(pf_json_get(node, "Name"), "");
    pf_strlcpy(out->name, s, sizeof(out->name));
    pf_sanitize(out->name);
    copy_id(out->parent_id, sizeof(out->parent_id), node, "ParentId");
    copy_id(out->series_id, sizeof(out->series_id), node, "SeriesId");
    copy_id(out->season_id, sizeof(out->season_id), node, "SeasonId");
    s = pf_json_str(pf_json_get(node, "SeriesName"), "");
    pf_strlcpy(out->series_name, s, sizeof(out->series_name));
    pf_sanitize(out->series_name);
    s = pf_json_str(pf_json_get(node, "Overview"), "");
    pf_strlcpy(out->overview, s, sizeof(out->overview));
    pf_sanitize(out->overview);
    s = pf_json_str(pf_json_get(node, "OfficialRating"), "");
    pf_strlcpy(out->official_rating, s, sizeof(out->official_rating));
    out->runtime_ticks = pf_json_int(pf_json_get(node, "RunTimeTicks"), 0);
    out->year = (int)pf_json_int(pf_json_get(node, "ProductionYear"), 0);
    out->season_number = (int)pf_json_int(pf_json_get(node, "ParentIndexNumber"), -1);
    out->episode_number = (int)pf_json_int(pf_json_get(node, "IndexNumber"), 0);
    out->community_rating = (int)(pf_json_double(pf_json_get(node, "CommunityRating"), 0.0) * 100.0);
    out->date_created = jelly_iso_to_unix(pf_json_str(pf_json_get(node, "DateCreated"), ""));
    out->type = (uint8_t)type_from_string(pf_json_str(pf_json_get(node, "Type"), ""));
    out->collection = (uint8_t)collection_from_string(pf_json_str(
        pf_json_get(node, "CollectionType"), ""));
    out->is_folder = (uint8_t)pf_json_bool(pf_json_get(node, "IsFolder"), 0);
    out->can_play = pf_streq_ci(pf_json_str(pf_json_get(node, "MediaType"), ""), "Video");

    image_tag_from(node, "ImageTags", out->image_tag, sizeof(out->image_tag));
    pf_strlcpy(out->image_id, out->id, sizeof(out->image_id));

    {
        const PfJson *backdrops = pf_json_get(node, "BackdropImageTags");
        const char *tag = pf_json_str(pf_json_at(backdrops, 0), NULL);
        if (tag) {
            pf_strlcpy(out->backdrop_tag, tag, sizeof(out->backdrop_tag));
            pf_strlcpy(out->backdrop_id, out->id, sizeof(out->backdrop_id));
        }
    }
    /* Posters are portrait; use the series poster for episodes so rails and
     * the detail page are not filled with letterboxed 16:9 stills. */
    if (out->type == PF_ITEM_EPISODE) {
        const char *stag = pf_json_str(pf_json_get(node, "SeriesPrimaryImageTag"), NULL);
        if (stag && out->series_id[0]) {
            pf_strlcpy(out->image_tag, stag, sizeof(out->image_tag));
            pf_strlcpy(out->image_id, out->series_id, sizeof(out->image_id));
        }
    } else if (!out->image_tag[0]) {
        const char *stag = pf_json_str(pf_json_get(node, "SeriesPrimaryImageTag"), NULL);
        if (stag && out->series_id[0]) {
            pf_strlcpy(out->image_tag, stag, sizeof(out->image_tag));
            pf_strlcpy(out->image_id, out->series_id, sizeof(out->image_id));
        }
    }
    if (!out->backdrop_tag[0]) {
        const char *bid = pf_json_str(pf_json_get(node, "ParentBackdropItemId"), NULL);
        const PfJson *btags = pf_json_get(node, "ParentBackdropImageTags");
        const char *btag = pf_json_str(pf_json_at(btags, 0), NULL);
        if (bid && btag) {
            pf_strlcpy(out->backdrop_id, bid, sizeof(out->backdrop_id));
            pf_strlcpy(out->backdrop_tag, btag, sizeof(out->backdrop_tag));
        }
    }
    if (!out->backdrop_tag[0] && out->series_id[0] && out->type == PF_ITEM_EPISODE) {
        /* Fall back to the series poster as a backdrop source if needed. */
        const char *stag = pf_json_str(pf_json_get(node, "SeriesPrimaryImageTag"), NULL);
        if (stag) {
            pf_strlcpy(out->backdrop_id, out->series_id, sizeof(out->backdrop_id));
            pf_strlcpy(out->backdrop_tag, stag, sizeof(out->backdrop_tag));
        }
    }

    ud = pf_json_get(node, "UserData");
    if (ud) {
        out->played = (uint8_t)pf_json_bool(pf_json_get(ud, "Played"), 0);
        out->favorite = (uint8_t)pf_json_bool(pf_json_get(ud, "IsFavorite"), 0);
        out->position_ticks = pf_json_int(pf_json_get(ud, "PlaybackPositionTicks"), 0);
    }
    if (out->season_number < 0) out->season_number = 0;
}

void jelly_parse_items(const PfJson *root, Item *dst, int cap, int *count, int *total)
{
    const PfJson *arr;
    int n = 0, i;
    if (count) *count = 0;
    if (total) *total = 0;
    if (!root || !dst) return;
    if (root->type == PF_JSON_ARRAY) {
        arr = root;
        if (total) *total = pf_json_count(root);
    } else {
        arr = pf_json_get(root, "Items");
        if (total) *total = (int)pf_json_int(pf_json_get(root, "TotalRecordCount"),
                                             pf_json_count(arr));
    }
    for (i = 0; i < pf_json_count(arr) && n < cap; i++) {
        const PfJson *node = pf_json_at(arr, i);
        if (!node) continue;
        jelly_parse_item(node, &dst[n]);
        if (!dst[n].id[0]) continue;
        n++;
    }
    if (count) *count = n;
}

int jelly_parse_tracks(const PfJson *streams, Track *tracks, int cap)
{
    int i, count = 0;
    if (!tracks || cap <= 0) return 0;
    for (i = 0; i < pf_json_count(streams); i++) {
        const PfJson *st = pf_json_at(streams, i);
        const char *type = pf_json_str(pf_json_get(st, "Type"), "");
        Track *t;
        if (!type) continue;
        if (strcasecmp(type, "Audio") && strcasecmp(type, "Subtitle")) continue;
        if (count >= cap) continue;
        t = &tracks[count];
        memset(t, 0, sizeof(*t));
        t->type = strcasecmp(type, "Audio") ? 1 : 0;
        t->index = (int)pf_json_int(pf_json_get(st, "Index"), count);
        pf_strlcpy(t->language, pf_json_str(pf_json_get(st, "Language"), ""),
                   sizeof(t->language));
        pf_strlcpy(t->display, pf_json_str(pf_json_get(st, "DisplayTitle"),
                                           pf_json_str(pf_json_get(st, "Title"), "")),
                   sizeof(t->display));
        pf_strlcpy(t->codec, pf_json_str(pf_json_get(st, "Codec"), ""), sizeof(t->codec));
        t->channels = (int)pf_json_int(pf_json_get(st, "Channels"), 0);
        t->is_default = pf_json_bool(pf_json_get(st, "IsDefault"), 0);
        t->is_external = pf_json_bool(pf_json_get(st, "IsExternal"), 0);
        count++;
    }
    return count;
}

int jelly_parse_detail(const PfJson *root, ItemDetail *out)
{
    const PfJson *sources, *source, *streams;
    int i;
    if (!out) return PF_E_ARG;
    memset(out, 0, sizeof(*out));
    jelly_parse_item(root, &out->item);
    sources = pf_json_get(root, "MediaSources");
    source = pf_json_at(sources, 0);
    if (!source) return out->item.id[0] ? PF_OK : PF_E_PARSE;
    pf_strlcpy(out->container, pf_json_str(pf_json_get(source, "Container"), ""),
               sizeof(out->container));
    out->bitrate = (int)pf_json_int(pf_json_get(source, "Bitrate"), 0);
    streams = pf_json_get(source, "MediaStreams");
    for (i = 0; i < pf_json_count(streams); i++) {
        const PfJson *st = pf_json_at(streams, i);
        const char *type = pf_json_str(pf_json_get(st, "Type"), "");
        if (!type || strcasecmp(type, "Video")) continue;
        {
            int w = (int)pf_json_int(pf_json_get(st, "Width"), 0);
            int h = (int)pf_json_int(pf_json_get(st, "Height"), 0);
            if (w > 0) out->width = w;
            if (h > 0) out->height = h;
        }
    }
    out->track_count = jelly_parse_tracks(streams, out->tracks, PF_TRACK_MAX);
    return out->item.id[0] ? PF_OK : PF_E_PARSE;
}
