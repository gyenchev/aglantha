/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <strings.h>
#include "jelly/parse.h"

#include <stdlib.h>

uint32_t jelly_iso_to_unix(const char *iso)
{
    return pf_iso8601_to_unix(iso);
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

/* Jellyfin uses AlbumArtists/ArtistItems arrays of objects and Artists as an
 * array of names; take the first useful entry from whichever is present. */
static void music_credits(const PfJson *node, Item *out)
{
    const PfJson *arr;
    const char *s;
    arr = pf_json_get(node, "AlbumArtists");
    if (!pf_json_str(pf_json_get(pf_json_at(arr, 0), "Name"), NULL))
        arr = pf_json_get(node, "ArtistItems");
    s = pf_json_str(pf_json_get(pf_json_at(arr, 0), "Name"), NULL);
    if (s && s[0]) pf_strlcpy(out->artist_name, s, sizeof(out->artist_name));
    s = pf_json_str(pf_json_get(pf_json_at(arr, 0), "Id"), NULL);
    if (s && s[0]) pf_strlcpy(out->artist_id, s, sizeof(out->artist_id));
    if (!out->artist_name[0]) {
        s = pf_json_str(pf_json_get(node, "AlbumArtist"), NULL);
        if (s && s[0]) pf_strlcpy(out->artist_name, s, sizeof(out->artist_name));
    }
    if (!out->artist_name[0]) {
        s = pf_json_str(pf_json_at(pf_json_get(node, "Artists"), 0), NULL);
        if (s && s[0]) pf_strlcpy(out->artist_name, s, sizeof(out->artist_name));
    }
    if (!out->artist_id[0] && out->type == PF_ITEM_ARTIST)
        pf_strlcpy(out->artist_id, out->id, sizeof(out->artist_id));
    s = pf_json_str(pf_json_get(node, "Album"), NULL);
    if (s && s[0]) pf_strlcpy(out->album_name, s, sizeof(out->album_name));
    if (!out->album_name[0] && out->type == PF_ITEM_ALBUM)
        pf_strlcpy(out->album_name, out->name, sizeof(out->album_name));
    if (!out->album_id[0] && out->type == PF_ITEM_ALBUM)
        pf_strlcpy(out->album_id, out->id, sizeof(out->album_id));
    pf_sanitize(out->album_name);
    pf_sanitize(out->artist_name);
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
    {
        uint32_t created = jelly_iso_to_unix(
            pf_json_str(pf_json_get(node, "DateCreated"), ""));
        uint32_t added = jelly_iso_to_unix(
            pf_json_str(pf_json_get(node, "DateLastMediaAdded"), ""));
        out->date_created = created;
        out->date_added = added > created ? added : created;
    }
    out->type = (uint8_t)item_type_from_wire(pf_json_str(pf_json_get(node, "Type"), ""));
    out->collection = (uint8_t)item_collection_from_wire(pf_json_str(
        pf_json_get(node, "CollectionType"), ""));
    out->is_folder = (uint8_t)pf_json_bool(pf_json_get(node, "IsFolder"), 0);
    out->can_play = pf_streq_ci(pf_json_str(pf_json_get(node, "MediaType"), ""), "Video") ||
                    pf_streq_ci(pf_json_str(pf_json_get(node, "MediaType"), ""), "Audio");
    out->track_number = out->episode_number;
    out->disc_number = out->season_number;
    copy_id(out->album_id, sizeof(out->album_id), node, "AlbumId");
    copy_id(out->playlist_item_id, sizeof(out->playlist_item_id), node,
            "PlaylistItemId");
    music_credits(node, out);
    {
        const PfJson *music_ud = pf_json_get(node, "UserData");
        out->play_count = (int)pf_json_int(pf_json_get(music_ud, "PlayCount"), 0);
    }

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
    if (!out->image_tag[0] && out->type == PF_ITEM_AUDIO && out->album_id[0]) {
        const char *atag = pf_json_str(pf_json_get(node, "AlbumPrimaryImageTag"), NULL);
        if (atag) {
            pf_strlcpy(out->image_tag, atag, sizeof(out->image_tag));
            pf_strlcpy(out->image_id, out->album_id, sizeof(out->image_id));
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
    const PfJson *node;
    int n = 0;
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
    if (arr && arr->type != PF_JSON_ARRAY && arr->type != PF_JSON_OBJECT) arr = NULL;
    for (node = arr ? arr->v.kids.first : NULL; node && n < cap; node = node->next) {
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
    /* Jellyfin resolves this from the user's audio language preference; the
     * detail page uses it to show the track playback will start. */
    out->default_audio_index =
        (int)pf_json_int(pf_json_get(source, "DefaultAudioStreamIndex"), -1);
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
    out->chapter_count = jelly_parse_chapters(root, out->chapters,
                                              PF_CHAPTER_MAX);
    return out->item.id[0] ? PF_OK : PF_E_PARSE;
}
