# Jellyfin API used

All calls use `Authorization: MediaBrowser Token="…", Client="Aglantha",
Device="<name>", DeviceId="<stable id>", Version="<x.y.z>"`. The sign-in call
omits `Token`. Responses are parsed by a small DOM parser; unknown fields are
ignored so 10.9+ and newer servers work.

## Validation and auth

| Method | Path | Purpose |
|---|---|---|
| GET | `/System/Info/Public` | product/name/version, detect non-Jellyfin |
| GET | `/Users/Public` | best-effort public user discovery when the username is empty |
| POST | `/Users/AuthenticateByName` | body `{"Username":…,"Pw":…}` → `AccessToken`, `User.Id` |

On HTTP 401/403 one re-authentication is attempted with the saved credentials,
then the request is retried once. A second failure becomes a clear UI error and
returns to the connect screen.

## Home

| Method | Path |
|---|---|
| GET | `/Users/{userId}/Views?EnableTotalRecordCount=false` |
| GET | `/UserItems/Resume?userId=…&Limit=16&MediaTypes=Video&Fields=PrimaryImageAspectRatio,Overview&ImageTypeLimit=1&EnableImageTypes=Primary&EnableTotalRecordCount=false` |
| GET | `/Shows/NextUp?UserId=…&Limit=16&Fields=PrimaryImageAspectRatio,Overview&ImageTypeLimit=1&EnableImageTypes=Primary&EnableTotalRecordCount=false` |
| GET | `/Items/Latest?UserId=…&Limit=16&Fields=PrimaryImageAspectRatio,Overview&ImageTypeLimit=1&EnableImageTypes=Primary` |
| GET | `/Items/Latest?UserId=…&ParentId={libraryId}&Limit=16&…` (once per library) |

`/Items/Latest` returns a bare array. Jellyfin applies `Limit` before grouping
episodes into their parent series, so one bulk season can fill a global request
and leave a single card. The client follows the official clients and asks per
library (`ParentId`), then merges the libraries into one rail ordered by when
an item was added: `DateLastMediaAdded` when it is newer (series), otherwise
`DateCreated`. Live TV, photos and recordings libraries are filtered out in the
client. Music, books and podcast libraries are browsed (see `docs/MUSIC.md`).

## Library / seasons / episodes

```
GET /Users/{userId}/Items
    ?ParentId={id}
    &Recursive=true|false
    &IncludeItemTypes=Movie|Series|Season|Episode|BoxSet|…
    &Fields=Overview,DateCreated,PrimaryImageAspectRatio
    &ImageTypeLimit=1&EnableImageTypes=Primary&EnableUserData=true
    &EnableTotalRecordCount=true
    &StartIndex=N&Limit=96
    &SortBy=SortName|DateCreated|CommunityRating
    &SortOrder=Ascending|Descending
    [&Filters=IsUnplayed|IsFavorite]
    [&SearchTerm=text]
```

The client fetches a 96-item window and shows 12, 16 or 27 items at a time
(24 in Extra small with poster titles), or 8/9/10 rows in list mode. The
viewport scrolls inside the window and `StartIndex` advances by a window slice
that still covers the visible rows when more items are prefetched. `SearchTerm`
filters the current library and is sent by the library's filter menu entry
**Search this library**; global search is the separate endpoint below. Series
detail opens a non-recursive list of seasons; season detail opens episodes.

## Global search

```
GET /Users/{userId}/Items
    ?Recursive=true
    &IncludeItemTypes=Movie,Series,Season,Episode,BoxSet,Video
    &Fields=Overview,DateCreated,PrimaryImageAspectRatio
    &ImageTypeLimit=1&EnableImageTypes=Primary&EnableUserData=true
    &EnableTotalRecordCount=true
    &StartIndex=N&Limit=16
    &SortBy=SortName&SortOrder=Ascending
    &SearchTerm=text
    [&ParentId={libraryId}]
```

This is the full item query, not `/Search/Hints`. Hints only return an id and
a name, so the search screen could not draw posters, metadata or watched marks
without one follow-up request per hit; the item query returns complete `Item`
objects, `UserData` and total counts in one request. It also supports
`ParentId`, which is how the old per-library search is kept: the search screen
starts with all libraries and Triangle switches the scope to the library the
screen was opened from.

The client asks for the five supported types only and groups the returned page
in display order (Movies, Shows, Episodes, Collections, Videos). Unsupported
types never produce an empty group. Each page is bounded by `PF_SEARCH_ITEMS`
(16 items); L/R request the next/previous `StartIndex` window. Recent queries
are kept in `settings.txt` (five entries, newest first).

## Detail

```
GET /Users/{userId}/Items/{itemId}
    ?Fields=Overview,MediaSources,MediaStreams,Chapters
```

The first media source supplies container, bitrate, video size and audio/text
track metadata. Track languages are persisted as playback preferences and the
player OSD can change them without reloading the detail page. `Chapters` is
parsed into up to 32 start-time/name pairs for the seek rail and chapter list.

## Chapters, media segments and trickplay

| Method | Path | Purpose |
|---|---|---|
| GET | `/Users/{userId}/Items/{itemId}?Fields=Chapters` | chapters when the player was opened without the detail page |
| GET | `/MediaSegments/{itemId}` | intro/outro/recap ranges (10.10+) |
| GET | `/Videos/{itemId}/Trickplay/{width}/{index}.jpg` | one trickplay tile |

`/MediaSegments` returns `{ "Items": [...] }` on 10.10 and a bare array on some
older builds; both are accepted, and a 404 means the feature is unavailable.
Entries carry `Type` (`Intro`, `Outro`, `Recap`, `Preview`, `Commercial`),
`StartTicks` and `EndTicks`.

PlaybackInfo's media source carries `Trickplay`, keyed by thumbnail width, with
`Width`, `Height`, `TileWidth`, `TileHeight`, `ThumbnailCount` and `Interval`.
The client picks the smallest width that is at least the 160 px preview, and
computes `tile = thumb / (TileWidth*TileHeight)` and the sprite offset from the
tile-local thumbnail. Decoded previews are cached in `cache/posters.pak`.

## Music

| Method | Path | Purpose |
|---|---|---|
| GET | `/Users/{userId}/Items?ParentId=…&IncludeItemTypes=MusicArtist\|MusicAlbum\|Audio` | library tabs |
| GET | `/Users/{userId}/Items?ArtistIds=…&IncludeItemTypes=MusicAlbum` | artist albums |
| GET | `/Users/{userId}/Items?ArtistIds=…&IncludeItemTypes=Audio&SortBy=PlayCount` | artist top tracks |
| GET | `/Items/{id}/InstantMix?UserId=…&Limit=…` | instant mix |
| GET | `/Audio/{id}/Lyrics?UserId=…` | timed or plain lyrics |
| GET | `/Items/{id}/ThemeMedia?UserId=…&InheritFromParent=true` | theme songs |
| GET | `/Users/{userId}/Items?IncludeItemTypes=Playlist` | playlists |
| GET | `/Playlists/{id}/Items?UserId=…` | playlist entries |
| POST | `/Playlists` | create (`Name`, `Ids`, `UserId`, `MediaType: Audio`) |
| POST / DELETE | `/Playlists/{id}` | rename / delete |
| POST / DELETE | `/Playlists/{id}/Items?Ids=… / EntryIds=…` | add / remove entries |

Tracks carry `AlbumId`, `Album`, `AlbumArtist`, `Artists`, `IndexNumber`,
`ParentIndexNumber`, `AlbumPrimaryImageTag` and `UserData.PlayCount`.
Playlist rows carry `PlaylistItemId`, which is what removal sends back as
`EntryIds`.

Audio uses `PlaybackInfo` with an audio-only MP3 profile
(`jelly/playback.c`), then fetches `/Audio/{id}/stream.mp3` or the returned
transcode URL. Reporting is the same as video, with `AudioStreamIndex=null`.

## Artwork

```
GET /Items/{id}/Images/Primary?maxWidth=128&maxHeight=192&quality=85&format=jpg&tag=…
GET /Items/{id}/Images/Backdrop/0?maxWidth=480&maxHeight=256&quality=80&format=jpg&tag=…
```

Episodes use the series primary image for portrait posters. Image requests ask
Jellyfin for `maxWidth=128&maxHeight=192&quality=85` (posters) or
`maxWidth=480&maxHeight=256&quality=80` (backdrops), not originals. The decoded
image is cached at that resolution in RGB565 in `cache/posters.pak` (up to
11264 entries, keyed by id + tag + kind, CRC
checked). A missing image shows a placeholder and retries after 15 s.

## Marks

| Method | Path |
|---|---|
| POST/DELETE | `/Users/{userId}/PlayedItems/{itemId}` |
| POST/DELETE | `/Users/{userId}/FavoriteItems/{itemId}` |

Marks are sent from the detail page (and from the series/season list rows).
Playback itself does not send a single mark request: it reports progress and a
stop, and Jellyfin updates the resume point and the played state from those.

## Playback reporting

`jelly/playback.c` builds `POST /Items/{id}/PlaybackInfo` with the PSP profile.
The player reports playback through the same endpoints official Jellyfin
clients use:

| Event | Endpoint | When |
|---|---|---|
| Start | `POST /Sessions/Playing` | Once, when the stream starts |
| Progress | `POST /Sessions/Playing/Progress` | Every 10 s, and on pause / unpause / seek |
| Stop | `POST /Sessions/Playing/Stopped` | On exit, natural finish, failure, or suspend |

Reports carry `ItemId`, `MediaSourceId`, `PlaySessionId`, `PositionTicks`,
`PlaybackStartTimeTicks`, `IsPaused`, `CanSeek`, `PlayMethod`
(`DirectPlay` / `Transcode`) and the audio/subtitle stream indices. The stop
report adds `Failed` when playback could not continue. Jellyfin uses these to
show “Now Playing”, update the resume point, mark finished items played, and
stop the server transcode job. Reports are best-effort: they never raise a UI
error and are skipped while the network is down.

A stop report must be flushed before the process may die. On the PSP the exit
callback leaves for the XMB as soon as `port_exit_saved()` runs, so
`app_shutdown()` stops the video and waits for the report first. Otherwise the
server keeps the item in Now Playing until its own idle timer (5 minutes,
checked every 5) clears it.

Suspending is reported too: the power callback's `PSP_POWER_CB_SUSPENDING`
fires while the WLAN is still up, so the app sends the stop and waits up to
1.2 s for it. Playback continues after resume, and the progress report that
`app_suspend_resume()` already sends puts the item back into Now Playing
without counting a second play.

## Subtitles

The server profile still advertises SRT/ASS/VTT as `Encode` so burn-in works.
Settings → Playback → **Subtitle render → Local** asks for the transcode with
`SubtitleStreamIndex=-1` and fetches the selected text track with:

`GET /Videos/{itemId}/{mediaSourceId}/Subtitles/{index}/Stream.srt`

Jellyfin converts text subtitle formats to SRT for this endpoint. Aglantha
parses the cues and draws them over the decoded picture. The playback reports
keep the real subtitle index even though the server transcode has none, so the
Jellyfin dashboard still shows the selected track.

Device profile: H.264 baseline (required), ≤480×272, bitrate from the Playback
setting (300–3500 kbps, default 1000), AAC stereo 44.1 kHz without HE-AAC,
HLS fMP4, one-segment minimum, keyframe-aligned, text subtitles burned in or
rendered locally, no PGS decode. The transcode URL asks for `SegmentLength`
such that a segment stays near 512 KB, so it fits the PSP's 1 MB segment
buffer at every bitrate. Video and audio sample rings are separate; the
decoder is the PSP Media Engine (`sceMpeg` for AVC, `sceAudiocodec` for AAC).

## Diagnostics

Settings → Network → **Bandwidth test** measures the link and suggests a
Playback bitrate:

```
GET /Playback/BitrateTest?Size=524288
```

Jellyfin's `MediaInfoController` returns that many random bytes
(`application/octet-stream`, 1..100,000,000). The worker streams the body and
counts it without keeping it in memory, runs three samples on the network
thread, ignores the UI thread, and reports the rate, a quality band and a
bitrate from the Playback choices. If a server does not expose the endpoint
(404/405), the test falls back to a bounded download of a playable item
(`GET /Items/{id}/Download`) and explicitly labels the result as a fallback. It
refuses to run while a stream is starting or playing.

## Direct play

Direct play is advertised for H.264 + AAC in `mp4`, `m4v` and `mov`. When a
server returns no `TranscodingUrl`, the client only uses the `static=true`
direct URL if the media source really is H.264/AAC in one of those containers;
otherwise it builds the same `/Videos/{id}/stream.mp4` URL the transcoding
profile describes (H.264 baseline, AAC stereo, 480x272, the selected bitrate
and stream indices). That keeps HEVC/MKV/DTS files from being handed to a
decoder that cannot play them.

## Error handling

Transient failures are retried before an error reaches the UI: GET requests
retry once (network/timeout/5xx/408/429), PlaybackInfo retries once, and stream
segment/playlist fetches keep retrying while the link is down or the server is
busy.

- no route / connect refused → `network error`, retry offered
- timeout → `network timeout`, retry offered
- 401/403 after re-auth → session error → connect screen
- 5xx → `Jellyfin server error (N)`
- HTML or non-Jellyfin JSON → `Server is not a Jellyfin server`
- empty credentials on a server with no anonymous users → clear sign-in error
